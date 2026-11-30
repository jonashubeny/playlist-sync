#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ps {

// Seznam souboru, ktere se pri tagovani preskoci (preskocit.txt): jeden nazev
// souboru nebo vzor s * a ? na radek, radky zacinajici # se ignoruji.
class SeznamPreskakovanych {
public:
    SeznamPreskakovanych() = default;  // prazdny, nic se nepreskakuje
    static SeznamPreskakovanych nacti(const std::filesystem::path& soubor);

    // odpovida jmeno souboru nebo cela cesta nekteremu vzoru?
    bool obsahuje(const std::filesystem::path& soubor) const;

    const std::vector<std::string>& polozky() const { return polozky_; }

private:
    std::vector<std::string> polozky_;
    std::vector<std::u32string> vzory_;  // polozky jako Unicode znaky
};

// prida polozky na konec seznamu (existujici soubor jen jmenem, vzor jak je)
// a vypise, co pridal
void pridejDoPreskakovanych(const std::filesystem::path& soubor, const std::vector<std::string>& polozky);

}  // namespace ps
