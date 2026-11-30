#include "spotify.hpp"

#include <cmath>
#include <format>
#include <regex>
#include <stdexcept>
#include <unordered_map>

#include "vypis.hpp"

namespace ps {

namespace {

struct SkladbaSpotify {
    std::string uri;  // "spotify:track:<id>"
    std::string nazev;
    std::string interpret;
    std::optional<double> delkaMs;
};

// interpreti "A, B & C", kdyz chybi, tak podtitulek
SkladbaSpotify naSkladbu(const json& s) {
    std::vector<std::string> jmena;
    for (const json& a : pole(s, {"artists"})) {
        if (auto jmeno = hodnota<std::string>(a, {"name"})) jmena.push_back(std::move(*jmeno));
    }
    std::string interpret;
    for (size_t i = 0; i < jmena.size(); i++) {
        if (i > 0) interpret += (i + 1 == jmena.size()) ? " & " : ", ";
        interpret += jmena[i];
    }
    if (interpret.empty()) interpret = hodnota<std::string>(s, {"subtitle"}).value_or("");

    return {
        .uri = hodnota<std::string>(s, {"uri"}).value_or(""),
        .nazev = hodnota<std::string>(s, {"title"}).value_or(hodnota<std::string>(s, {"name"}).value_or("")),
        .interpret = std::move(interpret),
        .delkaMs = hodnota<double>(s, {"duration"}),
    };
}

std::string embedAdresa(const std::string& adresa) {
    static const std::regex reAdresa(R"((album|playlist|track|artist|episode)[/:]([A-Za-z0-9]{22}))");
    std::smatch m;
    if (adresa.find("spotify") == std::string::npos || !std::regex_search(adresa, m, reAdresa)) {
        throw std::runtime_error(std::format("Nerozumím adrese playlistu: {}", adresa));
    }
    return std::format("https://open.spotify.com/embed/{}/{}", m[1].str(), m[2].str());
}

std::string stahniStranku(Http& http, const std::string& embed) {
    using namespace std::chrono_literals;
    std::string html;
    for (int pokus = 1; pokus <= 3; pokus++) {
        auto odpoved = http.get(embed, 30s);
        if (!odpoved) {
            if (pokus == 3) throw std::runtime_error(std::format("Spotify neodpovídá: {}", embed));
            continue;
        }
        html = std::move(odpoved->telo);
        if (html.find("<html") != std::string::npos) break;
    }
    return html;
}

// data jsou jako JSON v <script id="__NEXT_DATA__" type="application/json">
json dataStranky(const std::string& html, const std::string& embed) {
    size_t znacka = html.find("id=\"__NEXT_DATA__\"");
    size_t od = znacka == std::string::npos ? znacka : html.find('>', znacka);
    size_t konec = od == std::string::npos ? od : html.find("</script>", od);
    if (konec == std::string::npos) {
        throw std::runtime_error(std::format(
            "Na stránce {} nejsou data playlistu, Spotify asi změnil stránku.", embed));
    }
    return parsujJson(std::string_view(html).substr(od + 1, konec - od - 1)).value_or(json());
}

std::vector<SkladbaSpotify> nactiSkladby(Http& http, const std::string& adresa) {
    std::string embed = embedAdresa(adresa);
    json data = dataStranky(stahniStranku(http, embed), embed);

    const json* entita = najdi(data, {"props", "pageProps", "state", "data", "entity"});
    if (!entita || !hodnota<std::string>(*entita, {"type"}) || !hodnota<std::string>(*entita, {"name"})) {
        throw std::runtime_error(std::format("Data ze stránky {} nemají očekávaný tvar.", embed));
    }

    std::vector<SkladbaSpotify> skladby;
    if (const json* seznam = najdi(*entita, {"trackList"}); seznam && seznam->is_array()) {
        for (const json& s : *seznam) skladby.push_back(naSkladbu(s));
    } else {
        skladby.push_back(naSkladbu(*entita));  // jedna skladba (odkaz na track)
    }
    return skladby;
}

}  // namespace

std::vector<Pisnicka> nactiZeSpotify(Http& http, const std::vector<std::string>& adresy) {
    constexpr std::string_view predpona = "spotify:track:";
    std::vector<Pisnicka> vysledek;
    std::unordered_map<std::string, size_t> poradi;  // id -> index ve vysledku

    for (const auto& adresa : adresy) {
        auto skladby = nactiSkladby(http, adresa);
        if (skladby.size() >= 100) {
            vypis("Pozor: playlist {} má aspoň 100 skladeb, zbytek se nenačte. Rozděl ho.", adresa);
        }
        for (auto& s : skladby) {
            if (!s.uri.starts_with("spotify:track")) continue;  // podcasty apod.
            std::string id = s.uri.starts_with(predpona) ? s.uri.substr(predpona.size()) : "";
            id = id.substr(0, id.find(':'));

            Pisnicka p{.nazev = std::move(s.nazev), .interpret = std::move(s.interpret)};
            if (!id.empty()) p.spotifyId = id;
            if (s.delkaMs && *s.delkaMs != 0) {
                p.delka = std::chrono::seconds(std::llround(*s.delkaMs / 1000));
            }

            // stejna skladba ve dvou playlistech: misto prvni, udaje posledni
            if (auto it = poradi.find(id); it != poradi.end()) {
                vysledek[it->second] = std::move(p);
            } else {
                poradi.emplace(id, vysledek.size());
                vysledek.push_back(std::move(p));
            }
        }
    }
    return vysledek;
}

}  // namespace ps
