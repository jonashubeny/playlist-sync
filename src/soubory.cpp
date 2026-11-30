#include "soubory.hpp"

#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include <pwd.h>
#include <unistd.h>

#include "text.hpp"

namespace ps {

namespace cesty {

const fs::path& slozkaProgramu() {
    static const fs::path slozka = [] {
        std::error_code chyba;
        fs::path exe = fs::read_symlink("/proc/self/exe", chyba);
        return chyba ? fs::current_path() : exe.parent_path();
    }();
    return slozka;
}

fs::path config() { return slozkaProgramu() / "config.json"; }
fs::path playlist() { return slozkaProgramu() / "playlist.json"; }
fs::path preskocit() { return slozkaProgramu() / "preskocit.txt"; }

}  // namespace cesty

std::optional<std::string> prectiSoubor(const fs::path& soubor) {
    std::ifstream f(soubor, std::ios::binary);
    if (!f) return std::nullopt;
    std::ostringstream obsah;
    obsah << f.rdbuf();
    if (f.bad()) return std::nullopt;
    return std::move(obsah).str();
}

namespace {

void zapis(const fs::path& soubor, std::string_view obsah, std::ios::openmode rezim) {
    std::ofstream f(soubor, std::ios::binary | rezim);
    f.write(obsah.data(), static_cast<std::streamsize>(obsah.size()));
    if (!f) throw std::runtime_error(std::format("nejde zapsat {}", soubor.string()));
}

fs::path domov() {
    if (const char* h = std::getenv("HOME"); h && *h) return h;
    if (const passwd* pw = getpwuid(getuid())) return pw->pw_dir;
    return "/";
}

}  // namespace

void zapisSoubor(const fs::path& soubor, std::string_view obsah) {
    zapis(soubor, obsah, std::ios::trunc);
}

void pripojKSouboru(const fs::path& soubor, std::string_view obsah) {
    zapis(soubor, obsah, std::ios::app);
}

fs::path rozbalCestu(std::string_view cesta) {
    fs::path p;
    if (cesta == "~" || cesta.starts_with("~/")) {
        p = domov().string() + std::string(cesta.substr(1));
    } else {
        p = cesta;
    }
    p = fs::absolute(p).lexically_normal();
    if (p.has_relative_path() && !p.has_filename()) p = p.parent_path();
    return p;
}

bool jeSoubor(const fs::path& cesta) {
    std::error_code chyba;
    return fs::is_regular_file(cesta, chyba);
}

bool jeSlozka(const fs::path& cesta) {
    std::error_code chyba;
    return fs::is_directory(cesta, chyba);
}

std::vector<fs::path> mp3VeSlozce(const fs::path& slozka) {
    std::vector<fs::path> vysledek;
    std::error_code chyba;
    for (auto it = fs::recursive_directory_iterator(slozka, fs::directory_options::skip_permission_denied, chyba);
         !chyba && it != fs::recursive_directory_iterator(); it.increment(chyba)) {
        if (konciNaMp3(it->path().filename().string())) vysledek.push_back(it->path());
    }
    return vysledek;
}

std::set<std::string> jmenaVeSlozce(const fs::path& slozka) {
    std::set<std::string> jmena;
    for (const auto& polozka : fs::directory_iterator(slozka)) {
        jmena.insert(polozka.path().filename().string());
    }
    return jmena;
}

}  // namespace ps
