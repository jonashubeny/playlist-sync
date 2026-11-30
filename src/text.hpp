#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace ps {

std::string maleAscii(std::string_view s);

// pripona .mp3 bez ohledu na velikost pismen
bool konciNaMp3(std::string_view jmeno);
std::string bezMp3(std::string_view jmeno);

std::string nahradVse(std::string s, std::string_view co, std::string_view cim);

// rozdeli text podle oddelovace; vzdy vrati aspon jednu (treba prazdnou) cast
std::vector<std::string> rozdel(std::string_view s, std::string_view oddelovac);
std::string spoj(const std::vector<std::string>& casti, std::string_view oddelovac);

// orizne bile znaky na obou koncich vcetne Unicode mezer (NBSP, U+2000..200A,
// U+3000, BOM, ...). Pouziva ho jmenoSouboru, takze se sada znaku nesmi menit.
std::string orizni(std::string_view s);

// Unicode NFKD (rozlozi "e" s hackem na "e" + kombinujici hacek)
std::string nfkd(std::string_view s);

// mala pismena bez diakritiky, pro hledani v -s
std::string bezDiakritiky(std::string_view text);

// text jako posloupnost Unicode znaku; neplatny bajt b se prevede na
// U+DC00 + b (nikdy nekoliduje s platnym znakem)
std::u32string naZnaky(std::string_view s);

}  // namespace ps
