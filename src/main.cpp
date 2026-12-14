// playlist-sync: stahne pisnicky ze Spotify playlistu jako mp3 (pres yt-dlp
// z YouTube) a otaguje je (Deezer, zalozne iTunes).
//
// Sestaveni:  cmake -B build && cmake --build build
// Binarka ./playlist-sync vznikne v koreni projektu a config.json,
// playlist.json a preskocit.txt hleda vedle sebe.

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <pwd.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <nlohmann/json.hpp>
#include <utf8proc.h>
#include <curl/curl.h>
#include <attachedpictureframe.h>
#include <id3v2tag.h>
#include <mpegfile.h>
#include <textidentificationframe.h>

extern char** environ;

namespace ps {

// ========== vypis ==========

inline constexpr std::string_view PROGRAM = "./playlist-sync";

template <class... A>
void vypis(std::format_string<A...> f, A&&... a) {
    std::cout << std::format(f, std::forward<A>(a)...) << '\n';
}

template <class... A>
void vypisChybu(std::format_string<A...> f, A&&... a) {
    std::cerr << std::format(f, std::forward<A>(a)...) << '\n';
}

// chyba, kterou zpusobil uzivatel (spatny config, neexistujici slozka, ...);
// main ji vypise tak, jak je, bez predpony "Chyba:"
class ChybaUzivatele : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// ========== json ==========

// Pomocne funkce pro JSON z webu (Spotify, Deezer, iTunes) a z nasich souboru.
// Data z webu nemaji zaruceny tvar, takze se do nich sahá jen pres
// hodnota<T>() a pole(): kdyz klic chybi nebo ma jiny typ, vrati nullopt /
// prazdne pole a nikdy nehazi.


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

// ========== text ==========

namespace {

const utf8proc_uint8_t* bajty(std::string_view s) {
    return reinterpret_cast<const utf8proc_uint8_t*>(s.data());
}

// dekoduje jeden znak od pozice i; vrati znak a pocet bajtu (neplatny bajt = 1)
std::pair<char32_t, size_t> dalsiZnak(std::string_view s, size_t i) {
    utf8proc_int32_t kod;
    auto n = utf8proc_iterate(bajty(s) + i, static_cast<utf8proc_ssize_t>(s.size() - i), &kod);
    if (n <= 0) return {0xDC00 + static_cast<unsigned char>(s[i]), 1};
    return {static_cast<char32_t>(kod), static_cast<size_t>(n)};
}

void pridejZnak(std::string& s, char32_t kod) {
    utf8proc_uint8_t buf[4];
    auto n = utf8proc_encode_char(static_cast<utf8proc_int32_t>(kod), buf);
    s.append(reinterpret_cast<const char*>(buf), static_cast<size_t>(n));
}

bool jeMezera(char32_t k) {
    return (k >= 0x09 && k <= 0x0d) || k == 0x20 || k == 0xa0 || k == 0x1680
        || (k >= 0x2000 && k <= 0x200a) || k == 0x2028 || k == 0x2029 || k == 0x202f
        || k == 0x205f || k == 0x3000 || k == 0xfeff;
}

}  // namespace

std::string maleAscii(std::string_view s) {
    std::string vysledek(s);
    for (char& c : vysledek) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return vysledek;
}

// pripona .mp3 bez ohledu na velikost pismen
bool konciNaMp3(std::string_view jmeno) {
    return jmeno.size() >= 4 && maleAscii(jmeno.substr(jmeno.size() - 4)) == ".mp3";
}

std::string bezMp3(std::string_view jmeno) {
    return std::string(konciNaMp3(jmeno) ? jmeno.substr(0, jmeno.size() - 4) : jmeno);
}

std::string nahradVse(std::string s, std::string_view co, std::string_view cim) {
    for (size_t i = s.find(co); i != std::string::npos; i = s.find(co, i + cim.size())) {
        s.replace(i, co.size(), cim);
    }
    return s;
}

// rozdeli text podle oddelovace; vzdy vrati aspon jednu (treba prazdnou) cast
std::vector<std::string> rozdel(std::string_view s, std::string_view oddelovac) {
    std::vector<std::string> casti;
    size_t zacatek = 0;
    for (size_t i = s.find(oddelovac); i != std::string_view::npos; i = s.find(oddelovac, zacatek)) {
        casti.emplace_back(s.substr(zacatek, i - zacatek));
        zacatek = i + oddelovac.size();
    }
    casti.emplace_back(s.substr(zacatek));
    return casti;
}

std::string spoj(const std::vector<std::string>& casti, std::string_view oddelovac) {
    std::string vysledek;
    for (size_t i = 0; i < casti.size(); i++) {
        if (i > 0) vysledek += oddelovac;
        vysledek += casti[i];
    }
    return vysledek;
}

// orizne bile znaky na obou koncich vcetne Unicode mezer (NBSP, U+2000..200A,
// U+3000, BOM, ...). Pouziva ho jmenoSouboru, takze se sada znaku nesmi menit.
std::string orizni(std::string_view s) {
    // zacatek: preskakovat mezery zepredu; konec: pamatovat si konec
    // posledniho znaku, ktery neni mezera
    size_t od = s.size(), po = 0;
    for (size_t i = 0; i < s.size();) {
        auto [kod, delka] = dalsiZnak(s, i);
        if (!jeMezera(kod)) {
            if (od == s.size()) od = i;
            po = i + delka;
        }
        i += delka;
    }
    return od < po ? std::string(s.substr(od, po - od)) : std::string();
}

// Unicode NFKD (rozlozi "e" s hackem na "e" + kombinujici hacek)
std::string nfkd(std::string_view s) {
    utf8proc_uint8_t* vystup = nullptr;
    auto n = utf8proc_map(bajty(s), static_cast<utf8proc_ssize_t>(s.size()), &vystup,
                          static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_DECOMPOSE | UTF8PROC_COMPAT));
    std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)> hlidac(vystup, &std::free);
    if (n < 0) return std::string(s);  // neplatne UTF-8, nechat jak je
    return std::string(reinterpret_cast<const char*>(vystup), static_cast<size_t>(n));
}

// mala pismena bez diakritiky, pro hledani v -s
std::string bezDiakritiky(std::string_view text) {
    std::string rozlozeny = nfkd(text);
    std::string vysledek;
    for (size_t i = 0; i < rozlozeny.size();) {
        auto [kod, delka] = dalsiZnak(rozlozeny, i);
        if (kod >= 0xDC00 && kod <= 0xDCFF) {
            vysledek.append(rozlozeny, i, delka);  // neplatny bajt beze zmeny
        } else if (kod < 0x300 || kod > 0x36f) {  // bez kombinujicich znaku
            pridejZnak(vysledek, static_cast<char32_t>(utf8proc_tolower(static_cast<utf8proc_int32_t>(kod))));
        }
        i += delka;
    }
    return vysledek;
}

// mala pismena (Unicode, bez rozkladu diakritiky); porovnani nazvu souboru
// se serverem, ktery pouziva toLowerCase()
std::string maleZnaky(std::string_view text) {
    std::string vysledek;
    for (size_t i = 0; i < text.size();) {
        auto [kod, delka] = dalsiZnak(text, i);
        if (kod >= 0xDC00 && kod <= 0xDCFF) {
            vysledek.append(text, i, delka);  // neplatny bajt beze zmeny
        } else {
            pridejZnak(vysledek, static_cast<char32_t>(utf8proc_tolower(static_cast<utf8proc_int32_t>(kod))));
        }
        i += delka;
    }
    return vysledek;
}

// text jako posloupnost Unicode znaku; neplatny bajt b se prevede na
// U+DC00 + b (nikdy nekoliduje s platnym znakem)
std::u32string naZnaky(std::string_view s) {
    std::u32string znaky;
    for (size_t i = 0; i < s.size();) {
        auto [kod, delka] = dalsiZnak(s, i);
        znaky += kod;
        i += delka;
    }
    return znaky;
}

// ========== proces ==========

struct VysledekProcesu {
    int kod = -1;  // -1 = nespustil se nebo ho zabil signal
    std::string vystup;
    std::string chyby;
};

namespace {

// vlastni file descriptor, zavre se v destruktoru
class Fd {
public:
    Fd() = default;
    explicit Fd(int fd) : fd_(fd) {}
    Fd(Fd&& jiny) noexcept : fd_(std::exchange(jiny.fd_, -1)) {}
    Fd& operator=(Fd&& jiny) noexcept {
        if (this != &jiny) {
            zavri();
            fd_ = std::exchange(jiny.fd_, -1);
        }
        return *this;
    }
    ~Fd() { zavri(); }

    int get() const { return fd_; }
    explicit operator bool() const { return fd_ >= 0; }
    void zavri() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }

private:
    int fd_ = -1;
};

struct Roura {
    Fd cteni;
    Fd zapis;
};

// roura s O_CLOEXEC, aby ji spusteny program nezdedil (dostane jen dup2 kopii)
bool vytvorRouru(Roura& roura, std::string& chyba) {
    int fd[2];
    if (pipe2(fd, O_CLOEXEC) != 0) {
        chyba = std::strerror(errno);
        return false;
    }
    roura.cteni = Fd(fd[0]);
    roura.zapis = Fd(fd[1]);
    return true;
}

class AkceSpusteni {
public:
    AkceSpusteni() { posix_spawn_file_actions_init(&akce_); }
    ~AkceSpusteni() { posix_spawn_file_actions_destroy(&akce_); }
    AkceSpusteni(const AkceSpusteni&) = delete;
    AkceSpusteni& operator=(const AkceSpusteni&) = delete;
    posix_spawn_file_actions_t* get() { return &akce_; }

private:
    posix_spawn_file_actions_t akce_;
};

