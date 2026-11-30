#include "prepinace.hpp"

#include <charconv>
#include <format>
#include <string_view>

#include <getopt.h>

#include "soubory.hpp"

namespace ps {

namespace {

// hodnoty pro dlouhe prepinace bez kratke varianty
enum : int { OTAGOVAT = 1000, SAVE_COVER, MIN_SCORE };

constexpr option DLOUHE[] = {
    {"help", no_argument, nullptr, 'h'},
    {"otagovat", no_argument, nullptr, OTAGOVAT},
    {"dir", required_argument, nullptr, 'd'},
    {"pisnicka", required_argument, nullptr, 's'},
    {"preskocit", required_argument, nullptr, 'x'},
    {"dry-run", no_argument, nullptr, 'n'},
    {"force", no_argument, nullptr, 'f'},
    {"save-cover", no_argument, nullptr, SAVE_COVER},
    {"min-score", required_argument, nullptr, MIN_SCORE},
    {nullptr, 0, nullptr, 0},
};

// ":" na zacatku = chybejici hodnota vrati ':' misto '?'
constexpr const char* KRATKE = ":hd:s:x:nf";

double nactiMinShodu(const std::string& text) {
    double x = 0;
    auto [konec, chyba] = std::from_chars(text.data(), text.data() + text.size(), x);
    if (chyba != std::errc() || konec != text.data() + text.size() || !(x >= 0 && x <= 1)) {
        throw ChybaPrepinacu(std::format("--min-score musí být číslo od 0 do 1, ne \"{}\"", text));
    }
    return x;
}

}  // namespace

Volby nactiPrepinace(int argc, char** argv) {
    Volby v;
    opterr = 0;  // chyby vypisujeme sami, cesky
    int index = 0;
    for (int c; (c = getopt_long(argc, argv, KRATKE, DLOUHE, &index)) != -1;) {
        // dlouhy prepinac je vzdy cely v jednom argumentu, takze po nem
        // argv[optind - 1] zacina "--"
        auto jeDlouhy = [&](int posun) { return std::string_view(argv[optind - posun]).starts_with("--"); };
        auto jmeno = [&](int posun) {
            return jeDlouhy(posun) ? std::format("--{}", DLOUHE[index].name) : std::format("-{}", static_cast<char>(c));
        };

        if (c == '?') {
            if (optopt == 0) throw ChybaPrepinacu(std::format("neznámý přepínač '{}'", argv[optind - 1]));
            // '?' se znamym prepinacem = dlouhy prepinac bez hodnoty dostal "=hodnota"
            bool znamy = optopt >= OTAGOVAT || std::string_view("hdsxnf").find(static_cast<char>(optopt)) != std::string_view::npos;
            if (znamy) {
                std::string_view prepinac = argv[optind - 1];
                throw ChybaPrepinacu(std::format("přepínač '{}' nebere hodnotu", prepinac.substr(0, prepinac.find('='))));
            }
            throw ChybaPrepinacu(std::format("neznámý přepínač '-{}'", static_cast<char>(optopt)));
        }
        if (c == ':') {
            // pri chybe getopt_long nevyplni index, dlouhy prepinac je ale cely v argv
            std::string prepinac = jeDlouhy(1) ? argv[optind - 1] : std::format("-{}", static_cast<char>(optopt));
            throw ChybaPrepinacu(std::format("u přepínače '{}' chybí hodnota", prepinac));
        }

        // hodnota z dalsiho argumentu (ne -dX ani --dir=X), ktera vypada jako prepinac
        if (optarg && optarg == argv[optind - 1] && optarg[0] == '-' && optarg[1] != '\0') {
            throw ChybaPrepinacu(std::format("u přepínače '{}' chybí hodnota ('{}' vypadá jako další přepínač)",
                                             jmeno(2), optarg));
        }

        switch (c) {
            case 'h': v.napoveda = true; break;
            case OTAGOVAT: v.otagovat = true; break;
            case 'd': v.slozky.emplace_back(optarg); break;
            case 's': v.pisnicky.emplace_back(optarg); break;
            case 'x': v.preskocit.emplace_back(optarg); break;
            case 'n': v.zkouska = true; break;
            case 'f': v.vynutit = true; break;
            case SAVE_COVER: v.ulozitCover = true; break;
            case MIN_SCORE: v.minShoda = nactiMinShodu(optarg); break;
        }
    }
    v.volneArgumenty.assign(argv + optind, argv + argc);
    return v;
}

std::string napoveda() {
    return std::format(R"(Použití: ./playlist-sync [přepínače]

Stáhne nové písničky ze Spotify playlistů jako mp3 (přes yt-dlp z YouTube)
a otaguje je: název, interpret, album, rok, žánr, číslo stopy/disku a cover
alba. Metadata dohledává na Deezeru, záložně na iTunes.

Přepínače:
  -h, --help               vypíše tuto nápovědu a skončí
  --otagovat               po stažení projde všechna mp3 ve slozka_mp3
                           (i podsložky) a otaguje ty, kterým chybí album
                           nebo cover, třeba ručně stažené písničky
  -d, --dir SLOŽKA         nic nestahuj, jen otaguj mp3 v téhle složce
                           (i podsložky); lze zadat víckrát
  -s, --pisnicka NÁZEV     nic nestahuj, jen otaguj tuhle písničku: cesta
                           k souboru nebo část názvu (diakritika a velikost
                           písmen nevadí). Vždy znovu, seznam přeskakovaných
                           neplatí. Lze zadat víckrát. Hledá v -d, jinak
                           ve slozka_mp3.
  -x, --preskocit SOUBOR…  přidej soubory nebo vzory (*, ?) do seznamu
                           přeskakovaných a skonči
  -n, --dry-run            jen vypiš, co by se stalo, nic nestahuj
                           ani nezapisuj
  -f, --force              přetaguj i soubory, které už mají album i cover
  --save-cover             ulož cover i jako "Soubor.jpg" vedle mp3
  --min-score ČÍSLO        minimální shoda pro přijetí výsledku hledání
                           (0-1, výchozí 0.75)

Bez -d a -s:
  - načte playlisty a uloží jejich obsah do playlist.json
  - projde složku slozka_mp3 a stáhne písničky, jejichž soubor
    "Interpret - Název.mp3" tam ještě není (složku tak můžeš sdílet
    mezi víc zařízeními, každé dotáhne jen to, co chybí)
  - každou nově staženou písničku hned otaguje

Tagování:
  Interpret a název se berou ze Spotify, když je písnička v playlistu (u -d
  a -s z posledního playlist.json), jinak z názvu souboru
  "Interpret1, Interpret2 - Název.mp3". Délku skladby zjistí ffprobe.
  Soubory, které už mají album i cover, se přeskočí (pokud není --force),
  stejně jako soubory ze seznamu přeskakovaných. Nenalezené písničky
  dostanou aspoň interpreta a název a vypíšou se na konci.

Jak se hledá správná skladba:
  Hledá se na Deezeru, když nic dost dobrého nenajde (nebo najde jen
  kompilaci typu "Indie Hits"), zkusí ještě iTunes. Každý výsledek dostane
  skóre: 60 % podobnost názvu + 40 % podobnost interpreta, +0.05 když sedí
  délka (±3 s), -0.1 když se liší o víc než 20 s, -0.12 za kompilaci a
  -0.15 když nesedí remix/live/acoustic/... Výsledek pod --min-score se
  nepoužije. Skóre je vidět ve výpisu, např. [deezer, 0.95].

Co se zapíše do mp3 (ID3v2.3):
  název, interpret, interpret alba, album, rok, žánr, číslo stopy/počet
  stop, číslo disku a cover 1000x1000. Po otagování v Clementine:
  Nástroje → Prohledat celou sbírku znovu.

Příklady:
  ./playlist-sync                   stáhni nové písničky a otaguj je
  ./playlist-sync --otagovat        navíc otaguj i ručně přidané
  ./playlist-sync -n                jen ukaž, co by se stáhlo
  ./playlist-sync -d ~/Hudba        otaguj jinou složku, nic nestahuj
  ./playlist-sync -s faded          přetaguj jednu písničku
  ./playlist-sync -x "Alex G - *"   tyhle soubory příště přeskoč

Konfigurace ({}):
  playlist_url   URL playlistu/alba na Spotify, nebo pole URL. Spotify vrací
                 nejvýš 100 skladeb na playlist, větší je potřeba rozdělit.
  slozka_mp3     kam ukládat mp3, ~ = domovská složka

Soubory vedle programu:
  playlist.json  poslední načtený obsah playlistů
  preskocit.txt  seznam přeskakovaných souborů, jeden název nebo vzor
                 na řádek (řádky začínající # se ignorují)

Písnička se pozná podle názvu souboru. Když soubor přejmenuješ nebo smažeš,
stáhne se znovu.

Vyžaduje: yt-dlp a ffmpeg (s ffprobe) v PATH.
Sestavení a podrobný popis: README.md vedle programu.)",
                       cesty::config().string());
}

}  // namespace ps
