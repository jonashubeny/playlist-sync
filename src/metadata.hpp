#pragma once

// Dohledani metadat skladby: hleda se na Deezeru, zalozne na iTunes.
// Kazdy vysledek dostane skore (viz shoda() v metadata.cpp) a vezme se
// nejlepsi nad minimalni hranici.

#include <chrono>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "http.hpp"
#include "json.hpp"

namespace ps {

using Sekundy = std::chrono::duration<double>;

// co se zapise do mp3; prazdny text / nullopt = v souboru nechat beze zmeny
struct Info {
    std::string nazev;
    std::string interpret;
    std::string album;
    std::string interpretAlba;
    std::string rok;
    std::string zanr;
    std::optional<int> stopa;
    std::optional<int> stop;  // pocet stop na albu
    std::optional<int> disk;
    std::string cover;  // URL obrazku
};

struct Nalez {
    std::optional<Info> info{};  // nullopt = nic dost dobreho
    double shoda = 0;            // skore nejlepsiho kandidata
    std::string zdroj{};         // "deezer" / "itunes"
    std::string nejblizsi{};     // "Interpret - Nazev" nejlepsiho kandidata, prazdne = zadny
};

class Hledac {
public:
    Hledac(Http& http, double minShoda) : http_(http), minShoda_(minShoda) {}

    Nalez dohledej(const std::vector<std::string>& interpreti, const std::string& nazev,
                   std::optional<Sekundy> delka);

private:
    struct Kandidat;

    std::vector<Kandidat> hledejDeezer(const std::string& dotaz);
    std::vector<Kandidat> hledejITunes(const std::string& dotaz);
    Info detail(const Kandidat& k);
    static double shoda(const Kandidat& k, const std::vector<std::string>& interpreti, const std::string& nazev,
                        std::optional<Sekundy> delka);

    Http& http_;
    double minShoda_;
    std::unordered_map<std::string, json> albaDeezer_;  // album id -> detail alba
    std::chrono::steady_clock::time_point posledniITunes_{};
};

}  // namespace ps