// stdout i stderr se ctou zaroven, jinak by se program mohl zaseknout
// na plne roure
void prectiVse(Fd& vystup, Fd& chyby, VysledekProcesu& v) {
    std::array<Fd*, 2> zdroje = {&vystup, &chyby};
    std::array<std::string*, 2> cile = {&v.vystup, &v.chyby};
    std::array<char, 65536> buf;
    while (vystup || chyby) {
        std::array<pollfd, 2> roury{};
        for (size_t i = 0; i < 2; i++) roury[i] = {zdroje[i]->get(), POLLIN, 0};
        if (poll(roury.data(), roury.size(), -1) < 0) {
            if (errno == EINTR) continue;
            return;
        }
        for (size_t i = 0; i < 2; i++) {
            if (!*zdroje[i] || !(roury[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            ssize_t n = ::read(zdroje[i]->get(), buf.data(), buf.size());
            if (n > 0) {
                cile[i]->append(buf.data(), static_cast<size_t>(n));
            } else if (n == 0 || errno != EINTR) {
                zdroje[i]->zavri();
            }
        }
    }
}

}  // namespace

// spusti program bez shellu (hleda ho v PATH), stdin je /dev/null,
// pocka na konec a vrati jeho stdout a stderr
VysledekProcesu spust(const std::string& program, const std::vector<std::string>& argumenty) {
    VysledekProcesu v;
    Roura vystup, chyby;
    if (!vytvorRouru(vystup, v.chyby) || !vytvorRouru(chyby, v.chyby)) return v;

    AkceSpusteni akce;
    posix_spawn_file_actions_addopen(akce.get(), STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(akce.get(), vystup.zapis.get(), STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(akce.get(), chyby.zapis.get(), STDERR_FILENO);

    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(program.c_str()));
    for (const auto& a : argumenty) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    pid_t pid;
    int r = posix_spawnp(&pid, program.c_str(), akce.get(), nullptr, argv.data(), environ);
    // zapisovaci konce patri uz jen potomkovi, jinak by cteni nikdy neskoncilo
    vystup.zapis.zavri();
    chyby.zapis.zavri();
    if (r != 0) {
        v.chyby = std::format("{} nejde spustit: {}", program, std::strerror(r));
        return v;
    }

    prectiVse(vystup.cteni, chyby.cteni, v);

    int stav = 0;
    while (waitpid(pid, &stav, 0) < 0 && errno == EINTR) {
    }
    v.kod = WIFEXITED(stav) ? WEXITSTATUS(stav) : -1;
    return v;
}

// ========== soubory ==========

namespace fs = std::filesystem;

// soubory vedle binarky (/proc/self/exe, takze symlink funguje, kopie ne)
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

// ~ na zacatku = domovska slozka; vysledek je absolutni cesta bez "/" na konci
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

// vsechna mp3 ve slozce vcetne podslozek
std::vector<fs::path> mp3VeSlozce(const fs::path& slozka) {
    std::vector<fs::path> vysledek;
    std::error_code chyba;
    for (auto it = fs::recursive_directory_iterator(slozka, fs::directory_options::skip_permission_denied, chyba);
         !chyba && it != fs::recursive_directory_iterator(); it.increment(chyba)) {
        if (konciNaMp3(it->path().filename().string())) vysledek.push_back(it->path());
    }
    return vysledek;
}

// jmena vsech polozek primo ve slozce (bez podslozek)
std::set<std::string> jmenaVeSlozce(const fs::path& slozka) {
    std::set<std::string> jmena;
    for (const auto& polozka : fs::directory_iterator(slozka)) {
        jmena.insert(polozka.path().filename().string());
    }
    return jmena;
}

// jmena mp3 souboru primo ve slozce (bez podslozek), serazena
std::vector<std::string> mp3VKoreni(const fs::path& slozka) {
    std::vector<std::string> jmena;
    for (const auto& jmeno : jmenaVeSlozce(slozka)) {
        if (konciNaMp3(jmeno) && jeSoubor(slozka / jmeno)) jmena.push_back(jmeno);
    }
    return jmena;
}

// ========== http ==========

struct OdpovedHttp {
    long kod = 0;
    std::string telo;
    std::string typ;  // Content-Type
};

struct Obrazek {
    std::string data;
    std::string mime;
};

using Parametry = std::vector<std::pair<std::string, std::string>>;

struct PozadavekHttp {
    std::string metoda = "GET";
    std::string adresa;
    std::vector<std::string> hlavicky{};  // "Jmeno: hodnota"
    std::optional<std::string> telo{};
    std::chrono::milliseconds limit{30000};
};

// HTTP klient nad libcurl. Jedno spojeni se pouziva pro vsechny pozadavky
// (keep-alive), takze opakovane dotazy na Deezer jsou rychlejsi.
class Http {
public:
    Http();
    Http(const Http&) = delete;
    Http& operator=(const Http&) = delete;

    // nullopt = sitova chyba nebo timeout; HTTP chyba (404, ...) je odpoved
    std::optional<OdpovedHttp> posli(const PozadavekHttp& pozadavek);

    std::optional<OdpovedHttp> get(const std::string& adresa, std::chrono::milliseconds limit);

    // GET s parametry v URL, odpoved jako JSON; zkusi to 3x, pri prekroceni
    // kvoty Deezeru chvili pocka
    std::optional<json> getJson(const std::string& adresa, const Parametry& parametry = {});

    // obrazek (cover); nullopt, kdyz server nevrati 2xx
    std::optional<Obrazek> getObrazek(const std::string& adresa);

private:
    std::string zakoduj(const std::string& text);

    struct Uvolni {
        void operator()(CURL* curl) const { curl_easy_cleanup(curl); }
    };
    std::unique_ptr<CURL, Uvolni> curl_;
};

namespace {

constexpr const char* UA = "playlist-sync/1.0";

// curl_global_init/cleanup jednou za beh programu
struct CurlGlobalne {
    CurlGlobalne() {
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
            throw std::runtime_error("libcurl se nepodařilo inicializovat");
        }
    }
    ~CurlGlobalne() { curl_global_cleanup(); }
};

size_t pridejData(char* data, size_t velikost, size_t pocet, void* cil) {
    static_cast<std::string*>(cil)->append(data, velikost * pocet);
    return velikost * pocet;
}

struct UvolniSeznam {
    void operator()(curl_slist* seznam) const { curl_slist_free_all(seznam); }
};

}  // namespace

Http::Http() {
    static const CurlGlobalne globalne;
    curl_.reset(curl_easy_init());
    if (!curl_) throw std::runtime_error("libcurl se nepodařilo inicializovat");
}

std::optional<OdpovedHttp> Http::posli(const PozadavekHttp& pozadavek) {
    CURL* curl = curl_.get();
    OdpovedHttp odpoved;
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, pozadavek.adresa.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, UA);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(pozadavek.limit.count()));
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, pridejData);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &odpoved.telo);

    std::unique_ptr<curl_slist, UvolniSeznam> hlavicky;
    for (const auto& h : pozadavek.hlavicky) {
        curl_slist* novy = curl_slist_append(hlavicky.get(), h.c_str());
        if (!novy) throw std::runtime_error("curl_slist_append selhal");
        (void)hlavicky.release();
        hlavicky.reset(novy);
    }
    if (hlavicky) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hlavicky.get());
    if (pozadavek.telo) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, pozadavek.telo->data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(pozadavek.telo->size()));
    }
    // s telem je to POST sam od sebe, jine metody (PUT, ...) se musi rict
    if (pozadavek.metoda != "GET" && pozadavek.metoda != "POST") {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, pozadavek.metoda.c_str());
    }

    CURLcode vysledek = curl_easy_perform(curl);
    // curl si drzi ukazatel na hlavicky, pred jejich uvolnenim ho smazat
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, nullptr);
    if (vysledek != CURLE_OK) return std::nullopt;

    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &odpoved.kod);
    char* typ = nullptr;
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &typ);
    if (typ) odpoved.typ = typ;
    return odpoved;
}

std::optional<OdpovedHttp> Http::get(const std::string& adresa, std::chrono::milliseconds limit) {
    return posli({.adresa = adresa, .limit = limit});
}

std::string Http::zakoduj(const std::string& text) {
    std::unique_ptr<char, decltype(&curl_free)> vysledek(
        curl_easy_escape(curl_.get(), text.data(), static_cast<int>(text.size())), &curl_free);
    if (!vysledek) throw std::runtime_error("curl_easy_escape selhal");
    return vysledek.get();
}

std::optional<json> Http::getJson(const std::string& adresa, const Parametry& parametry) {
    using namespace std::chrono_literals;
    std::string url = adresa;
    char oddelovac = '?';
    for (const auto& [klic, hodnota] : parametry) {
        url += oddelovac + zakoduj(klic) + "=" + zakoduj(hodnota);
        oddelovac = '&';
    }

    for (int pokus = 1; pokus <= 3; pokus++) {
        auto odpoved = get(url, 15s);
        auto data = odpoved ? parsujJson(odpoved->telo) : std::nullopt;
        if (!data) {
            std::this_thread::sleep_for(2s * pokus);
            continue;
        }
        // Deezer vraci prekroceni kvoty jako {"error": {"code": 4}}
        if (hodnota<int>(*data, {"error", "code"}) == 4) {
            std::this_thread::sleep_for(5s);
            continue;
        }
        return data;
    }
    return std::nullopt;
}

std::optional<Obrazek> Http::getObrazek(const std::string& adresa) {
    using namespace std::chrono_literals;
    auto odpoved = get(adresa, 20s);
    if (!odpoved || odpoved->kod < 200 || odpoved->kod > 299) return std::nullopt;
    std::string mime = orizni(std::string_view(odpoved->typ).substr(0, odpoved->typ.find(';')));
    return Obrazek{std::move(odpoved->telo), mime.empty() ? "image/jpeg" : std::move(mime)};
}

// ========== pisnicka ==========

struct Pisnicka {
    std::optional<std::string> spotifyId{};  // nullopt = neni ze Spotify
    std::string nazev{};
    std::string interpret{};
    std::optional<std::chrono::seconds> delka{};
};

// "Interpret - Nazev" bez .mp3, zakazane znaky / \ : * ? " < > | nahradi _.
// Podle tohoto jmena se pozna, jestli uz je pisnicka stazena, takze kazda
// zmena tady zpusobi nove stahovani uz stazenych pisnicek na vsech zarizenich.
std::string jmenoSouboru(const Pisnicka& p) {
    constexpr std::string_view zakazane = "/\\:*?\"<>|";
    std::string jmeno = p.interpret + " - " + p.nazev;
    std::ranges::replace_if(jmeno, [&](char c) { return zakazane.find(c) != zakazane.npos; }, '_');
    return orizni(jmeno);
}

// opacny smer: "Interpret1, Interpret2 - Nazev.mp3" -> Pisnicka; bez " - "
// je cele jmeno nazev a interpret je prazdny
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

// playlist.json: pole objektu {id, nazev, interpret, delka}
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

// ulozeny playlist z posledniho behu; kdyz soubor chybi nebo je rozbity,
// vrati prazdny seznam
std::vector<Pisnicka> nactiPlaylist(const fs::path& soubor) {
    std::vector<Pisnicka> playlist;
    auto text = prectiSoubor(soubor);
    auto data = text ? parsujJson(*text) : std::nullopt;
    if (data && data->is_array()) {
        for (const json& polozka : *data) playlist.push_back(polozka.get<Pisnicka>());
    }
    return playlist;
}

void ulozPlaylist(const fs::path& soubor, const std::vector<Pisnicka>& playlist) {
    json data = playlist;
    zapisSoubor(soubor, data.dump(2, ' ', false, json::error_handler_t::replace));
}

// ========== server ==========

// Sdileny seznam pisnicek na serveru (server/seznam-server.js):
// GET /pisnicky vrati pole zaznamu, POST /pisnicky prijme pole a uz ulozene
// (stejne id nebo soubor bez ohledu na velikost pismen) tise preskoci.
// POST /pisnicky/odkaz { soubor, odkaz } nastavi odkaz, odkud se stahuje.
// GET /pisnicky/smazane vrati [{ soubor, id }] smazane na webu.

struct ZaznamServeru {
    Pisnicka pisnicka{};
    std::string soubor{};  // "Interpret - Nazev.mp3", klic pro porovnani
    std::string odkud{};   // "spotify" / "local"
    std::string pridal{};  // doplnuje server
    std::optional<std::string> odkaz{};  // odkud stahnout (YouTube...), jinak hledat
};

// server neodpovida nebo vratil nesmysl; volajici vypise varovani a pokracuje
class ChybaServeru : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// klic pro porovnani nazvu souboru, stejne jako na serveru
std::string klicSouboru(std::string_view soubor) {
    return maleZnaky(soubor);
}

// nazev souboru ze serveru musi byt obycejne jmeno v jedne slozce
// (zadne "../", "/"), jinak by se zapisovalo mimo slozka_mp3
bool platnyNazevSouboru(std::string_view soubor) {
    return konciNaMp3(soubor) && soubor.size() > 4 && !soubor.starts_with('.')
        && soubor.find('/') == std::string_view::npos && soubor.find('\0') == std::string_view::npos;
}

