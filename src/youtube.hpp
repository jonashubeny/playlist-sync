#pragma once

#include <filesystem>
#include <optional>

#include "pisnicka.hpp"

namespace ps {

// najde pisnicku na YouTube a stahne ji pres yt-dlp do slozky jako
// "<jmenoSouboru>.mp3"; vrati cestu k souboru, nebo nullopt (duvod vypise)
std::optional<std::filesystem::path> stahniMp3(const Pisnicka& p, const std::filesystem::path& slozka);

}  // namespace ps
