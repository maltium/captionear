#pragma once

#include "captioner.hpp"

#include <cstddef>
#include <deque>
#include <optional>
#include <string>

namespace captionear {

/// Decides which captions to show. Drafts get revised as more is heard, so
/// showing less of them, a little later, makes for calmer reading.
class Steadier {
public:
    explicit Steadier(Pace pace) : pace_(pace) {}

    /// Returns what to show, or nothing if this one shouldn't change anything.
    [[nodiscard]] std::optional<Caption> pass(Caption caption);

private:
    static constexpr std::size_t kAgreeing = 3;  // drafts in a row that must have a word

    const Pace pace_;
    std::deque<std::string> recent_;
    std::string shown_;
};

}  // namespace captionear
