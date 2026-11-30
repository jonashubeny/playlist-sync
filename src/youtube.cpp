#include "youtube.hpp"

#include "proces.hpp"
#include "soubory.hpp"
#include "text.hpp"
#include "vypis.hpp"

namespace ps {

std::optional<fs::path> stahniMp3(const Pisnicka& p, const fs::path& slozka) {
    std::string jmeno = jmenoSouboru(p);
    fs::path cil = slozka / (jmeno + ".mp3");

    // % je v sablone nazvu yt-dlp specialni znak, %% je obycejne %
    std::string sablona = nahradVse((slozka / jmeno).string(), "%", "%%") + ".%(ext)s";

    VysledekProcesu v = spust("yt-dlp", {
        std::format("ytsearch1:{} - {} audio", p.interpret, p.nazev),
        "--extract-audio",
        "--audio-format", "mp3",
        "--audio-quality", "192K",
        "--no-playlist",
        "--quiet",
        "--no-warnings",
        "-o", sablona,
    });

    if (v.kod != 0) {
        std::string duvod = orizni(v.chyby);
        if (duvod.empty()) duvod = std::format("yt-dlp skončil s kódem {}", v.kod);
        vypis("nepodařilo se stáhnout: {}", duvod);
        return std::nullopt;
    }
    if (!jeSoubor(cil)) return std::nullopt;
    return cil;
}

}  // namespace ps
