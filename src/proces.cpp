#include "proces.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <format>
#include <utility>

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace ps {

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

}  // namespace ps