void to_json(json& j, const ZaznamServeru& z) {
    j = z.pisnicka;
    j["soubor"] = z.soubor;
    j["odkud"] = z.odkud;
}

void from_json(const json& j, ZaznamServeru& z) {
    z.pisnicka = j.get<Pisnicka>();
    z.soubor = hodnota<std::string>(j, {"soubor"}).value_or("");
    z.odkud = hodnota<std::string>(j, {"odkud"}).value_or("");
    z.pridal = hodnota<std::string>(j, {"pridal"}).value_or("");
    // jen http(s), at se yt-dlp nepreda nic divneho
    if (auto odkaz = hodnota<std::string>(j, {"odkaz"})) {
        if (odkaz->starts_with("https://") || odkaz->starts_with("http://")) z.odkaz = std::move(*odkaz);
    }
}

class Server {
public:
    // adresa bez "/" na konci, napr. "http://100.64.0.1:3456"
    Server(Http& http, std::string adresa, std::string token)
        : http_(http), adresa_(std::move(adresa)), token_(std::move(token)) {}

    const std::string& adresa() const { return adresa_; }

    // cely seznam; nedostupny server = ChybaServeru, spatny token = ChybaUzivatele
    std::vector<ZaznamServeru> stahniSeznam();

    // pisnicky smazane na webu (jen soubor a id), ty se nenahravaji;
    // starsi server bez /pisnicky/smazane = prazdny seznam
    std::vector<ZaznamServeru> stahniSmazane();

    // posle zaznamy jednim POSTem, vrati pocet opravdu pridanych
    int nahraj(const std::vector<ZaznamServeru>& zaznamy);

    // nastavi odkaz pisnicky (nullopt = smazat); chyba = ChybaServeru
    void nastavOdkaz(const std::string& soubor, const std::optional<std::string>& odkaz);

private:
    json pozadavek(const std::string& metoda, const std::string& cesta, std::optional<std::string> telo);

    Http& http_;
    std::string adresa_;
    std::string token_;
};

json Server::pozadavek(const std::string& metoda, const std::string& cesta, std::optional<std::string> telo) {
    using namespace std::chrono_literals;
    PozadavekHttp p{
        .metoda = metoda,
        .adresa = adresa_ + cesta,
        .hlavicky = {"Authorization: Bearer " + token_},
        .telo = std::move(telo),
        .limit = 30s,
    };
    if (p.telo) p.hlavicky.push_back("Content-Type: application/json; charset=utf-8");

    auto odpoved = http_.posli(p);
    if (!odpoved) throw ChybaServeru(std::format("server {} neodpovídá", adresa_));
    if (odpoved->kod == 401) {
        throw ChybaUzivatele(std::format(
            "Server {} odmítl token (401). Nastav platný token: {} --token TOKEN\n"
            "Nový token vytvoří správce serveru: node seznam-server.js --novy-token JMÉNO",
            adresa_, PROGRAM));
    }
    auto data = parsujJson(odpoved->telo);
    if (odpoved->kod < 200 || odpoved->kod > 299) {
        std::string duvod = data ? hodnota<std::string>(*data, {"chyba"}).value_or("") : "";
        throw ChybaServeru(std::format("server {} vrátil {}{}", adresa_, odpoved->kod,
                                       duvod.empty() ? "" : " (" + duvod + ")"));
    }
    if (!data) throw ChybaServeru(std::format("server {} nevrátil JSON", adresa_));
    return std::move(*data);
}

std::vector<ZaznamServeru> Server::stahniSeznam() {
    json data = pozadavek("GET", "/pisnicky", std::nullopt);
    if (!data.is_array()) throw ChybaServeru(std::format("server {} nevrátil seznam písniček", adresa_));
    std::vector<ZaznamServeru> zaznamy;
    for (const json& polozka : data) {
        if (polozka.is_object()) zaznamy.push_back(polozka.get<ZaznamServeru>());
    }
    return zaznamy;
}

std::vector<ZaznamServeru> Server::stahniSmazane() {
    std::vector<ZaznamServeru> zaznamy;
    json data;
    try {
        data = pozadavek("GET", "/pisnicky/smazane", std::nullopt);
    } catch (const ChybaServeru&) {
        return zaznamy;
    }
    for (const json& polozka : data) {
        if (polozka.is_object()) zaznamy.push_back(polozka.get<ZaznamServeru>());
    }
    return zaznamy;
}

int Server::nahraj(const std::vector<ZaznamServeru>& zaznamy) {
    json telo = zaznamy;
    json data = pozadavek("POST", "/pisnicky", telo.dump(-1, ' ', false, json::error_handler_t::replace));
    return hodnota<int>(data, {"pridano"}).value_or(0);
}

void Server::nastavOdkaz(const std::string& soubor, const std::optional<std::string>& odkaz) {
    json telo = {{"soubor", soubor}, {"odkaz", odkaz ? json(*odkaz) : json(nullptr)}};
    pozadavek("POST", "/pisnicky/odkaz", telo.dump(-1, ' ', false, json::error_handler_t::replace));
}

// ========== preskakovane ==========

// Seznam souboru, ktere se pri tagovani preskoci (preskocit.txt): jeden nazev
// souboru nebo vzor s * a ? na radek, radky zacinajici # se ignoruji.
class SeznamPreskakovanych {
public:
    SeznamPreskakovanych() = default;  // prazdny, nic se nepreskakuje
    static SeznamPreskakovanych nacti(const fs::path& soubor);

    // odpovida jmeno souboru nebo cela cesta nekteremu vzoru?
    bool obsahuje(const fs::path& soubor) const;

    const std::vector<std::string>& polozky() const { return polozky_; }

private:
    std::vector<std::string> polozky_;
    std::vector<std::u32string> vzory_;  // polozky jako Unicode znaky
};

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

// prida polozky na konec seznamu (existujici soubor jen jmenem, vzor jak je)
// a vypise, co pridal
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

// ========== spotify ==========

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

// Nacte skladby z playlistu/alb na Spotify. Skladba, ktera je ve vic
// playlistech, je ve vysledku jednou, na miste prvniho vyskytu.
// Data se ctou z embed stranky (open.spotify.com/embed/<typ>/<id>, blok
// __NEXT_DATA__); kdyz Spotify stranku zmeni, rozbije se to tady.
// Spotify vraci nejvys 100 skladeb na playlist.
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

// ========== youtube ==========

// najde pisnicku na YouTube a stahne ji pres yt-dlp do slozky jako
// "<jmenoSouboru>.mp3", nebo presne pod jmenem soubor (vcetne pripony,
// pisnicky ze serveru); s odkazem (ze serveru) stahne primo ten a nehleda.
// Vrati cestu k souboru, nebo nullopt (duvod vypise).
std::optional<fs::path> stahniMp3(const Pisnicka& p, const fs::path& slozka,
                                  const std::optional<std::string>& soubor = std::nullopt,
                                  const std::optional<std::string>& odkaz = std::nullopt) {
    std::string jmeno = soubor ? bezMp3(*soubor) : jmenoSouboru(p);
    fs::path cil = slozka / (soubor ? *soubor : jmeno + ".mp3");
    fs::path stazeny = slozka / (jmeno + ".mp3");  // yt-dlp dava priponu vzdy malymi

    // % je v sablone nazvu yt-dlp specialni znak, %% je obycejne %
    std::string sablona = nahradVse((slozka / jmeno).string(), "%", "%%") + ".%(ext)s";
    // bez interpreta (rucne pridane pisnicky bez " - ") jen podle nazvu
    std::string hledat = p.interpret.empty() ? p.nazev : p.interpret + " - " + p.nazev;

    VysledekProcesu v = spust("yt-dlp", {
        "--extract-audio",
        "--audio-format", "mp3",
        "--audio-quality", "192K",
        "--no-playlist",
        "--quiet",
        "--no-warnings",
        "-o", sablona,
        "--",
        odkaz ? *odkaz : std::format("ytsearch1:{} audio", hledat),
    });

    if (v.kod != 0) {
        std::string duvod = orizni(v.chyby);
        if (duvod.empty()) duvod = std::format("yt-dlp skončil s kódem {}", v.kod);
        vypis("nepodařilo se stáhnout: {}", duvod);
        return std::nullopt;
    }
    // napr. "Pisnicka.MP3" ze serveru: yt-dlp ulozi "Pisnicka.mp3"
    if (stazeny != cil && jeSoubor(stazeny)) {
        std::error_code chyba;
        fs::rename(stazeny, cil, chyba);
        if (chyba) {
            vypis("nepodařilo se přejmenovat na {}: {}", cil.filename().string(), chyba.message());
            return std::nullopt;
        }
    }
    if (!jeSoubor(cil)) return std::nullopt;
    return cil;
}

// ========== metadata ==========

// Dohledani metadat skladby: hleda se na Deezeru, zalozne na iTunes.
// Kazdy vysledek dostane skore (viz Hledac::shoda) a vezme se
// nejlepsi nad minimalni hranici.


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

