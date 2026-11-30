#pragma once

#include <stdexcept>
#include <string>
#include <vector>

namespace ps {

struct Volby {
    bool napoveda = false;     // -h, --help
    bool otagovat = false;     // --otagovat
    bool zkouska = false;      // -n, --dry-run
    bool vynutit = false;      // -f, --force
    bool ulozitCover = false;  // --save-cover
    double minShoda = 0.75;    // --min-score
    std::vector<std::string> slozky;     // -d, --dir
    std::vector<std::string> pisnicky;   // -s, --pisnicka
    std::vector<std::string> preskocit;  // -x, --preskocit
    std::vector<std::string> volneArgumenty;
};

class ChybaPrepinacu : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// precte prepinace (getopt_long: skupiny -nf, -dSLOZKA, --dir=X, --dir X, --);
// hodnota v dalsim argumentu nesmi zacinat pomlckou, to je skoro jiste
// zapomenuta hodnota. Pri chybe hodi ChybaPrepinacu.
Volby nactiPrepinace(int argc, char** argv);

std::string napoveda();

}  // namespace ps
