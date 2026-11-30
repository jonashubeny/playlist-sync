#include "tagy.hpp"

#include <charconv>
#include <cmath>
#include <format>
#include <unordered_map>

#include <attachedpictureframe.h>
#include <id3v2tag.h>
#include <mpegfile.h>
#include <textidentificationframe.h>

#include "proces.hpp"
#include "soubory.hpp"
#include "text.hpp"
#include "vypis.hpp"

namespace ps {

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

}  // namespace ps