namespace {

// ---------- porovnavani nazvu ----------

// mala ASCII pismena a cislice, bez diakritiky, bez "feat. ..." a zavorek s feat/prod
std::string normalizuj(const std::string& text) {
    static const std::regex reZavorkaFeat(R"([\(\[].*?(feat|ft\.|with|prod).*?[\)\]])");
    static const std::regex reFeat(R"(\b(feat|ft)\.? .*)");
    static const std::regex reZnaky("[^a-z0-9 ]+");
    static const std::regex reMezery(R"(\s+)");

    std::string s;
    for (char c : nfkd(text)) {
        if (static_cast<unsigned char>(c) < 0x80) s += c;
    }
    s = maleAscii(s);
    s = nahradVse(std::move(s), "_", " ");
    s = nahradVse(std::move(s), "&", " and ");
    s = std::regex_replace(s, reZavorkaFeat, " ");
    s = std::regex_replace(s, reFeat, " ", std::regex_constants::format_first_only);
    s = std::regex_replace(s, reZnaky, " ");
    s = std::regex_replace(s, reMezery, " ");
    return orizni(s);
}

// pocet shodnych znaku jako v pythonim difflib.SequenceMatcher: najdi
// nejdelsi spolecny usek (pri shode delky ten nejvic vlevo) a totez opakuj
// vlevo a vpravo od nej
size_t pocetShod(std::string_view a, std::string_view b) {
    if (a.empty() || b.empty()) return 0;
    // delka spolecneho useku koncicicho na a[i-1], b[j-1]
    std::vector<size_t> predchozi(b.size() + 1, 0), radek(b.size() + 1, 0);
    size_t delka = 0, ia = 0, ib = 0;
    for (size_t i = 1; i <= a.size(); i++) {
        for (size_t j = 1; j <= b.size(); j++) {
            radek[j] = a[i - 1] == b[j - 1] ? predchozi[j - 1] + 1 : 0;
            if (radek[j] > delka) {
                delka = radek[j];
                ia = i - delka;
                ib = j - delka;
            }
        }
        std::swap(predchozi, radek);
    }
    if (delka == 0) return 0;
    return delka + pocetShod(a.substr(0, ia), b.substr(0, ib))
        + pocetShod(a.substr(ia + delka), b.substr(ib + delka));
}

double podobnost(const std::string& x, const std::string& y) {
    std::string a = normalizuj(x);
    std::string b = normalizuj(y);
    if (a.empty() || b.empty()) return 0;
    if (a == b) return 1;
    double pomer = 2.0 * static_cast<double>(pocetShod(a, b)) / static_cast<double>(a.size() + b.size());
    // jeden obsahuje druhy ("Dancin" vs "Dancin - Krono Remix")
    if (a.find(b) != std::string::npos || b.find(a) != std::string::npos) {
        auto kratsi = static_cast<double>(std::min(a.size(), b.size()));
        auto delsi = static_cast<double>(std::max(a.size(), b.size()));
        pomer = std::max(pomer, 0.85 * kratsi / delsi + 0.15);
    }
    return pomer;
}

// "A feat. B & C" -> {"A", "B", "C"}
std::vector<std::string> rozdelInterprety(const std::string& text) {
    static const std::regex re(R"(\s*(?:,|&|/|\bx\b|\bfeat\.?|\bft\.?|\band\b)\s*)");
    // hleda se v textu s malymi pismeny (ma stejne pozice), casti jsou z puvodniho
    std::string male = maleAscii(text);
    std::vector<std::string> casti;
    size_t zacatek = 0;
    for (auto it = std::sregex_iterator(male.begin(), male.end(), re); it != std::sregex_iterator(); ++it) {
        auto pozice = static_cast<size_t>(it->position(0));
        if (pozice > zacatek) casti.push_back(text.substr(zacatek, pozice - zacatek));
        zacatek = pozice + static_cast<size_t>(it->length(0));
    }
    if (zacatek < text.size()) casti.push_back(text.substr(zacatek));
    return casti;
}

std::vector<std::string> slova(const std::string& text) {
    return rozdel(normalizuj(text), " ");
}

bool obsahuje(const std::vector<std::string>& seznam, std::string_view hodnota) {
    return std::ranges::find(seznam, hodnota) != seznam.end();
}

// "Interpret Nazev" bez zavorek, tak se hleda na Deezeru i iTunes
std::string dotaz(const std::vector<std::string>& interpreti, const std::string& nazev) {
    std::string bezZavorek;
    for (size_t i = 0; i < nazev.size(); i++) {
        if (nazev[i] == '(' || nazev[i] == '[') {
            size_t konec = nazev.find_first_of(")]", i + 1);
            if (konec != std::string::npos) {
                i = konec;
                continue;
            }
        }
        bezZavorek += nazev[i];
    }
    return orizni((interpreti.empty() ? "" : interpreti.front()) + " " + bezZavorek);
}

// Deezer vraci ID jako cislo, do URL ho potrebujeme jako text
std::string idText(const json& j, CestaJson cesta) {
    const json* uzel = najdi(j, cesta);
    if (!uzel) return "";
    if (uzel->is_string()) return uzel->get<std::string>();
    if (uzel->is_number_integer()) return std::to_string(uzel->get<long long>());
    if (uzel->is_number()) return uzel->dump();
    return "";
}

bool jeKompilace(const std::string& album) {
    // hleda se v textu s malymi pismeny (misto priznaku "bez ohledu na velikost")
    static const std::regex re(
        R"(\b(hits|now that|compilation|best of|greatest|top \d+|party|summer \d{4}|workout|playlist|various|mix \d{4}|karaoke|tribute)\b)");
    return std::regex_search(maleAscii(album), re);
}

}  // namespace

// ---------- kandidati ----------

// u Deezeru se detail (album, zanr, ...) dotahuje az pro viteze,
// u iTunes je vsechno uz ve vysledku hledani
struct OdkazDeezer {
    std::string id;
    std::string albumId;
    std::string cover;
};

struct Hledac::Kandidat {
    std::string nazev;
    std::string interpret;
    std::string album;
    std::optional<Sekundy> delka;
    std::variant<OdkazDeezer, Info> detail;

    std::string zdroj() const { return std::holds_alternative<OdkazDeezer>(detail) ? "deezer" : "itunes"; }
};

// 60 % podobnost nazvu + 40 % interpreta, bonusy a srazky za delku,
// kompilaci a nesedici remix/live/...
double Hledac::shoda(const Kandidat& k, const std::vector<std::string>& interpreti, const std::string& nazev,
                     std::optional<Sekundy> delka) {
    double t = podobnost(nazev, k.nazev);

    double a = 0.5;  // interpret neznamy
    if (!interpreti.empty()) {
        std::vector<std::string> jehoInterpreti = rozdelInterprety(k.interpret);
        jehoInterpreti.insert(jehoInterpreti.begin(), k.interpret);
        a = -std::numeric_limits<double>::infinity();
        for (const auto& x : interpreti) {
            for (const auto& y : jehoInterpreti) a = std::max(a, podobnost(x, y));
        }
    }

    double s = 0.6 * t + 0.4 * a;
    if (delka && delka->count() != 0 && k.delka && k.delka->count() != 0) {
        double rozdil = std::fabs((*delka - *k.delka).count());
        if (rozdil <= 3) s += 0.05;
        else if (rozdil > 20) s -= 0.1;
    }
    if (jeKompilace(k.album)) s -= 0.12;

    // remix/live/acoustic musi sedet s hledanym nazvem
    auto mojeSlova = slova(nazev);
    auto jehoSlova = slova(k.nazev);
    for (std::string_view slovo : {"remix", "live", "acoustic", "instrumental", "remaster", "version", "mix"}) {
        if (obsahuje(mojeSlova, slovo) != obsahuje(jehoSlova, slovo)) s -= 0.15;
    }
    return s;
}

std::vector<Hledac::Kandidat> Hledac::hledejDeezer(const std::string& dotaz) {
    std::vector<Kandidat> kandidati;
    auto data = http_.getJson("https://api.deezer.com/search", {{"q", dotaz}, {"limit", "15"}});
    if (!data) return kandidati;
    for (const json& t : pole(*data, {"data"})) {
        Kandidat k{
            .nazev = hodnota<std::string>(t, {"title"}).value_or(""),
            .interpret = hodnota<std::string>(t, {"artist", "name"}).value_or(""),
            .album = hodnota<std::string>(t, {"album", "title"}).value_or(""),
            .delka = std::nullopt,
            .detail = OdkazDeezer{
                .id = idText(t, {"id"}),
                .albumId = idText(t, {"album", "id"}),
                .cover = hodnota<std::string>(t, {"album", "cover_xl"}).value_or(""),
            },
        };
        if (auto sekundy = hodnota<double>(t, {"duration"})) k.delka = Sekundy(*sekundy);
        kandidati.push_back(std::move(k));
    }
    return kandidati;
}

std::vector<Hledac::Kandidat> Hledac::hledejITunes(const std::string& dotaz) {
    // iTunes povoluje zhruba 20 dotazu za minutu
    using namespace std::chrono_literals;
    std::this_thread::sleep_until(posledniITunes_ + 3200ms);
    posledniITunes_ = std::chrono::steady_clock::now();

    std::vector<Kandidat> kandidati;
    auto data = http_.getJson("https://itunes.apple.com/search",
                              {{"term", dotaz}, {"entity", "song"}, {"limit", "15"}});
    if (!data) return kandidati;
    for (const json& t : pole(*data, {"results"})) {
        if (hodnota<std::string>(t, {"kind"}) != "song") continue;

        Info info;
        info.nazev = hodnota<std::string>(t, {"trackName"}).value_or("");
        info.interpret = hodnota<std::string>(t, {"artistName"}).value_or("");
        info.album = hodnota<std::string>(t, {"collectionName"}).value_or("");
        for (std::string_view pripona : {" - EP", " - Single"}) {
            if (info.album.ends_with(pripona)) {
                info.album.resize(info.album.size() - pripona.size());
                break;
            }
        }
        info.interpretAlba = neprazdny(hodnota<std::string>(t, {"collectionArtistName"})).value_or(info.interpret);
        info.rok = hodnota<std::string>(t, {"releaseDate"}).value_or("").substr(0, 4);
        info.zanr = hodnota<std::string>(t, {"primaryGenreName"}).value_or("");
        info.stopa = hodnota<int>(t, {"trackNumber"});
        info.stop = hodnota<int>(t, {"trackCount"});
        info.disk = hodnota<int>(t, {"discNumber"});
        info.cover = hodnota<std::string>(t, {"artworkUrl100"}).value_or("");
        if (size_t i = info.cover.find("100x100bb"); i != std::string::npos) {
            info.cover.replace(i, 9, "1000x1000bb");
        }

        Kandidat k{
            .nazev = info.nazev,
            .interpret = info.interpret,
            .album = hodnota<std::string>(t, {"collectionName"}).value_or(""),
            .delka = std::nullopt,
            .detail = std::move(info),
        };
        if (auto ms = hodnota<double>(t, {"trackTimeMillis"}); ms && *ms != 0) {
            k.delka = std::chrono::duration<double, std::milli>(*ms);
        }
        kandidati.push_back(std::move(k));
    }
    return kandidati;
}

Info Hledac::detail(const Kandidat& k) {
    if (const Info* info = std::get_if<Info>(&k.detail)) return *info;

    const auto& odkaz = std::get<OdkazDeezer>(k.detail);
    json skladba = http_.getJson("https://api.deezer.com/track/" + odkaz.id).value_or(json::object());
    auto [it, nove] = albaDeezer_.try_emplace(odkaz.albumId);
    if (nove) it->second = http_.getJson("https://api.deezer.com/album/" + odkaz.albumId).value_or(json::object());
    const json& album = it->second;

    std::vector<std::string> interpreti;
    for (const json& x : pole(skladba, {"contributors"})) {
        auto jmeno = hodnota<std::string>(x, {"name"});
        if (jmeno && !obsahuje(interpreti, *jmeno)) interpreti.push_back(std::move(*jmeno));
    }
    const json& zanry = pole(album, {"genres", "data"});

    Info info;
    info.nazev = hodnota<std::string>(skladba, {"title"}).value_or(k.nazev);
    info.interpret = interpreti.empty() ? k.interpret : spoj(interpreti, ", ");
    info.album = hodnota<std::string>(album, {"title"}).value_or(k.album);
    info.interpretAlba = hodnota<std::string>(album, {"artist", "name"}).value_or(k.interpret);
    info.rok = neprazdny(hodnota<std::string>(skladba, {"release_date"}))
                   .value_or(neprazdny(hodnota<std::string>(album, {"release_date"})).value_or(""))
                   .substr(0, 4);
    if (!zanry.empty()) info.zanr = hodnota<std::string>(zanry.front(), {"name"}).value_or("");
    info.stopa = hodnota<int>(skladba, {"track_position"});
    info.stop = hodnota<int>(album, {"nb_tracks"});
    info.disk = hodnota<int>(skladba, {"disk_number"});
    info.cover = neprazdny(hodnota<std::string>(album, {"cover_xl"})).value_or(odkaz.cover);
    return info;
}

