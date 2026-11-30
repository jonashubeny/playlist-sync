// playlist-sync: stahne pisnicky ze Spotify playlistu jako mp3 (pres yt-dlp
// z YouTube) a otaguje je (Deezer, zalozne iTunes).
//
// Sestaveni:  cmake -B build && cmake --build build
// Binarka ./playlist-sync vznikne v koreni projektu a config.json,
// playlist.json a preskocit.txt hleda vedle sebe.

#include <algorithm>
#include <set>

#include "http.hpp"
#include "pisnicka.hpp"
#include "preskakovane.hpp"
#include "prepinace.hpp"
#include "soubory.hpp"
#include "spotify.hpp"
#include "tagy.hpp"
#include "text.hpp"
#include "vypis.hpp"
#include "youtube.hpp"

namespace ps {

namespace {

struct Konfigurace {
    std::vector<std::string> playlisty;  // playlist_url: jedna URL nebo pole
    fs::path slozkaMp3;                  // slozka_mp3
};

Konfigurace nactiKonfiguraci(const fs::path& soubor) {
    auto text = prectiSoubor(soubor);
    if (!text) {
        throw ChybaUzivatele(std::format("Chybí {}. Popis konfigurace: {} --help", soubor.string(), PROGRAM));
    }
    auto data = parsujJson(*text);
    if (!data || !data->is_object()) {
        throw ChybaUzivatele(std::format("{} není platný JSON objekt.", soubor.string()));
    }

    Konfigurace konfigurace;
    auto slozka = hodnota<std::string>(*data, {"slozka_mp3"});
    if (!slozka) throw ChybaUzivatele(std::format("V {} chybí slozka_mp3.", soubor.string()));
    konfigurace.slozkaMp3 = rozbalCestu(*slozka);

    if (auto url = hodnota<std::string>(*data, {"playlist_url"})) {
        konfigurace.playlisty.push_back(std::move(*url));
    }
    for (const json& url : pole(*data, {"playlist_url"})) {
        if (url.is_string()) konfigurace.playlisty.push_back(url.get<std::string>());
    }
    return konfigurace;
}

// -s: cesta k souboru nebo cast nazvu (bez diakritiky a velikosti pismen)
std::vector<fs::path> vyberPisnicky(const std::vector<std::string>& dotazy, const std::vector<fs::path>& vsechny) {
    std::vector<fs::path> vybrane;
    for (const auto& dotaz : dotazy) {
        if (fs::path cesta = rozbalCestu(dotaz); jeSoubor(cesta)) {
            vybrane.push_back(std::move(cesta));
            continue;
        }
        std::string hledany = bezDiakritiky(dotaz);
        size_t predtim = vybrane.size();
        std::ranges::copy_if(vsechny, std::back_inserter(vybrane), [&](const fs::path& soubor) {
            return bezDiakritiky(bezMp3(soubor.filename().string())).find(hledany) != std::string::npos;
        });
        if (vybrane.size() == predtim) throw ChybaUzivatele(std::format("Žádná písnička neodpovídá: {}", dotaz));
    }

    // bez duplicit, poradi zustane
    std::set<fs::path> videne;
    std::erase_if(vybrane, [&](const fs::path& p) { return !videne.insert(p).second; });
    return vybrane;
}

// -d / -s: jen tagovani, nic se nestahuje
void jenTaguj(const Volby& volby, const std::vector<fs::path>& slozky, Tagovac& tagovac) {
    for (const auto& slozka : slozky) {
        if (!jeSlozka(slozka)) throw ChybaUzivatele(std::format("Složka neexistuje: {}", slozka.string()));
    }
    std::vector<fs::path> vsechny;
    for (const auto& slozka : slozky) std::ranges::move(mp3VeSlozce(slozka), std::back_inserter(vsechny));
    std::ranges::sort(vsechny);

    // udaje ze Spotify z posledniho behu, pokud jsou
    std::vector<Pisnicka> playlist = nactiPlaylist(cesty::playlist());

    if (!volby.pisnicky.empty()) {
        // vybrane pisnicky vzdy znovu, seznam preskakovanych neplati
        tagovac.otagujSoubory(vyberPisnicky(volby.pisnicky, vsechny), playlist, true, SeznamPreskakovanych{});
    } else {
        if (vsechny.empty()) throw ChybaUzivatele("Žádné mp3 soubory.");
        tagovac.otagujSoubory(vsechny, playlist, volby.vynutit, SeznamPreskakovanych::nacti(cesty::preskocit()));
    }
}

// bezny beh: nacist playlisty a stahnout pisnicky, ktere ve slozce chybi
void stahujZPlaylistu(const Volby& volby, const Konfigurace& konfigurace, Http& http, Tagovac& tagovac,
                      Statistika& statistika) {
    if (konfigurace.playlisty.empty()) {
        throw std::runtime_error(std::format("V {} chybí playlist_url.", cesty::config().string()));
    }
    const fs::path& slozka = konfigurace.slozkaMp3;
    fs::create_directories(slozka);

    std::vector<Pisnicka> playlist = nactiZeSpotify(http, konfigurace.playlisty);
    if (!volby.zkouska) ulozPlaylist(cesty::playlist(), playlist);

    std::set<std::string> soubory = jmenaVeSlozce(slozka);
    // pro --otagovat: seznam pred stahovanim, prave stazene se otaguji hned
    std::vector<fs::path> predStazenim;
    if (volby.otagovat) {
        predStazenim = mp3VeSlozce(slozka);
        std::ranges::sort(predStazenim);
    }
    vypis("Playlist má {} písniček, ve složce je {} souborů", playlist.size(), soubory.size());

    std::vector<Pisnicka> nove;
    std::ranges::copy_if(playlist, std::back_inserter(nove),
                         [&](const Pisnicka& p) { return !soubory.contains(jmenoSouboru(p) + ".mp3"); });
    vypis("Nových písniček: {}", nove.size());

    for (size_t i = 0; i < nove.size(); i++) {
        const Pisnicka& p = nove[i];
        std::string poradi = std::format("[{}/{}]", i + 1, nove.size());
        if (volby.zkouska) {
            vypis("{} Stáhl bych: {} - {}", poradi, p.interpret, p.nazev);
            continue;
        }
        vypis("{} Stahuji: {} - {}", poradi, p.interpret, p.nazev);
        if (auto soubor = stahniMp3(p, slozka)) {
            statistika.stazeno++;
            tagovac.otaguj(*soubor, p);
        }
    }

    if (volby.otagovat) {
        tagovac.otagujSoubory(predStazenim, playlist, volby.vynutit, SeznamPreskakovanych::nacti(cesty::preskocit()));
    }
}

void vypisShrnuti(const Statistika& s, bool jenTagovat, bool zkouska) {
    std::vector<std::string> casti;
    if (!jenTagovat) casti.push_back(std::format("{} staženo", s.stazeno));
    casti.push_back(std::format("{} s nalezenými tagy", s.nalezeno));
    casti.push_back(std::format("{} nenalezeno", s.nenalezeno.size()));
    casti.push_back(std::format("{} už otagovaných", s.uzOtagovanych));
    casti.push_back(std::format("{} na seznamu přeskakovaných", s.preskoceno));
    vypis("\nHotovo{}: {}.", zkouska ? " (jen zkouška, nic se nezapsalo)" : "", spoj(casti, ", "));

    if (!s.nenalezeno.empty()) {
        vypis("Nenalezené (mají jen interpreta a název):");
        for (const auto& jmeno : s.nenalezeno) vypis("  - {}", jmeno);
        vypis("Nechceš je zkoušet znovu? Přidej je: {} -x \"název souboru.mp3\"", PROGRAM);
    }
}

void spust(const Volby& volby) {
    // -x a b c: prvni polozka je hodnota prepinace, dalsi jsou volne argumenty
    if (!volby.preskocit.empty()) {
        std::vector<std::string> polozky = volby.preskocit;
        polozky.insert(polozky.end(), volby.volneArgumenty.begin(), volby.volneArgumenty.end());
        pridejDoPreskakovanych(cesty::preskocit(), polozky);
        return;
    }

    // volne argumenty bez prepinace se berou jako dalsi slozky
    std::vector<std::string> slozkyKTagovani = volby.slozky;
    slozkyKTagovani.insert(slozkyKTagovani.end(), volby.volneArgumenty.begin(), volby.volneArgumenty.end());
    bool jenTagovat = !slozkyKTagovani.empty() || !volby.pisnicky.empty();

    // config je potreba na stahovani, nebo kdyz se taguje bez -d (vychozi slozka)
    std::optional<Konfigurace> konfigurace;
    if (!jenTagovat || slozkyKTagovani.empty()) konfigurace = nactiKonfiguraci(cesty::config());

    Http http;
    Statistika statistika;
    Tagovac tagovac(http, statistika,
                    {.minShoda = volby.minShoda, .zkouska = volby.zkouska, .ulozitCover = volby.ulozitCover});

    if (jenTagovat) {
        std::vector<fs::path> slozky;
        if (slozkyKTagovani.empty()) {
            slozky.push_back(konfigurace->slozkaMp3);
        } else {
            std::ranges::transform(slozkyKTagovani, std::back_inserter(slozky), rozbalCestu);
        }
        jenTaguj(volby, slozky, tagovac);
    } else {
        stahujZPlaylistu(volby, *konfigurace, http, tagovac, statistika);
    }

    vypisShrnuti(statistika, jenTagovat, volby.zkouska);
}

}  // namespace

}  // namespace ps

int main(int argc, char** argv) {
    using namespace ps;

    // prepinace se kontroluji jeste pred nactenim configu, aby --help fungoval vzdy
    Volby volby;
    try {
        volby = nactiPrepinace(argc, argv);
    } catch (const ChybaPrepinacu& e) {
        vypisChybu("Špatné přepínače: {}\nNápověda: {} --help", e.what(), PROGRAM);
        return 1;
    }

    if (volby.napoveda) {
        std::cout << napoveda() << '\n';
        return 0;
    }

    try {
        spust(volby);
    } catch (const ChybaUzivatele& e) {
        vypisChybu("{}", e.what());
        return 1;
    } catch (const std::exception& e) {
        vypisChybu("Chyba: {}", e.what());
        return 1;
    }
    return 0;
}
