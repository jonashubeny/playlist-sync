#pragma once

#include <string>
#include <vector>

namespace ps {

struct VysledekProcesu {
    int kod = -1;  // -1 = nespustil se nebo ho zabil signal
    std::string vystup;
    std::string chyby;
};

// spusti program bez shellu (hleda ho v PATH), stdin je /dev/null,
// pocka na konec a vrati jeho stdout a stderr
VysledekProcesu spust(const std::string& program, const std::vector<std::string>& argumenty);

}  // namespace ps