Nalez Hledac::dohledej(const std::vector<std::string>& interpreti, const std::string& nazev,
                       std::optional<Sekundy> delka) {
    std::string hledanyText = dotaz(interpreti, nazev);
    std::optional<Kandidat> nejlepsi;
    double nejlepsiShoda = 0;

    auto vyhodnot = [&](std::vector<Kandidat> kandidati) {
        for (size_t i = 0; i < kandidati.size(); i++) {
            const Kandidat& k = kandidati[i];
            // pri stejnem skore vyhraje vysledek vys v seznamu
            double s = shoda(k, interpreti, nazev, delka)
                - 0.005 * static_cast<double>(i);
            if (s > nejlepsiShoda) {
                nejlepsi = std::move(kandidati[i]);
                nejlepsiShoda = s;
            }
        }
    };
    auto dostDobry = [&] { return nejlepsi && nejlepsiShoda >= minShoda_; };

    vyhodnot(hledejDeezer(hledanyText));
    // kompilace ("Indie Hits" apod.) zkus jeste vylepsit na iTunes
    if (!dostDobry() || jeKompilace(nejlepsi->album)) vyhodnot(hledejITunes(hledanyText));

    Nalez nalez{.shoda = nejlepsiShoda};
    if (!nejlepsi) return nalez;
    nalez.zdroj = nejlepsi->zdroj();
    nalez.nejblizsi = nejlepsi->interpret + " - " + nejlepsi->nazev;
    if (dostDobry()) nalez.info = detail(*nejlepsi);
    return nalez;
}

// ========== tagy ==========

struct Statistika {
    int stazeno = 0;
    int nalezeno = 0;
    std::vector<std::string> nenalezeno;  // jmena souboru
    int uzOtagovanych = 0;
    int preskoceno = 0;
};

struct NastaveniTagovani {
    double minShoda = 0.75;
    bool zkouska = false;      // -n: jen vypsat, nic nezapsat
    bool ulozitCover = false;  // --save-cover
};

// Dohleda metadata pisnicky a zapise je do mp3 jako ID3v2.3: nazev, interpret,
// interpret alba, album, rok, zanr, cislo stopy/disku a cover.
class Tagovac {
public:
    Tagovac(Http& http, Statistika& statistika, NastaveniTagovani nastaveni);

    // otaguje jeden soubor; chyba se jen vypise, aby nespadl cely beh
    void otaguj(const fs::path& soubor, const Pisnicka& p);

    // otaguje soubory, kterym chybi album nebo cover (s vynutit vsechny);
    // udaje o pisnicce bere z playlistu, jinak z nazvu souboru
    void otagujSoubory(const std::vector<fs::path>& soubory, const std::vector<Pisnicka>& playlist,
                       bool vynutit, const SeznamPreskakovanych& preskakovane);

private:
    void otagujNebohaz(const fs::path& soubor, const Pisnicka& p);

    Http& http_;
    Statistika& statistika_;
    NastaveniTagovani nastaveni_;
    Hledac hledac_;
};

namespace {

// delka mp3 pres ffprobe (kvuli porovnani s nalezenou skladbou)
std::optional<Sekundy> delkaMp3(const fs::path& soubor) {
    VysledekProcesu v = spust("ffprobe", {"-v", "error", "-show_entries", "format=duration",
                                          "-of", "csv=p=0", soubor.string()});
    if (v.kod != 0) return std::nullopt;
    std::string text = orizni(v.vystup);
    double delka = 0;
    auto [konec, chyba] = std::from_chars(text.data(), text.data() + text.size(), delka);
    if (chyba != std::errc() || !std::isfinite(delka)) return std::nullopt;
    return Sekundy(delka);
}

bool maDobreTagy(const fs::path& soubor) {
    TagLib::MPEG::File f(soubor.c_str(), false);
    if (!f.isValid() || !f.hasID3v2Tag()) return false;
    const TagLib::ID3v2::Tag* tag = f.ID3v2Tag();
    return !tag->album().isEmpty() && !tag->frameList("APIC").isEmpty();
}

// prazdna hodnota = ramec nechat, jak je
void nastavText(TagLib::ID3v2::Tag& tag, const char* ramec, const std::string& hodnota) {
    if (hodnota.empty()) return;
    tag.removeFrames(ramec);
    // addFrame prebira vlastnictvi ramce
    auto* f = new TagLib::ID3v2::TextIdentificationFrame(ramec, TagLib::String::UTF8);
    f->setText(TagLib::String(hodnota, TagLib::String::UTF8));
    tag.addFrame(f);
}

std::string cislo(std::optional<int> x) {
    return x && *x != 0 ? std::to_string(*x) : "";
}

// vrati popis chyby, nebo prazdny text, kdyz se zapis povedl
std::string zapisTagy(const fs::path& soubor, const Info& info, const std::optional<Obrazek>& cover) {
    TagLib::MPEG::File f(soubor.c_str(), false);
    if (!f.isValid()) return "soubor nejde otevřít jako mp3";
    TagLib::ID3v2::Tag& tag = *f.ID3v2Tag(true);

    std::string stopa = cislo(info.stopa);
    std::string stop = cislo(info.stop);

    nastavText(tag, "TIT2", info.nazev);
    nastavText(tag, "TPE1", info.interpret);
    nastavText(tag, "TPE2", info.interpretAlba);
    nastavText(tag, "TALB", info.album);
    // pri ulozeni jako ID3v2.3 z TDRC udela TagLib TYER
    nastavText(tag, "TDRC", info.rok);
    nastavText(tag, "TCON", info.zanr);
    nastavText(tag, "TRCK", stopa.empty() || stop.empty() ? stopa : stopa + "/" + stop);
    nastavText(tag, "TPOS", cislo(info.disk));

    if (cover) {
        tag.removeFrames("APIC");
        auto* obrazek = new TagLib::ID3v2::AttachedPictureFrame;
        obrazek->setMimeType(TagLib::String(cover->mime, TagLib::String::UTF8));
        obrazek->setType(TagLib::ID3v2::AttachedPictureFrame::FrontCover);
        obrazek->setDescription("Cover");
        obrazek->setPicture(TagLib::ByteVector(cover->data.data(), static_cast<unsigned int>(cover->data.size())));
        tag.addFrame(obrazek);
    }

    if (!f.save(TagLib::MPEG::File::ID3v2, TagLib::File::StripNone, TagLib::ID3v2::v3,
                TagLib::File::DoNotDuplicate)) {
        return "TagLib soubor neuložil";
    }
    return "";
}

// "A, B & C" -> {"A", "B", "C"}
std::vector<std::string> interpretiPisnicky(std::string_view interpret) {
    std::vector<std::string> interpreti;
    size_t zacatek = 0;
    auto pridej = [&](size_t konec) {
        std::string jmeno = orizni(interpret.substr(zacatek, konec - zacatek));
        if (!jmeno.empty()) interpreti.push_back(std::move(jmeno));
    };
    for (size_t i = 0; i < interpret.size();) {
        std::string_view zbytek = interpret.substr(i);
        size_t oddelovac = zbytek.starts_with(", ") ? 2 : zbytek.starts_with(" & ") ? 3 : 0;
        if (oddelovac == 0) {
            i++;
            continue;
        }
        pridej(i);
        i += oddelovac;
        zacatek = i;
    }
    pridej(interpret.size());
    return interpreti;
}

}  // namespace

Tagovac::Tagovac(Http& http, Statistika& statistika, NastaveniTagovani nastaveni)
    : http_(http), statistika_(statistika), nastaveni_(nastaveni), hledac_(http, nastaveni.minShoda) {}

void Tagovac::otaguj(const fs::path& soubor, const Pisnicka& p) {
    try {
        otagujNebohaz(soubor, p);
    } catch (const std::exception& e) {
        vypis("    ! chyba: {}", e.what());
    }
}

void Tagovac::otagujNebohaz(const fs::path& soubor, const Pisnicka& p) {
    std::vector<std::string> interpreti = interpretiPisnicky(p.interpret);
    std::optional<Sekundy> delka = p.delka ? std::optional<Sekundy>(*p.delka) : delkaMp3(soubor);
    Nalez nalez = hledac_.dohledej(interpreti, p.nazev, delka);

    Info info;
    if (nalez.info) {
        info = std::move(*nalez.info);
        vypis("    ✓ {} - {} | {} ({}) [{}, {:.2f}]", info.interpret, info.nazev, info.album, info.rok,
              nalez.zdroj, nalez.shoda);
        statistika_.nalezeno++;
        // u vice interpretu je seznam ze Spotify / nazvu souboru casto uplnejsi
        if (interpreti.size() > rozdel(info.interpret, ", ").size()) info.interpret = spoj(interpreti, ", ");
    } else {
        std::string tip = nalez.nejblizsi.empty()
            ? ""
            : std::format(" (nejbližší: {}, {:.2f})", nalez.nejblizsi, nalez.shoda);
        vypis("    ✗ tagy nenalezeny{}", tip);
        statistika_.nenalezeno.push_back(soubor.filename().string());
        info.nazev = p.nazev;
        info.interpret = spoj(interpreti, ", ");
    }

    if (nastaveni_.zkouska) return;

    std::optional<Obrazek> cover;
    if (!info.cover.empty()) {
        cover = http_.getObrazek(info.cover);
        if (!cover) vypis("    ! cover se nepodařilo stáhnout");
    }
    if (std::string chyba = zapisTagy(soubor, info, cover); !chyba.empty()) {
        vypis("    ! zápis tagů selhal: {}", chyba);
        return;
    }
    if (cover && nastaveni_.ulozitCover) {
        zapisSoubor(fs::path(soubor).replace_extension(".jpg"), cover->data);
    }
}

void Tagovac::otagujSoubory(const std::vector<fs::path>& soubory, const std::vector<Pisnicka>& playlist,
                            bool vynutit, const SeznamPreskakovanych& preskakovane) {
    std::unordered_map<std::string, const Pisnicka*> zPlaylistu;
    for (const auto& p : playlist) zPlaylistu.insert_or_assign(jmenoSouboru(p) + ".mp3", &p);

    std::vector<fs::path> kOtagovani;
    for (const auto& soubor : soubory) {
        if (preskakovane.obsahuje(soubor)) {
            statistika_.preskoceno++;
        } else if (!vynutit && maDobreTagy(soubor)) {
            statistika_.uzOtagovanych++;
        } else {
            kOtagovani.push_back(soubor);
        }
    }

    vypis("Písniček k otagování: {}", kOtagovani.size());
    for (size_t i = 0; i < kOtagovani.size(); i++) {
        std::string jmeno = kOtagovani[i].filename().string();
        vypis("[{}/{}] Taguji: {}", i + 1, kOtagovani.size(), jmeno);
        auto it = zPlaylistu.find(jmeno);
        otaguj(kOtagovani[i], it != zPlaylistu.end() ? *it->second : pisnickaZNazvu(jmeno));
    }
}

// ========== prepinace ==========

struct Volby {
    bool napoveda = false;     // -h, --help
    bool otagovat = false;     // --otagovat
    bool zkouska = false;      // -n, --dry-run
    bool vynutit = false;      // -f, --force
    bool ulozitCover = false;  // --save-cover
    double minShoda = 0.75;    // --min-score
    bool server = false;       // --server
    std::optional<std::string> serverUrl;  // --server-url
    std::optional<std::string> token;      // --token
    std::optional<std::string> odkaz;      // --odkaz SOUBOR (URL je volny argument)
    std::vector<std::string> slozky;     // -d, --dir
    std::vector<std::string> pisnicky;   // -s, --pisnicka
    std::vector<std::string> preskocit;  // -x, --preskocit
    std::vector<std::string> volneArgumenty;
};

class ChybaPrepinacu : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

