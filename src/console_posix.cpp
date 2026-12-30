#include "console.hpp"

#include <pthread.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <csignal>
#include <ctime>

namespace captionear::console {
namespace {

sigset_t quit_signals() {
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    return signals;
}

}  // namespace

void prepare() {}

bool is_terminal() { return isatty(STDOUT_FILENO) != 0; }

std::size_t width() {
    winsize size{};
    return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 10 ? size.ws_col : 80;
}

void catch_quit() {
    const auto signals = quit_signals();
    pthread_sigmask(SIG_BLOCK, &signals, nullptr);
}

bool wait_for_quit(std::chrono::milliseconds timeout) {
    const auto signals = quit_signals();
    const timespec time{timeout.count() / 1000, (timeout.count() % 1000) * 1'000'000};
    return sigtimedwait(&signals, nullptr, &time) > 0;
}

}  // namespace captionear::console
