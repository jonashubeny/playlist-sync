#include "pisnicka.hpp"

#include <algorithm>
#include <cmath>

#include "soubory.hpp"
#include "text.hpp"

namespace ps {

std::string jmenoSouboru(const Pisnicka& p) {
    constexpr std::string_view zakazane = "/\\:*?\"<>|";
    std::string jmeno = p.interpret + " - " + p.nazev;
    std::ranges::replace_if(jmeno, [&](char c) { return zakazane.find(c) != zakazane.npos; }, '_');
    return orizni(jmeno);
}

Pisnicka pisnickaZNazvu(std::string_view jmeno) {
    std::string bezPripony = bezMp3(jmeno);
    size_t oddelovac = bezPripony.find(" - ");
    if (oddelovac == std::string::npos) {
        return {.nazev = orizni(bezPripony)};
    }
    return {
        .nazev = orizni(std::string_view(bezPripony).substr(oddelovac + 3)),
        .interpret = orizni(std::string_view(bezPripony).substr(0, oddelovac)),
    };
}

void to_json(json& j, const Pisnicka& p) {
    j = json{
        {"id", p.spotifyId ? json(*p.spotifyId) : json(nullptr)},
        {"nazev", p.nazev},
        {"interpret", p.interpret},
        {"delka", p.delka ? json(p.delka->count()) : json(nullptr)},
    };
}

void from_json(const json& j, Pisnicka& p) {
    p.spotifyId = neprazdny(hodnota<std::string>(j, {"id"}));
    p.nazev = hodnota<std::string>(j, {"nazev"}).value_or("");
    p.interpret = hodnota<std::string>(j, {"interpret"}).value_or("");
    p.delka.reset();
    if (auto delka = hodnota<double>(j, {"delka"})) {
        p.delka = std::chrono::seconds(std::llround(*delka));
    }
}

std::vector<Pisnicka> nactiPlaylist(const std::filesystem::path& soubor) {
    std::vector<Pisnicka> playlist;
    auto text = prectiSoubor(soubor);
    auto data = text ? parsujJson(*text) : std::nullopt;
    if (data && data->is_array()) {
        for (const json& polozka : *data) playlist.push_back(polozka.get<Pisnicka>());
    }
    return playlist;
}

void ulozPlaylist(const std::filesystem::path& soubor, const std::vector<Pisnicka>& playlist) {
    json data = playlist;
    zapisSoubor(soubor, data.dump(2, ' ', false, json::error_handler_t::replace));
}

}  // namespace ps
