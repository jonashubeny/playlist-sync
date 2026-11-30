#include "metadata.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <regex>
#include <thread>
#include <variant>

#include "text.hpp"

namespace ps {

namespace {

// ---------- porovnavani nazvu ----------

// mala ASCII pismena a cislice, bez diakritiky, bez "feat. ..." a zavorek s feat/prod
std::string normalizuj(const std::string& text) {
    static const std::regex reZavorkaFeat(R"([\(\[].*?(feat|ft\.|with|prod).*?[\)\]])");
    static const std::regex reFeat(R"(\b(feat|ft)\.? .*)");
    static const std::regex reZnaky("[^a-z0-9 ]+");
    static const std::regex reMezery(R"(\s+)");

    std::string s;
    for (char c : nfkd(text)) {
        if (static_cast<unsigned char>(c) < 0x80) s += c;
    }
    s = maleAscii(s);
    s = nahradVse(std::move(s), "_", " ");
    s = nahradVse(std::move(s), "&", " and ");
    s = std::regex_replace(s, reZavorkaFeat, " ");
    s = std::regex_replace(s, reFeat, " ", std::regex_constants::format_first_only);
    s = std::regex_replace(s, reZnaky, " ");
    s = std::regex_replace(s, reMezery, " ");
    return orizni(s);
}

// pocet shodnych znaku jako v pythonim difflib.SequenceMatcher: najdi
// nejdelsi spolecny usek (pri shode delky ten nejvic vlevo) a totez opakuj
// vlevo a vpravo od nej
size_t pocetShod(std::string_view a, std::string_view b) {
    if (a.empty() || b.empty()) return 0;
    // delka spolecneho useku koncicicho na a[i-1], b[j-1]
    std::vector<size_t> predchozi(b.size() + 1, 0), radek(b.size() + 1, 0);
    size_t delka = 0, ia = 0, ib = 0;
    for (size_t i = 1; i <= a.size(); i++) {
        for (size_t j = 1; j <= b.size(); j++) {
            radek[j] = a[i - 1] == b[j - 1] ? predchozi[j - 1] + 1 : 0;
            if (radek[j] > delka) {
                delka = radek[j];
                ia = i - delka;
                ib = j - delka;
            }
        }
        std::swap(predchozi, radek);
    }
    if (delka == 0) return 0;
    return delka + pocetShod(a.substr(0, ia), b.substr(0, ib))
        + pocetShod(a.substr(ia + delka), b.substr(ib + delka));
}

double podobnost(const std::string& x, const std::string& y) {
    std::string a = normalizuj(x);
    std::string b = normalizuj(y);
    if (a.empty() || b.empty()) return 0;
    if (a == b) return 1;
    double pomer = 2.0 * static_cast<double>(pocetShod(a, b)) / static_cast<double>(a.size() + b.size());
    // jeden obsahuje druhy ("Dancin" vs "Dancin - Krono Remix")
    if (a.find(b) != std::string::npos || b.find(a) != std::string::npos) {
        auto kratsi = static_cast<double>(std::min(a.size(), b.size()));
        auto delsi = static_cast<double>(std::max(a.size(), b.size()));
        pomer = std::max(pomer, 0.85 * kratsi / delsi + 0.15);
    }
    return pomer;
}

// "A feat. B & C" -> {"A", "B", "C"}
std::vector<std::string> rozdelInterprety(const std::string& text) {
    static const std::regex re(R"(\s*(?:,|&|/|\bx\b|\bfeat\.?|\bft\.?|\band\b)\s*)");
    // hleda se v textu s malymi pismeny (ma stejne pozice), casti jsou z puvodniho
    std::string male = maleAscii(text);
    std::vector<std::string> casti;
    size_t zacatek = 0;
    for (auto it = std::sregex_iterator(male.begin(), male.end(), re); it != std::sregex_iterator(); ++it) {
        auto pozice = static_cast<size_t>(it->position(0));
        if (pozice > zacatek) casti.push_back(text.substr(zacatek, pozice - zacatek));
        zacatek = pozice + static_cast<size_t>(it->length(0));
    }
    if (zacatek < text.size()) casti.push_back(text.substr(zacatek));
    return casti;
}

std::vector<std::string> slova(const std::string& text) {
    return rozdel(normalizuj(text), " ");
}

bool obsahuje(const std::vector<std::string>& seznam, std::string_view hodnota) {
    return std::ranges::find(seznam, hodnota) != seznam.end();
}

// "Interpret Nazev" bez zavorek, tak se hleda na Deezeru i iTunes
std::string dotaz(const std::vector<std::string>& interpreti, const std::string& nazev) {
    std::string bezZavorek;
    for (size_t i = 0; i < nazev.size(); i++) {
        if (nazev[i] == '(' || nazev[i] == '[') {
            size_t konec = nazev.find_first_of(")]", i + 1);
            if (konec != std::string::npos) {
                i = konec;
                continue;
            }
        }
        bezZavorek += nazev[i];
    }
    return orizni((interpreti.empty() ? "" : interpreti.front()) + " " + bezZavorek);
}

// Deezer vraci ID jako cislo, do URL ho potrebujeme jako text
std::string idText(const json& j, CestaJson cesta) {
    const json* uzel = najdi(j, cesta);
    if (!uzel) return "";
    if (uzel->is_string()) return uzel->get<std::string>();
    if (uzel->is_number_integer()) return std::to_string(uzel->get<long long>());
    if (uzel->is_number()) return uzel->dump();
    return "";
}

bool jeKompilace(const std::string& album) {
    // hleda se v textu s malymi pismeny (misto priznaku "bez ohledu na velikost")
    static const std::regex re(
        R"(\b(hits|now that|compilation|best of|greatest|top \d+|party|summer \d{4}|workout|playlist|various|mix \d{4}|karaoke|tribute)\b)");
    return std::regex_search(maleAscii(album), re);
}

}  // namespace

// ---------- kandidati ----------

// u Deezeru se detail (album, zanr, ...) dotahuje az pro viteze,
// u iTunes je vsechno uz ve vysledku hledani
struct OdkazDeezer {
    std::string id;
    std::string albumId;
    std::string cover;
};

struct Hledac::Kandidat {
    std::string nazev;
    std::string interpret;
    std::string album;
    std::optional<Sekundy> delka;
    std::variant<OdkazDeezer, Info> detail;

