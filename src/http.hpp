#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "json.hpp"

typedef void CURL;

namespace ps {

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

// HTTP klient nad libcurl. Jedno spojeni se pouziva pro vsechny pozadavky
// (keep-alive), takze opakovane dotazy na Deezer jsou rychlejsi.
class Http {
public:
    Http();
    ~Http();
    Http(const Http&) = delete;
    Http& operator=(const Http&) = delete;

    // nullopt = sitova chyba nebo timeout; HTTP chyba (404, ...) je odpoved
    std::optional<OdpovedHttp> get(const std::string& adresa, std::chrono::milliseconds limit);

    // GET s parametry v URL, odpoved jako JSON; zkusi to 3x, pri prekroceni
    // kvoty Deezeru chvili pocka
    std::optional<json> getJson(const std::string& adresa, const Parametry& parametry = {});

    // obrazek (cover); nullopt, kdyz server nevrati 2xx
    std::optional<Obrazek> getObrazek(const std::string& adresa);

private:
    std::string zakoduj(const std::string& text);

    struct Uvolni {
        void operator()(CURL* curl) const;
    };
    std::unique_ptr<CURL, Uvolni> curl_;
};

}  // namespace ps