namespace {

// hodnoty pro dlouhe prepinace bez kratke varianty
enum : int { OTAGOVAT = 1000, SAVE_COVER, MIN_SCORE, SERVER, SERVER_URL, TOKEN, ODKAZ };

constexpr option DLOUHE[] = {
    {"help", no_argument, nullptr, 'h'},
    {"otagovat", no_argument, nullptr, OTAGOVAT},
    {"dir", required_argument, nullptr, 'd'},
    {"pisnicka", required_argument, nullptr, 's'},
    {"preskocit", required_argument, nullptr, 'x'},
    {"dry-run", no_argument, nullptr, 'n'},
    {"force", no_argument, nullptr, 'f'},
    {"save-cover", no_argument, nullptr, SAVE_COVER},
    {"min-score", required_argument, nullptr, MIN_SCORE},
    {"server", no_argument, nullptr, SERVER},
    {"server-url", required_argument, nullptr, SERVER_URL},
    {"token", required_argument, nullptr, TOKEN},
    {"odkaz", required_argument, nullptr, ODKAZ},
    {nullptr, 0, nullptr, 0},
};

// ":" na zacatku = chybejici hodnota vrati ':' misto '?'
constexpr const char* KRATKE = ":hd:s:x:nf";

double nactiMinShodu(const std::string& text) {
    double x = 0;
    auto [konec, chyba] = std::from_chars(text.data(), text.data() + text.size(), x);
    if (chyba != std::errc() || konec != text.data() + text.size() || !(x >= 0 && x <= 1)) {
        throw ChybaPrepinacu(std::format("--min-score musí být číslo od 0 do 1, ne \"{}\"", text));
    }
    return x;
}

}  // namespace

// precte prepinace (getopt_long: skupiny -nf, -dSLOZKA, --dir=X, --dir X, --);
// hodnota v dalsim argumentu nesmi zacinat pomlckou, to je skoro jiste
// zapomenuta hodnota. Pri chybe hodi ChybaPrepinacu.
Volby nactiPrepinace(int argc, char** argv) {
    Volby v;
    opterr = 0;  // chyby vypisujeme sami, cesky
    int index = 0;
    for (int c; (c = getopt_long(argc, argv, KRATKE, DLOUHE, &index)) != -1;) {
        // dlouhy prepinac je vzdy cely v jednom argumentu, takze po nem
        // argv[optind - 1] zacina "--"
        auto jeDlouhy = [&](int posun) { return std::string_view(argv[optind - posun]).starts_with("--"); };
        auto jmeno = [&](int posun) {
            return jeDlouhy(posun) ? std::format("--{}", DLOUHE[index].name) : std::format("-{}", static_cast<char>(c));
        };

        if (c == '?') {
            if (optopt == 0) throw ChybaPrepinacu(std::format("neznámý přepínač '{}'", argv[optind - 1]));
            // '?' se znamym prepinacem = dlouhy prepinac bez hodnoty dostal "=hodnota"
            bool znamy = optopt >= OTAGOVAT || std::string_view("hdsxnf").find(static_cast<char>(optopt)) != std::string_view::npos;
            if (znamy) {
                std::string_view prepinac = argv[optind - 1];
                throw ChybaPrepinacu(std::format("přepínač '{}' nebere hodnotu", prepinac.substr(0, prepinac.find('='))));
            }
            throw ChybaPrepinacu(std::format("neznámý přepínač '-{}'", static_cast<char>(optopt)));
        }
        if (c == ':') {
            // pri chybe getopt_long nevyplni index, dlouhy prepinac je ale cely v argv
            std::string prepinac = jeDlouhy(1) ? argv[optind - 1] : std::format("-{}", static_cast<char>(optopt));
            throw ChybaPrepinacu(std::format("u přepínače '{}' chybí hodnota", prepinac));
        }

        // hodnota z dalsiho argumentu (ne -dX ani --dir=X), ktera vypada jako prepinac
        if (optarg && optarg == argv[optind - 1] && optarg[0] == '-' && optarg[1] != '\0') {
            throw ChybaPrepinacu(std::format("u přepínače '{}' chybí hodnota ('{}' vypadá jako další přepínač)",
                                             jmeno(2), optarg));
        }

        switch (c) {
            case 'h': v.napoveda = true; break;
            case OTAGOVAT: v.otagovat = true; break;
            case 'd': v.slozky.emplace_back(optarg); break;
            case 's': v.pisnicky.emplace_back(optarg); break;
            case 'x': v.preskocit.emplace_back(optarg); break;
            case 'n': v.zkouska = true; break;
            case 'f': v.vynutit = true; break;
            case SAVE_COVER: v.ulozitCover = true; break;
            case MIN_SCORE: v.minShoda = nactiMinShodu(optarg); break;
            case SERVER: v.server = true; break;
            case SERVER_URL: v.serverUrl = optarg; break;
            case TOKEN: v.token = optarg; break;
            case ODKAZ: v.odkaz = optarg; break;
        }
    }
    v.volneArgumenty.assign(argv + optind, argv + argc);
    return v;
}

