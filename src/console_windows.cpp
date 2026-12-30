#include "console.hpp"

#include <windows.h>

#include <cstdlib>

namespace captionear::console {
namespace {

HANDLE output() { return GetStdHandle(STD_OUTPUT_HANDLE); }

HANDLE quit_event() {
    static const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return event;
}

UINT codepage_before = 0;
DWORD mode_before = 0;

}  // namespace

void prepare() {
    if (!GetConsoleMode(output(), &mode_before)) return;
    // The terminal outlives us, so leave it as it was.
    codepage_before = GetConsoleOutputCP();
    std::atexit([] {
        SetConsoleMode(output(), mode_before);
        SetConsoleOutputCP(codepage_before);
    });
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleMode(output(), mode_before | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
}

bool is_terminal() {
    DWORD mode = 0;
    return GetConsoleMode(output(), &mode) != 0;
}

std::size_t width() {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(output(), &info)) return 80;
    const int columns = info.srWindow.Right - info.srWindow.Left + 1;
    return columns > 10 ? static_cast<std::size_t>(columns) : 80;
}

void catch_quit() {
    (void)quit_event();
    SetConsoleCtrlHandler(
        [](DWORD) -> BOOL {
            SetEvent(quit_event());
            return TRUE;
        },
        TRUE);
}

bool wait_for_quit(std::chrono::milliseconds timeout) {
    return WaitForSingleObject(quit_event(), static_cast<DWORD>(timeout.count())) == WAIT_OBJECT_0;
}

}  // namespace captionear::console
