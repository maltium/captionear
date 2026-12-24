#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace captionear {

[[nodiscard]] std::string_view trimmed(std::string_view text);

/// ASCII-only case folding; other characters must match exactly.
[[nodiscard]] bool equals_ignoring_case(std::string_view a, std::string_view b);

/// Bytes at the start of `now` that `before` also had, ending on a word
/// boundary. This part of a live draft has stopped changing.
[[nodiscard]] std::size_t stable_prefix(std::string_view before, std::string_view now);

struct Confidence {
    float no_speech = 0.0F;    // probability that there was no speech at all
    float avg_logprob = 0.0F;  // 0 is certain, below about -1 is guesswork
};

/// Whisper invents text over music and noise: stock phrases from its training
/// data, endless loops, or low-confidence guesses. True if this looks like it.
[[nodiscard]] bool looks_invented(std::string_view text, const Confidence& confidence);

/// The last `max_chars` characters of UTF-8 text, never splitting one.
[[nodiscard]] std::string_view tail(std::string_view text, std::size_t max_chars);

}  // namespace captionear
