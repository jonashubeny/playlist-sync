#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"

namespace ps {

struct Pisnicka {
    std::optional<std::string> spotifyId{};  // nullopt = neni ze Spotify
    std::string nazev{};
    std::string interpret{};
    std::optional<std::chrono::seconds> delka{};
};

// "Interpret - Nazev" bez .mp3, zakazane znaky / \ : * ? " < > | nahradi _.
// Podle tohoto jmena se pozna, jestli uz je pisnicka stazena, takze kazda
// zmena tady zpusobi nove stahovani uz stazenych pisnicek na vsech zarizenich.
std::string jmenoSouboru(const Pisnicka& p);

// opacny smer: "Interpret1, Interpret2 - Nazev.mp3" -> Pisnicka; bez " - "
// je cele jmeno nazev a interpret je prazdny
Pisnicka pisnickaZNazvu(std::string_view jmeno);

// playlist.json: pole objektu {id, nazev, interpret, delka}
void to_json(json& j, const Pisnicka& p);
void from_json(const json& j, Pisnicka& p);

// ulozeny playlist z posledniho behu; kdyz soubor chybi nebo je rozbity,
// vrati prazdny seznam
std::vector<Pisnicka> nactiPlaylist(const std::filesystem::path& soubor);
void ulozPlaylist(const std::filesystem::path& soubor, const std::vector<Pisnicka>& playlist);

}  // namespace ps
