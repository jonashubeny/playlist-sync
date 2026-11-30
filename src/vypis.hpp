#pragma once

#include <format>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace ps {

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

}  // namespace ps