    std::string zdroj() const { return std::holds_alternative<OdkazDeezer>(detail) ? "deezer" : "itunes"; }
};

// 60 % podobnost nazvu + 40 % interpreta, bonusy a srazky za delku,
// kompilaci a nesedici remix/live/...
double Hledac::shoda(const Kandidat& k, const std::vector<std::string>& interpreti, const std::string& nazev,
                     std::optional<Sekundy> delka) {
    double t = podobnost(nazev, k.nazev);

    double a = 0.5;  // interpret neznamy
    if (!interpreti.empty()) {
        std::vector<std::string> jehoInterpreti = rozdelInterprety(k.interpret);
        jehoInterpreti.insert(jehoInterpreti.begin(), k.interpret);
        a = -std::numeric_limits<double>::infinity();
        for (const auto& x : interpreti) {
            for (const auto& y : jehoInterpreti) a = std::max(a, podobnost(x, y));
        }
    }

    double s = 0.6 * t + 0.4 * a;
    if (delka && delka->count() != 0 && k.delka && k.delka->count() != 0) {
        double rozdil = std::fabs((*delka - *k.delka).count());
        if (rozdil <= 3) s += 0.05;
        else if (rozdil > 20) s -= 0.1;
    }
    if (jeKompilace(k.album)) s -= 0.12;

    // remix/live/acoustic musi sedet s hledanym nazvem
    auto mojeSlova = slova(nazev);
    auto jehoSlova = slova(k.nazev);
    for (std::string_view slovo : {"remix", "live", "acoustic", "instrumental", "remaster", "version", "mix"}) {
        if (obsahuje(mojeSlova, slovo) != obsahuje(jehoSlova, slovo)) s -= 0.15;
    }
    return s;
}

std::vector<Hledac::Kandidat> Hledac::hledejDeezer(const std::string& dotaz) {
    std::vector<Kandidat> kandidati;
    auto data = http_.getJson("https://api.deezer.com/search", {{"q", dotaz}, {"limit", "15"}});
    if (!data) return kandidati;
    for (const json& t : pole(*data, {"data"})) {
        Kandidat k{
            .nazev = hodnota<std::string>(t, {"title"}).value_or(""),
            .interpret = hodnota<std::string>(t, {"artist", "name"}).value_or(""),
            .album = hodnota<std::string>(t, {"album", "title"}).value_or(""),
            .delka = std::nullopt,
            .detail = OdkazDeezer{
                .id = idText(t, {"id"}),
                .albumId = idText(t, {"album", "id"}),
                .cover = hodnota<std::string>(t, {"album", "cover_xl"}).value_or(""),
            },
        };
        if (auto sekundy = hodnota<double>(t, {"duration"})) k.delka = Sekundy(*sekundy);
        kandidati.push_back(std::move(k));
    }
    return kandidati;
}

std::vector<Hledac::Kandidat> Hledac::hledejITunes(const std::string& dotaz) {
    // iTunes povoluje zhruba 20 dotazu za minutu
    using namespace std::chrono_literals;
    std::this_thread::sleep_until(posledniITunes_ + 3200ms);
    posledniITunes_ = std::chrono::steady_clock::now();

    std::vector<Kandidat> kandidati;
    auto data = http_.getJson("https://itunes.apple.com/search",
                              {{"term", dotaz}, {"entity", "song"}, {"limit", "15"}});
    if (!data) return kandidati;
    for (const json& t : pole(*data, {"results"})) {
        if (hodnota<std::string>(t, {"kind"}) != "song") continue;

        Info info;
        info.nazev = hodnota<std::string>(t, {"trackName"}).value_or("");
        info.interpret = hodnota<std::string>(t, {"artistName"}).value_or("");
        info.album = hodnota<std::string>(t, {"collectionName"}).value_or("");
        for (std::string_view pripona : {" - EP", " - Single"}) {
            if (info.album.ends_with(pripona)) {
                info.album.resize(info.album.size() - pripona.size());
                break;
            }
        }
        info.interpretAlba = neprazdny(hodnota<std::string>(t, {"collectionArtistName"})).value_or(info.interpret);
        info.rok = hodnota<std::string>(t, {"releaseDate"}).value_or("").substr(0, 4);
        info.zanr = hodnota<std::string>(t, {"primaryGenreName"}).value_or("");
        info.stopa = hodnota<int>(t, {"trackNumber"});
        info.stop = hodnota<int>(t, {"trackCount"});
        info.disk = hodnota<int>(t, {"discNumber"});
        info.cover = hodnota<std::string>(t, {"artworkUrl100"}).value_or("");
        if (size_t i = info.cover.find("100x100bb"); i != std::string::npos) {
            info.cover.replace(i, 9, "1000x1000bb");
        }

        Kandidat k{
            .nazev = info.nazev,
            .interpret = info.interpret,
            .album = hodnota<std::string>(t, {"collectionName"}).value_or(""),
            .delka = std::nullopt,
            .detail = std::move(info),
        };
        if (auto ms = hodnota<double>(t, {"trackTimeMillis"}); ms && *ms != 0) {
            k.delka = std::chrono::duration<double, std::milli>(*ms);
        }
        kandidati.push_back(std::move(k));
    }
    return kandidati;
}

Info Hledac::detail(const Kandidat& k) {
    if (const Info* info = std::get_if<Info>(&k.detail)) return *info;

    const auto& odkaz = std::get<OdkazDeezer>(k.detail);
    json skladba = http_.getJson("https://api.deezer.com/track/" + odkaz.id).value_or(json::object());
    auto [it, nove] = albaDeezer_.try_emplace(odkaz.albumId);
    if (nove) it->second = http_.getJson("https://api.deezer.com/album/" + odkaz.albumId).value_or(json::object());
    const json& album = it->second;

    std::vector<std::string> interpreti;
    for (const json& x : pole(skladba, {"contributors"})) {
        auto jmeno = hodnota<std::string>(x, {"name"});
        if (jmeno && !obsahuje(interpreti, *jmeno)) interpreti.push_back(std::move(*jmeno));
    }
    const json& zanry = pole(album, {"genres", "data"});

    Info info;
    info.nazev = hodnota<std::string>(skladba, {"title"}).value_or(k.nazev);
    info.interpret = interpreti.empty() ? k.interpret : spoj(interpreti, ", ");
    info.album = hodnota<std::string>(album, {"title"}).value_or(k.album);
    info.interpretAlba = hodnota<std::string>(album, {"artist", "name"}).value_or(k.interpret);
    info.rok = neprazdny(hodnota<std::string>(skladba, {"release_date"}))
                   .value_or(neprazdny(hodnota<std::string>(album, {"release_date"})).value_or(""))
                   .substr(0, 4);
    if (!zanry.empty()) info.zanr = hodnota<std::string>(zanry.front(), {"name"}).value_or("");
    info.stopa = hodnota<int>(skladba, {"track_position"});
    info.stop = hodnota<int>(album, {"nb_tracks"});
    info.disk = hodnota<int>(skladba, {"disk_number"});
    info.cover = neprazdny(hodnota<std::string>(album, {"cover_xl"})).value_or(odkaz.cover);
    return info;
}

Nalez Hledac::dohledej(const std::vector<std::string>& interpreti, const std::string& nazev,
                       std::optional<Sekundy> delka) {
    std::string hledanyText = dotaz(interpreti, nazev);
    std::optional<Kandidat> nejlepsi;
    double nejlepsiShoda = 0;

    auto vyhodnot = [&](std::vector<Kandidat> kandidati) {
        for (size_t i = 0; i < kandidati.size(); i++) {
            const Kandidat& k = kandidati[i];
            // pri stejnem skore vyhraje vysledek vys v seznamu
            double s = shoda(k, interpreti, nazev, delka)
                - 0.005 * static_cast<double>(i);
            if (s > nejlepsiShoda) {
                nejlepsi = std::move(kandidati[i]);
                nejlepsiShoda = s;
            }
        }
    };
    auto dostDobry = [&] { return nejlepsi && nejlepsiShoda >= minShoda_; };

    vyhodnot(hledejDeezer(hledanyText));
    // kompilace ("Indie Hits" apod.) zkus jeste vylepsit na iTunes
    if (!dostDobry() || jeKompilace(nejlepsi->album)) vyhodnot(hledejITunes(hledanyText));

    Nalez nalez{.shoda = nejlepsiShoda};
    if (!nejlepsi) return nalez;
    nalez.zdroj = nejlepsi->zdroj();
    nalez.nejblizsi = nejlepsi->interpret + " - " + nejlepsi->nazev;
    if (dostDobry()) nalez.info = detail(*nejlepsi);
    return nalez;
}

}  // namespace ps
