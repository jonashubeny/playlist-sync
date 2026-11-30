#include "http.hpp"

#include <stdexcept>
#include <thread>

#include <curl/curl.h>

#include "text.hpp"

namespace ps {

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

}  // namespace

void Http::Uvolni::operator()(CURL* curl) const {
    curl_easy_cleanup(curl);
}

Http::Http() {
    static const CurlGlobalne globalne;
    curl_.reset(curl_easy_init());
    if (!curl_) throw std::runtime_error("libcurl se nepodařilo inicializovat");
}

Http::~Http() = default;

std::optional<OdpovedHttp> Http::get(const std::string& adresa, std::chrono::milliseconds limit) {
    CURL* curl = curl_.get();
    OdpovedHttp odpoved;
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, adresa.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, UA);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(limit.count()));
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, pridejData);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &odpoved.telo);
    if (curl_easy_perform(curl) != CURLE_OK) return std::nullopt;

    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &odpoved.kod);
    char* typ = nullptr;
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &typ);
    if (typ) odpoved.typ = typ;
    return odpoved;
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

}  // namespace ps
