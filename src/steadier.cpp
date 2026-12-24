#include "steadier.hpp"

#include "text.hpp"

#include <algorithm>
#include <utility>

namespace captionear {

std::optional<Caption> Steadier::pass(Caption caption) {
    if (caption.is_final) {
        recent_.clear();
        shown_.clear();
        return caption;
    }
    if (pace_ == Pace::fast) return caption;
    if (pace_ == Pace::sentences) return std::nullopt;

    recent_.push_back(caption.text);
    if (recent_.size() > kAgreeing) recent_.pop_front();
    if (recent_.size() == kAgreeing) {
        auto agreed = caption.text.size();
        for (const auto& earlier : recent_) agreed = std::min(agreed, stable_prefix(earlier, caption.text));
        // Take a correction only once it has caught up with what's on screen.
        // Until then, or until the final caption, leave the text alone.
        if (agreed >= shown_.size()) shown_ = caption.text.substr(0, agreed);
    }
    if (shown_.empty()) return std::nullopt;
    caption.text = shown_;
    caption.stable = shown_.size();
    return caption;
}

}  // namespace captionear
