#pragma once

// Pomocne funkce pro JSON z webu (Spotify, Deezer, iTunes) a z nasich souboru.
// Data z webu nemaji zaruceny tvar, takze se do nich sahá jen pres
// hodnota<T>() a pole(): kdyz klic chybi nebo ma jiny typ, vrati nullopt /
// prazdne pole a nikdy nehazi.

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

#include <nlohmann/json.hpp>

namespace ps {

// ordered_json drzi poradi klicu, aby zapsany playlist.json mel klice
// v poradi id, nazev, interpret, delka
using json = nlohmann::ordered_json;

using CestaJson = std::initializer_list<std::string_view>;

// uzel na ceste klicu (napr. {"album", "title"}), nebo nullptr
inline const json* najdi(const json& j, CestaJson cesta) {
    const json* uzel = &j;
    for (std::string_view klic : cesta) {
        if (!uzel->is_object()) return nullptr;
        auto it = uzel->find(klic);
        if (it == uzel->end()) return nullptr;
        uzel = &*it;
    }
    return uzel;
}

template <class T>
std::optional<T> hodnota(const json& j, CestaJson cesta) {
    const json* uzel = najdi(j, cesta);
    if (!uzel) return std::nullopt;
    if constexpr (std::is_same_v<T, std::string>) {
        if (uzel->is_string()) return uzel->get<std::string>();
    } else {
        static_assert(std::is_arithmetic_v<T>);
        if (uzel->is_number()) return uzel->get<T>();
    }
    return std::nullopt;
}

// pole na ceste klicu, nebo prazdne pole
inline const json& pole(const json& j, CestaJson cesta) {
    static const json prazdne = json::array();
    const json* uzel = najdi(j, cesta);
    return uzel && uzel->is_array() ? *uzel : prazdne;
}

// prazdny text bere jako chybejici
inline std::optional<std::string> neprazdny(std::optional<std::string> text) {
    if (text && text->empty()) return std::nullopt;
    return text;
}

inline std::optional<json> parsujJson(std::string_view text) {
    json data = json::parse(text, nullptr, false);
    if (data.is_discarded()) return std::nullopt;
    return data;
}

}  // namespace ps
