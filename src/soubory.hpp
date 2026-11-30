#pragma once

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ps {

namespace fs = std::filesystem;

// soubory vedle binarky (/proc/self/exe, takze symlink funguje, kopie ne)
namespace cesty {
const fs::path& slozkaProgramu();
fs::path config();
fs::path playlist();
fs::path preskocit();
}  // namespace cesty

std::optional<std::string> prectiSoubor(const fs::path& soubor);
void zapisSoubor(const fs::path& soubor, std::string_view obsah);
void pripojKSouboru(const fs::path& soubor, std::string_view obsah);

// ~ na zacatku = domovska slozka; vysledek je absolutni cesta bez "/" na konci
fs::path rozbalCestu(std::string_view cesta);

bool jeSoubor(const fs::path& cesta);
bool jeSlozka(const fs::path& cesta);

// vsechna mp3 ve slozce vcetne podslozek
std::vector<fs::path> mp3VeSlozce(const fs::path& slozka);

// jmena vsech polozek primo ve slozce (bez podslozek)
std::set<std::string> jmenaVeSlozce(const fs::path& slozka);

}  // namespace ps