std::string napoveda() {
    return std::format(R"(Použití: ./playlist-sync [přepínače]

Stáhne nové písničky ze Spotify playlistů jako mp3 (přes yt-dlp z YouTube)
a otaguje je: název, interpret, album, rok, žánr, číslo stopy/disku a cover
alba. Metadata dohledává na Deezeru, záložně na iTunes.

Přepínače:
  -h, --help               vypíše tuto nápovědu a skončí
  --otagovat               po stažení projde všechna mp3 ve slozka_mp3
                           (i podsložky) a otaguje ty, kterým chybí album
                           nebo cover, třeba ručně stažené písničky
  -d, --dir SLOŽKA         nic nestahuj, jen otaguj mp3 v téhle složce
                           (i podsložky); lze zadat víckrát
  -s, --pisnicka NÁZEV     nic nestahuj, jen otaguj tuhle písničku: cesta
                           k souboru nebo část názvu (diakritika a velikost
                           písmen nevadí). Vždy znovu, seznam přeskakovaných
                           neplatí. Lze zadat víckrát. Hledá v -d, jinak
                           ve slozka_mp3.
  -x, --preskocit SOUBOR…  přidej soubory nebo vzory (*, ?) do seznamu
                           přeskakovaných a skonči
  -n, --dry-run            jen vypiš, co by se stalo (i co by se nahrálo
                           na server a stáhlo z něj), nic nestahuj
                           ani nezapisuj
  -f, --force              přetaguj i soubory, které už mají album i cover
  --save-cover             ulož cover i jako "Soubor.jpg" vedle mp3
  --min-score ČÍSLO        minimální shoda pro přijetí výsledku hledání
                           (0-1, výchozí 0.75)

Sdílený seznam na serveru:
  --server                 navíc stáhni písničky, které jsou na serveru
                           a ve slozka_mp3 chybí
  --server-url URL         ulož adresu serveru do config.json a skonči
                           (např. http://100.64.0.1:3456, "" = vypnout)
  --token TOKEN            ulož svůj token do config.json a skonči
  --odkaz SOUBOR URL       nastav na serveru odkaz, odkud se písnička stahuje
                           (YouTube apod.), a skonči. Ostatní zařízení ji
                           pak s --server stáhnou z odkazu místo hledání.
                           SOUBOR = název nebo jeho část (jako u -s),
                           URL "" = odkaz smazat. Hodí se pro ručně
                           přidané písničky, které nejsou na Spotify.

Bez -d a -s:
  - načte playlisty a uloží jejich obsah do playlist.json
  - projde složku slozka_mp3 a stáhne písničky, jejichž soubor
    "Interpret - Název.mp3" tam ještě není (složku tak můžeš sdílet
    mezi víc zařízeními, každé dotáhne jen to, co chybí)
  - každou nově staženou písničku hned otaguje
  - je-li nastavený server: s --server stáhne a otaguje písničky ze
    serveru, které ve složce chybí, a nakonec nahraje na server všechny
    mp3 ze složky (jen kořen, ne podsložky), které tam ještě nejsou
    (nedostupný server = jen varování)

-d a -s se serveru nedotýkají.

Tagování:
  Interpret a název se berou ze Spotify, když je písnička v playlistu (u -d
  a -s z posledního playlist.json), jinak z názvu souboru
  "Interpret1, Interpret2 - Název.mp3". Délku skladby zjistí ffprobe.
  Soubory, které už mají album i cover, se přeskočí (pokud není --force),
  stejně jako soubory ze seznamu přeskakovaných. Nenalezené písničky
  dostanou aspoň interpreta a název a vypíšou se na konci.

Jak se hledá správná skladba:
  Hledá se na Deezeru, když nic dost dobrého nenajde (nebo najde jen
  kompilaci typu "Indie Hits"), zkusí ještě iTunes. Každý výsledek dostane
  skóre: 60 % podobnost názvu + 40 % podobnost interpreta, +0.05 když sedí
  délka (±3 s), -0.1 když se liší o víc než 20 s, -0.12 za kompilaci a
  -0.15 když nesedí remix/live/acoustic/... Výsledek pod --min-score se
  nepoužije. Skóre je vidět ve výpisu, např. [deezer, 0.95].

Co se zapíše do mp3 (ID3v2.3):
  název, interpret, interpret alba, album, rok, žánr, číslo stopy/počet
  stop, číslo disku a cover 1000x1000. Po otagování v Clementine:
  Nástroje → Prohledat celou sbírku znovu.

Příklady:
  ./playlist-sync                   stáhni nové písničky a otaguj je
  ./playlist-sync --otagovat        navíc otaguj i ručně přidané
  ./playlist-sync -n                jen ukaž, co by se stáhlo a nahrálo
  ./playlist-sync --server          stáhni i to, co přidali ostatní
  ./playlist-sync --odkaz speedy https://youtu.be/...
                                    ostatní stáhnou přesně tohle video
  ./playlist-sync -d ~/Hudba        otaguj jinou složku, nic nestahuj
  ./playlist-sync -s faded          přetaguj jednu písničku
  ./playlist-sync -x "Alex G - *"   tyhle soubory příště přeskoč

Konfigurace ({}):
  playlist_url   URL playlistu/alba na Spotify, nebo pole URL. Spotify vrací
                 nejvýš 100 skladeb na playlist, větší je potřeba rozdělit.
                 Prázdné = Spotify přeskočit, jen synchronizace se serverem.
  slozka_mp3     kam ukládat mp3, ~ = domovská složka
  server         adresa serveru se sdíleným seznamem (nastav --server-url)
  token          tvůj token pro server (nastav --token)

Soubory vedle programu:
  playlist.json  poslední načtený obsah playlistů
  preskocit.txt  seznam přeskakovaných souborů, jeden název nebo vzor
                 na řádek (řádky začínající # se ignorují)

Písnička se pozná podle názvu souboru. Když soubor přejmenuješ nebo smažeš,
stáhne se znovu.

Vyžaduje: yt-dlp a ffmpeg (s ffprobe) v PATH.
Sestavení a podrobný popis: README.md vedle programu.)",
                       cesty::config().string());
}

// ========== main ==========


namespace {

struct Konfigurace {
    std::vector<std::string> playlisty;  // playlist_url: jedna URL nebo pole
    fs::path slozkaMp3;                  // slozka_mp3
    std::optional<std::string> server;   // server: adresa sdileneho seznamu
    std::optional<std::string> token;    // token: prihlaseni k serveru
};

// "100.64.0.1:3456/" -> "http://100.64.0.1:3456"; prazdna zustane prazdna
std::string upravAdresuServeru(std::string_view adresa) {
    std::string vysledek = orizni(adresa);
    while (vysledek.ends_with('/')) vysledek.pop_back();
    if (!vysledek.empty() && vysledek.find("://") == std::string::npos) vysledek = "http://" + vysledek;
    return vysledek;
}

Konfigurace nactiKonfiguraci(const fs::path& soubor) {
    auto text = prectiSoubor(soubor);
    if (!text) {
        throw ChybaUzivatele(std::format("Chybí {}. Popis konfigurace: {} --help", soubor.string(), PROGRAM));
    }
    auto data = parsujJson(*text);
    if (!data || !data->is_object()) {
        throw ChybaUzivatele(std::format("{} není platný JSON objekt.", soubor.string()));
    }

    Konfigurace konfigurace;
    auto slozka = hodnota<std::string>(*data, {"slozka_mp3"});
    if (!slozka) throw ChybaUzivatele(std::format("V {} chybí slozka_mp3.", soubor.string()));
    konfigurace.slozkaMp3 = rozbalCestu(*slozka);

    // prazdna URL (nebo zadna) = jen synchronizace se serverem
    if (auto url = hodnota<std::string>(*data, {"playlist_url"})) {
        if (auto u = neprazdny(orizni(*url))) konfigurace.playlisty.push_back(std::move(*u));
    }
    for (const json& url : pole(*data, {"playlist_url"})) {
        if (!url.is_string()) continue;
        if (auto u = neprazdny(orizni(url.get<std::string>()))) konfigurace.playlisty.push_back(std::move(*u));
    }

    if (auto server = hodnota<std::string>(*data, {"server"})) {
        konfigurace.server = neprazdny(upravAdresuServeru(*server));
    }
    if (auto token = hodnota<std::string>(*data, {"token"})) {
        konfigurace.token = neprazdny(orizni(*token));
    }
    return konfigurace;
}

// --server-url / --token: zapise server / token do config.json (ostatni klice
// i jejich poradi zustanou); prazdna hodnota klic smaze
void ulozNastaveniServeru(const fs::path& soubor, const Volby& volby) {
    json data = json::object();
    if (auto text = prectiSoubor(soubor)) {
        auto nactena = parsujJson(*text);
        if (!nactena || !nactena->is_object()) {
            throw ChybaUzivatele(std::format("{} není platný JSON objekt.", soubor.string()));
        }
        data = std::move(*nactena);
    }

    std::string zkouska = volby.zkouska ? " (jen zkouška, nic se nezapsalo)" : "";
    if (volby.serverUrl) {
        std::string adresa = upravAdresuServeru(*volby.serverUrl);
        if (adresa.empty()) {
            data.erase("server");
            vypis("Server odebrán z {}{}", soubor.string(), zkouska);
        } else {
            data["server"] = adresa;
            vypis("Server {} uložen do {}{}", adresa, soubor.string(), zkouska);
        }
    }
    if (volby.token) {
        std::string token = orizni(*volby.token);
        if (token.empty()) {
            data.erase("token");
            vypis("Token odebrán z {}{}", soubor.string(), zkouska);
        } else {
            data["token"] = token;
            vypis("Token uložen do {}{}", soubor.string(), zkouska);
        }
    }
    if (volby.zkouska) return;

    zapisSoubor(soubor, data.dump(4, ' ', false, json::error_handler_t::replace) + "\n");
    // v configu je token, cist ho smi jen vlastnik
    std::error_code chyba;
    fs::permissions(soubor, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, chyba);
}

// -s: cesta k souboru nebo cast nazvu (bez diakritiky a velikosti pismen)
std::vector<fs::path> vyberPisnicky(const std::vector<std::string>& dotazy, const std::vector<fs::path>& vsechny) {
    std::vector<fs::path> vybrane;
    for (const auto& dotaz : dotazy) {
        if (fs::path cesta = rozbalCestu(dotaz); jeSoubor(cesta)) {
            vybrane.push_back(std::move(cesta));
            continue;
        }
        std::string hledany = bezDiakritiky(dotaz);
        size_t predtim = vybrane.size();
        std::ranges::copy_if(vsechny, std::back_inserter(vybrane), [&](const fs::path& soubor) {
            return bezDiakritiky(bezMp3(soubor.filename().string())).find(hledany) != std::string::npos;
        });
        if (vybrane.size() == predtim) throw ChybaUzivatele(std::format("Žádná písnička neodpovídá: {}", dotaz));
    }

    // bez duplicit, poradi zustane
    std::set<fs::path> videne;
    std::erase_if(vybrane, [&](const fs::path& p) { return !videne.insert(p).second; });
    return vybrane;
}

// -d / -s: jen tagovani, nic se nestahuje
void jenTaguj(const Volby& volby, const std::vector<fs::path>& slozky, Tagovac& tagovac) {
    for (const auto& slozka : slozky) {
        if (!jeSlozka(slozka)) throw ChybaUzivatele(std::format("Složka neexistuje: {}", slozka.string()));
    }
    std::vector<fs::path> vsechny;
    for (const auto& slozka : slozky) std::ranges::move(mp3VeSlozce(slozka), std::back_inserter(vsechny));
    std::ranges::sort(vsechny);

    // udaje ze Spotify z posledniho behu, pokud jsou
    std::vector<Pisnicka> playlist = nactiPlaylist(cesty::playlist());

    if (!volby.pisnicky.empty()) {
        // vybrane pisnicky vzdy znovu, seznam preskakovanych neplati
        tagovac.otagujSoubory(vyberPisnicky(volby.pisnicky, vsechny), playlist, true, SeznamPreskakovanych{});
    } else {
        if (vsechny.empty()) throw ChybaUzivatele("Žádné mp3 soubory.");
        tagovac.otagujSoubory(vsechny, playlist, volby.vynutit, SeznamPreskakovanych::nacti(cesty::preskocit()));
    }
}

// bezny beh: nacist playlisty a stahnout pisnicky, ktere ve slozce chybi;
// vrati nacteny playlist. Bez playlist_url a se serverem se Spotify preskoci
// a vrati se playlist.json z posledniho behu (kvuli Spotify ID pri nahravani).
std::vector<Pisnicka> stahujZPlaylistu(const Volby& volby, const Konfigurace& konfigurace, Http& http,
                                       Tagovac& tagovac, Statistika& statistika) {
    const fs::path& slozka = konfigurace.slozkaMp3;
    if (konfigurace.playlisty.empty()) {
        if (!konfigurace.server) {
            throw ChybaUzivatele(std::format("V {} chybí playlist_url a není nastavený ani server, není co dělat.",
                                             cesty::config().string()));
        }
        vypis("playlist_url není nastavené, Spotify přeskakuji.");
        fs::create_directories(slozka);
        std::vector<Pisnicka> playlist = nactiPlaylist(cesty::playlist());
        if (volby.otagovat) {
            std::vector<fs::path> soubory = mp3VeSlozce(slozka);
            std::ranges::sort(soubory);
            tagovac.otagujSoubory(soubory, playlist, volby.vynutit, SeznamPreskakovanych::nacti(cesty::preskocit()));
        }
        return playlist;
    }
    fs::create_directories(slozka);

    std::vector<Pisnicka> playlist = nactiZeSpotify(http, konfigurace.playlisty);
    if (!volby.zkouska) ulozPlaylist(cesty::playlist(), playlist);

    std::set<std::string> soubory = jmenaVeSlozce(slozka);
    // pro --otagovat: seznam pred stahovanim, prave stazene se otaguji hned
    std::vector<fs::path> predStazenim;
    if (volby.otagovat) {
        predStazenim = mp3VeSlozce(slozka);
        std::ranges::sort(predStazenim);
    }
    vypis("Playlist má {} písniček, ve složce je {} souborů", playlist.size(), soubory.size());

    std::vector<Pisnicka> nove;
    std::ranges::copy_if(playlist, std::back_inserter(nove),
                         [&](const Pisnicka& p) { return !soubory.contains(jmenoSouboru(p) + ".mp3"); });
    vypis("Nových písniček: {}", nove.size());

    for (size_t i = 0; i < nove.size(); i++) {
        const Pisnicka& p = nove[i];
        std::string poradi = std::format("[{}/{}]", i + 1, nove.size());
        if (volby.zkouska) {
            vypis("{} Stáhl bych: {} - {}", poradi, p.interpret, p.nazev);
            continue;
        }
        vypis("{} Stahuji: {} - {}", poradi, p.interpret, p.nazev);
        if (auto soubor = stahniMp3(p, slozka)) {
            statistika.stazeno++;
            tagovac.otaguj(*soubor, p);
        }
    }

    if (volby.otagovat) {
        tagovac.otagujSoubory(predStazenim, playlist, volby.vynutit, SeznamPreskakovanych::nacti(cesty::preskocit()));
    }
    return playlist;
}

// --server: stahne a otaguje pisnicky ze serveru, ktere ve slozce chybi,
// presne pod jejich nazvem souboru; chyba jedne pisnicky = vypsat a pokracovat
void stahniZeServeru(const Volby& volby, const fs::path& slozka, const std::vector<ZaznamServeru>& naServeru,
                     Tagovac& tagovac, Statistika& statistika) {
    std::set<std::string> veSlozce;
    for (const auto& jmeno : jmenaVeSlozce(slozka)) veSlozce.insert(klicSouboru(jmeno));

    std::vector<const ZaznamServeru*> chybi;
    for (const auto& z : naServeru) {
        if (!platnyNazevSouboru(z.soubor)) {
            vypis("Přeskakuji záznam ze serveru se špatným názvem souboru: \"{}\"", z.soubor);
            continue;
        }
        // insert = i dva zaznamy lisici se jen velikosti pismen stahnout jednou
        if (veSlozce.insert(klicSouboru(z.soubor)).second) chybi.push_back(&z);
    }
    vypis("Ze serveru chybí ve složce: {}", chybi.size());

    for (size_t i = 0; i < chybi.size(); i++) {
        const ZaznamServeru& z = *chybi[i];
        std::string poradi = std::format("[{}/{}]", i + 1, chybi.size());
        std::string kdo = z.pridal.empty() ? "" : std::format(" (přidal {})", z.pridal);
        if (volby.zkouska) {
            vypis("{} Stáhl bych ze serveru: {}{}{}", poradi, z.soubor, kdo, z.odkaz ? " z odkazu " + *z.odkaz : "");
            continue;
        }
        vypis("{} Stahuji ze serveru: {}{}", poradi, z.soubor, kdo);

        // na YouTube se hleda podle interpreta a nazvu, kdyz chybi, tak z nazvu souboru
        Pisnicka p = z.pisnicka;
        if (p.nazev.empty()) {
            Pisnicka zNazvu = pisnickaZNazvu(z.soubor);
            p.nazev = std::move(zNazvu.nazev);
            p.interpret = std::move(zNazvu.interpret);
        }
        try {
            if (z.odkaz) vypis("    z odkazu {}", *z.odkaz);
            if (auto soubor = stahniMp3(p, slozka, z.soubor, z.odkaz)) {
                statistika.stazeno++;
                tagovac.otaguj(*soubor, p);
            }
        } catch (const std::exception& e) {
            vypis("    ! chyba: {}", e.what());
        }
    }
}

// posle na server jednim POSTem vsechna mp3 z korene slozky, ktera tam jeste
// nejsou a nebyla na webu smazana; pisnicka z playlistu jde s id a odkud
// "spotify", ostatni jako "local"
void nahrajNaServer(const Volby& volby, const fs::path& slozka, Server& server,
                    const std::vector<ZaznamServeru>& naServeru, const std::vector<Pisnicka>& playlist) {
    std::set<std::string> soubory, ids;
    const std::vector<ZaznamServeru> smazane = server.stahniSmazane();
    for (const auto* seznam : {&naServeru, &smazane}) {
        for (const auto& z : *seznam) {
            soubory.insert(klicSouboru(z.soubor));
            if (z.pisnicka.spotifyId) ids.insert(*z.pisnicka.spotifyId);
        }
    }
    std::unordered_map<std::string, const Pisnicka*> zPlaylistu;
    for (const auto& p : playlist) zPlaylistu.insert_or_assign(jmenoSouboru(p) + ".mp3", &p);

    std::vector<ZaznamServeru> nove;
    for (const auto& jmeno : mp3VKoreni(slozka)) {
        // soubor, ktery by ostatni zarizeni stejne neulozila (".skryty.mp3")
        if (!platnyNazevSouboru(jmeno)) continue;
        ZaznamServeru z{.soubor = jmeno};
        if (auto it = zPlaylistu.find(jmeno); it != zPlaylistu.end()) {
            z.pisnicka = *it->second;
            z.odkud = "spotify";
        } else {
            z.pisnicka = pisnickaZNazvu(jmeno);
            z.odkud = "local";
        }
        // server pozna duplicitu podle souboru i podle id, tak tady taky
        const auto& id = z.pisnicka.spotifyId;
        if (!soubory.insert(klicSouboru(jmeno)).second || (id && !ids.insert(*id).second)) continue;
        nove.push_back(std::move(z));
    }

    vypis("Na serveru chybí lokálních písniček: {}", nove.size());
    for (const auto& z : nove) {
        vypis("  {} {} ({})", volby.zkouska ? "Nahrál bych:" : "Nahrávám:", z.soubor, z.odkud);
    }
    if (volby.zkouska || nove.empty()) return;
    int pridano = server.nahraj(nove);
    vypis("Nahráno na server: {}", pridano);
}

// sdileny seznam: nacist ho ze serveru, s --server stahnout chybejici
// a nakonec nahrat lokalni; nedostupny server = jen varovani
void synchronizujSeServerem(const Volby& volby, const Konfigurace& konfigurace, Server& server,
                            const std::vector<Pisnicka>& playlist, Tagovac& tagovac, Statistika& statistika) {
    vypis("\nSdílený seznam na {}", server.adresa());
    try {
        std::vector<ZaznamServeru> naServeru = server.stahniSeznam();
        vypis("Písniček na serveru: {}", naServeru.size());
        if (volby.server) stahniZeServeru(volby, konfigurace.slozkaMp3, naServeru, tagovac, statistika);
        nahrajNaServer(volby, konfigurace.slozkaMp3, server, naServeru, playlist);
    } catch (const ChybaServeru& e) {
        vypis("Varování: {}. Se serverem se tentokrát nic nesynchronizovalo.", e.what());
    }
}

// server z config.json; bez serveru nullopt, server bez tokenu = chyba
std::optional<Server> serverZKonfigurace(Http& http, const Konfigurace& konfigurace) {
    if (!konfigurace.server) return std::nullopt;
    if (!konfigurace.token) {
        throw ChybaUzivatele(std::format("V {} je nastavený server, ale chybí token. Nastav ho: {} --token TOKEN",
                                         cesty::config().string(), PROGRAM));
    }
    return std::make_optional<Server>(http, *konfigurace.server, *konfigurace.token);
}

std::string chybiServer(std::string_view prepinac) {
    return std::format(
        "{0} potřebuje nastavený server. Nastav ho:\n"
        "  {1} --server-url http://ADRESA:3456\n"
        "  {1} --token TOKEN",
        prepinac, PROGRAM);
}

// --odkaz SOUBOR URL: najde pisnicku v seznamu na serveru (presny nazev
// souboru, s .mp3 i bez, nebo jedina, jejiz nazev dotaz obsahuje)
// a nastavi ji odkaz; prazdna URL odkaz smaze
void nastavOdkaz(const Volby& volby, Server& server) {
    if (volby.volneArgumenty.size() != 1) {
        throw ChybaUzivatele(std::format("--odkaz chce název souboru a jednu URL: {} --odkaz \"Soubor.mp3\" URL",
                                         PROGRAM));
    }
    std::string url = orizni(volby.volneArgumenty[0]);
    if (!url.empty() && !url.starts_with("https://") && !url.starts_with("http://")) {
        throw ChybaUzivatele(std::format("Odkaz musí začínat http:// nebo https://, ne \"{}\".", url));
    }

    std::vector<ZaznamServeru> seznam;
    try {
        seznam = server.stahniSeznam();
    } catch (const ChybaServeru& e) {
        throw ChybaUzivatele(std::format("{}.", e.what()));
    }

    // cesta k souboru -> jen jmeno
    std::string dotaz = fs::path(*volby.odkaz).filename().string();
    std::string klic = klicSouboru(konciNaMp3(dotaz) ? dotaz : dotaz + ".mp3");
    std::vector<const ZaznamServeru*> nalezene;
    for (const auto& z : seznam) {
        if (klicSouboru(z.soubor) == klic) nalezene = {&z};
    }
    if (nalezene.empty()) {
        std::string hledany = bezDiakritiky(bezMp3(dotaz));
        for (const auto& z : seznam) {
            if (bezDiakritiky(bezMp3(z.soubor)).find(hledany) != std::string::npos) nalezene.push_back(&z);
        }
    }
    if (nalezene.empty()) throw ChybaUzivatele(std::format("Na serveru není písnička odpovídající: {}", dotaz));
    if (nalezene.size() > 1) {
        std::string seznamNazvu;
        for (const auto* z : nalezene) seznamNazvu += "\n  " + z->soubor;
        throw ChybaUzivatele(std::format("\"{}\" odpovídá víc písničkám, upřesni název:{}", dotaz, seznamNazvu));
    }

    const ZaznamServeru& z = *nalezene.front();
    if (z.odkaz) vypis("{}: dosavadní odkaz {}", z.soubor, *z.odkaz);
    std::string co = url.empty() ? std::format("{}: odkaz smazán", z.soubor)
                                 : std::format("{}: odkaz {}", z.soubor, url);
    if (volby.zkouska) {
        vypis("{} (jen zkouška, nic se nezapsalo)", co);
        return;
    }
    try {
        server.nastavOdkaz(z.soubor, neprazdny(url));
    } catch (const ChybaServeru& e) {
        throw ChybaUzivatele(std::format("Odkaz se nepodařilo uložit: {}.", e.what()));
    }
    vypis("{}", co);
}

void vypisShrnuti(const Statistika& s, bool jenTagovat, bool zkouska) {
    std::vector<std::string> casti;
    if (!jenTagovat) casti.push_back(std::format("{} staženo", s.stazeno));
    casti.push_back(std::format("{} s nalezenými tagy", s.nalezeno));
    casti.push_back(std::format("{} nenalezeno", s.nenalezeno.size()));
    casti.push_back(std::format("{} už otagovaných", s.uzOtagovanych));
    casti.push_back(std::format("{} na seznamu přeskakovaných", s.preskoceno));
    vypis("\nHotovo{}: {}.", zkouska ? " (jen zkouška, nic se nezapsalo)" : "", spoj(casti, ", "));

    if (!s.nenalezeno.empty()) {
        vypis("Nenalezené (mají jen interpreta a název):");
        for (const auto& jmeno : s.nenalezeno) vypis("  - {}", jmeno);
        vypis("Nechceš je zkoušet znovu? Přidej je: {} -x \"název souboru.mp3\"", PROGRAM);
    }
}

void spust(const Volby& volby) {
    if (volby.serverUrl || volby.token) {
        ulozNastaveniServeru(cesty::config(), volby);
        return;
    }

    // -x a b c: prvni polozka je hodnota prepinace, dalsi jsou volne argumenty
    if (!volby.preskocit.empty()) {
        std::vector<std::string> polozky = volby.preskocit;
        polozky.insert(polozky.end(), volby.volneArgumenty.begin(), volby.volneArgumenty.end());
        pridejDoPreskakovanych(cesty::preskocit(), polozky);
        return;
    }

    if (volby.odkaz) {
        Konfigurace konfigurace = nactiKonfiguraci(cesty::config());
        Http http;
        std::optional<Server> server = serverZKonfigurace(http, konfigurace);
        if (!server) throw ChybaUzivatele(chybiServer("--odkaz"));
        nastavOdkaz(volby, *server);
        return;
    }

    // volne argumenty bez prepinace se berou jako dalsi slozky
    std::vector<std::string> slozkyKTagovani = volby.slozky;
    slozkyKTagovani.insert(slozkyKTagovani.end(), volby.volneArgumenty.begin(), volby.volneArgumenty.end());
    bool jenTagovat = !slozkyKTagovani.empty() || !volby.pisnicky.empty();
    if (jenTagovat && volby.server) {
        throw ChybaUzivatele("--server nejde s -d ani -s, jen tagování se serveru nedotýká.");
    }

    // config je potreba na stahovani, nebo kdyz se taguje bez -d (vychozi slozka)
    std::optional<Konfigurace> konfigurace;
    if (!jenTagovat || slozkyKTagovani.empty()) konfigurace = nactiKonfiguraci(cesty::config());

    Http http;
    // server jen pri stahovani, -d a -s se ho nedotykaji
    std::optional<Server> server =
        jenTagovat ? std::optional<Server>() : serverZKonfigurace(http, *konfigurace);
    if (volby.server && !server) throw ChybaUzivatele(chybiServer("--server"));

    Statistika statistika;
    Tagovac tagovac(http, statistika,
                    {.minShoda = volby.minShoda, .zkouska = volby.zkouska, .ulozitCover = volby.ulozitCover});

    if (jenTagovat) {
        std::vector<fs::path> slozky;
        if (slozkyKTagovani.empty()) {
            slozky.push_back(konfigurace->slozkaMp3);
        } else {
            std::ranges::transform(slozkyKTagovani, std::back_inserter(slozky), rozbalCestu);
        }
        jenTaguj(volby, slozky, tagovac);
    } else {
        std::vector<Pisnicka> playlist = stahujZPlaylistu(volby, *konfigurace, http, tagovac, statistika);
        if (server) synchronizujSeServerem(volby, *konfigurace, *server, playlist, tagovac, statistika);
    }

    vypisShrnuti(statistika, jenTagovat, volby.zkouska);
}

}  // namespace

}  // namespace ps

int main(int argc, char** argv) {
    using namespace ps;

    // prepinace se kontroluji jeste pred nactenim configu, aby --help fungoval vzdy
    Volby volby;
    try {
        volby = nactiPrepinace(argc, argv);
    } catch (const ChybaPrepinacu& e) {
        vypisChybu("Špatné přepínače: {}\nNápověda: {} --help", e.what(), PROGRAM);
        return 1;
    }

    if (volby.napoveda) {
        std::cout << napoveda() << '\n';
        return 0;
    }

    try {
        spust(volby);
    } catch (const ChybaUzivatele& e) {
        vypisChybu("{}", e.what());
        return 1;
    } catch (const std::exception& e) {
        vypisChybu("Chyba: {}", e.what());
        return 1;
    }
    return 0;
}

