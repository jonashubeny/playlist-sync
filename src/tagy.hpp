#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "http.hpp"
#include "metadata.hpp"
#include "pisnicka.hpp"
#include "preskakovane.hpp"

namespace ps {

struct Statistika {
    int stazeno = 0;
    int nalezeno = 0;
    std::vector<std::string> nenalezeno;  // jmena souboru
    int uzOtagovanych = 0;
    int preskoceno = 0;
};

struct NastaveniTagovani {
    double minShoda = 0.75;
    bool zkouska = false;      // -n: jen vypsat, nic nezapsat
    bool ulozitCover = false;  // --save-cover
};

// Dohleda metadata pisnicky a zapise je do mp3 jako ID3v2.3: nazev, interpret,
// interpret alba, album, rok, zanr, cislo stopy/disku a cover.
class Tagovac {
public:
    Tagovac(Http& http, Statistika& statistika, NastaveniTagovani nastaveni);

    // otaguje jeden soubor; chyba se jen vypise, aby nespadl cely beh
    void otaguj(const std::filesystem::path& soubor, const Pisnicka& p);

    // otaguje soubory, kterym chybi album nebo cover (s vynutit vsechny);
    // udaje o pisnicce bere z playlistu, jinak z nazvu souboru
    void otagujSoubory(const std::vector<std::filesystem::path>& soubory, const std::vector<Pisnicka>& playlist,
                       bool vynutit, const SeznamPreskakovanych& preskakovane);

private:
    void otagujNebohaz(const std::filesystem::path& soubor, const Pisnicka& p);

    Http& http_;
    Statistika& statistika_;
    NastaveniTagovani nastaveni_;
    Hledac hledac_;
};

}  // namespace ps
