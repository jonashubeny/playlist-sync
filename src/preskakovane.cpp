#include "preskakovane.hpp"

#include <algorithm>
#include <set>

#include "soubory.hpp"
#include "text.hpp"
#include "vypis.hpp"

namespace ps {

namespace {

// * = libovolny pocet znaku, ? = prave jeden znak, ostatni znaky doslova
// (i [ ], takze vzorem muze byt primo nazev souboru se zavorkami)
bool odpovidaVzoru(std::u32string_view text, std::u32string_view vzor) {
    size_t t = 0, v = 0;
    size_t hvezda = std::u32string_view::npos, zaHvezdou = 0;
    while (t < text.size()) {
        if (v < vzor.size() && vzor[v] == U'*') {
            hvezda = v++;
            zaHvezdou = t;
        } else if (v < vzor.size() && (vzor[v] == U'?' || vzor[v] == text[t])) {
            t++;
            v++;
        } else if (hvezda != std::u32string_view::npos) {
            // posledni * pohlti o znak vic a zkusi se to znovu
            v = hvezda + 1;
            t = ++zaHvezdou;
        } else {
            return false;
        }
    }
    while (v < vzor.size() && vzor[v] == U'*') v++;
    return v == vzor.size();
}

}  // namespace

SeznamPreskakovanych SeznamPreskakovanych::nacti(const fs::path& soubor) {
    SeznamPreskakovanych seznam;
    auto text = prectiSoubor(soubor);
    if (!text) return seznam;
    for (const auto& radek : rozdel(*text, "\n")) {
        std::string polozka = orizni(radek);
        if (polozka.empty() || polozka.starts_with('#')) continue;
        seznam.vzory_.push_back(naZnaky(polozka));
        seznam.polozky_.push_back(std::move(polozka));
    }
    return seznam;
}

bool SeznamPreskakovanych::obsahuje(const fs::path& soubor) const {
    if (vzory_.empty()) return false;
    std::u32string jmeno = naZnaky(soubor.filename().string());
    std::u32string cesta = naZnaky(soubor.string());
    return std::ranges::any_of(vzory_, [&](const std::u32string& vzor) {
        return odpovidaVzoru(jmeno, vzor) || odpovidaVzoru(cesta, vzor);
    });
}

void pridejDoPreskakovanych(const fs::path& soubor, const std::vector<std::string>& polozky) {
    auto seznam = SeznamPreskakovanych::nacti(soubor);
    std::set<std::string> uzTam(seznam.polozky().begin(), seznam.polozky().end());
    std::vector<std::string> pridat;
    for (const auto& x : polozky) {
        std::string polozka = jeSoubor(rozbalCestu(x)) ? fs::path(x).filename().string() : x;
        if (!uzTam.contains(polozka) && std::ranges::find(pridat, polozka) == pridat.end()) {
            pridat.push_back(std::move(polozka));
        }
    }

    if (!fs::exists(soubor)) {
        zapisSoubor(soubor,
                    "# Soubory, které playlist-sync při tagování přeskočí.\n"
                    "# Jeden název souboru nebo vzor (*, ?) na řádek.\n");
    }
    std::string text;
    for (const auto& x : pridat) text += x + "\n";
    pripojKSouboru(soubor, text);

    for (const auto& x : pridat) vypis("+ {}", x);
    vypis("Přidáno {} položek do {}", pridat.size(), soubor.string());
}

}  // namespace ps
