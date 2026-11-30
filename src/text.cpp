#include "text.hpp"

#include <cstdlib>
#include <memory>

#include <utf8proc.h>

namespace ps {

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

std::string nfkd(std::string_view s) {
    utf8proc_uint8_t* vystup = nullptr;
    auto n = utf8proc_map(bajty(s), static_cast<utf8proc_ssize_t>(s.size()), &vystup,
                          static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_DECOMPOSE | UTF8PROC_COMPAT));
    std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)> hlidac(vystup, &std::free);
    if (n < 0) return std::string(s);  // neplatne UTF-8, nechat jak je
    return std::string(reinterpret_cast<const char*>(vystup), static_cast<size_t>(n));
}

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

std::u32string naZnaky(std::string_view s) {
    std::u32string znaky;
    for (size_t i = 0; i < s.size();) {
        auto [kod, delka] = dalsiZnak(s, i);
        znaky += kod;
        i += delka;
    }
    return znaky;
}

}  // namespace ps
