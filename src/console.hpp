#pragma once

#include <chrono>
#include <cstddef>

/// What the terminal version needs from the system it runs on.
namespace captionear::console {

/// Makes sure the terminal understands our text. Call it first thing in main().
void prepare();

/// False if the output goes to a file or another program.
[[nodiscard]] bool is_terminal();

/// In characters.
[[nodiscard]] std::size_t width();

/// Makes wait_for_quit() receive Ctrl+C and the like, instead of them ending the
/// program. Call it before any thread starts.
void catch_quit();

/// True if we were asked to quit before the timeout.
[[nodiscard]] bool wait_for_quit(std::chrono::milliseconds timeout);

}  // namespace captionear::console
