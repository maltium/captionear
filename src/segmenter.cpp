#include "segmenter.hpp"

#include <algorithm>
#include <utility>

namespace captionear {

std::span<const float> Segmenter::current() const {
    return in_speech_ ? std::span<const float>(audio_) : std::span<const float>();
}

void Segmenter::reset() {
    audio_.clear();
    probabilities_.clear();
    in_speech_ = false;
    loud_run_ = 0;
    quiet_run_ = 0;
}

std::optional<Segmenter::Utterance> Segmenter::feed(std::span<const float, kFrame> frame, float probability) {
    audio_.insert(audio_.end(), frame.begin(), frame.end());
    probabilities_.push_back(probability);

    if (!in_speech_) {
        loud_run_ = probability >= options_.start_threshold ? loud_run_ + 1 : 0;
        if (loud_run_ >= options_.start_frames) {
            in_speech_ = true;
            quiet_run_ = 0;
            return std::nullopt;
        }
        // One short of the start, as the frame that starts speech is added next.
        const auto keep = static_cast<std::size_t>(options_.preroll_frames + options_.start_frames - 1);
        if (probabilities_.size() > keep) {
            const auto extra = static_cast<std::ptrdiff_t>(probabilities_.size() - keep);
            probabilities_.erase(probabilities_.begin(), probabilities_.begin() + extra);
            audio_.erase(audio_.begin(), audio_.begin() + extra * static_cast<std::ptrdiff_t>(kFrame));
        }
        return std::nullopt;
    }

    quiet_run_ = probability < options_.stop_threshold ? quiet_run_ + 1 : 0;
    const auto length = static_cast<int>(probabilities_.size());
    const int pause = length >= options_.long_after ? options_.long_pause : options_.end_pause;
    if (quiet_run_ >= pause) return finish();
    if (length >= options_.max_frames) return cut();
    return std::nullopt;
}

Segmenter::Utterance Segmenter::finish() {
    Utterance done{std::move(audio_), static_cast<std::size_t>(quiet_run_) * kFrame};
    reset();
    return done;
}

Segmenter::Utterance Segmenter::cut() {
    // Nobody paused. Split at the least speech-like recent frame and carry the
    // rest over, so that no word is lost and the next line starts cleanly.
    const auto window = std::min<std::ptrdiff_t>(options_.cut_window, std::ssize(probabilities_) - 1);
    const auto quietest = std::min_element(probabilities_.end() - window, probabilities_.end());
    const auto split = quietest - probabilities_.begin();
    const auto sample = split * static_cast<std::ptrdiff_t>(kFrame);

    std::vector<float> rest(audio_.begin() + sample, audio_.end());
    std::vector<float> rest_probabilities(quietest, probabilities_.end());
    audio_.resize(static_cast<std::size_t>(sample));
    Utterance done{std::exchange(audio_, std::move(rest)), 0};
    probabilities_ = std::move(rest_probabilities);
    quiet_run_ = 0;
    return done;
}

}  // namespace captionear
