#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace captionear {

/// Splits a stream of audio into utterances, given how likely each frame is
/// to be speech. Pure logic: no model, no clock.
class Segmenter {
public:
    static constexpr std::size_t kFrame = 512;  // 32 ms, fixed by the Silero model

    struct Options {
        float start_threshold = 0.5F;
        float stop_threshold = 0.35F;
        int start_frames = 2;     // speech needed to begin
        int preroll_frames = 10;  // kept from before the start, for soft first sounds
        int end_pause = 16;       // ~510 ms of quiet ends an utterance
        int long_after = 156;     // past ~5 s...
        int long_pause = 6;       // ...a ~190 ms breath is enough
        int max_frames = 375;     // 12 s: cut even without a pause
        int cut_window = 94;      // at the quietest frame in the last ~3 s
    };

    struct Utterance {
        std::vector<float> audio;
        std::size_t trailing_quiet = 0;  // samples of quiet at the end
    };

    Segmenter() : Segmenter(Options{}) {}
    explicit Segmenter(Options options) : options_(options) {}

    /// Feeds one frame. Returns an utterance when one has just finished.
    std::optional<Utterance> feed(std::span<const float, kFrame> frame, float speech_probability);

    [[nodiscard]] bool in_speech() const { return in_speech_; }

    /// Audio of the utterance in progress; empty when nobody is speaking.
    [[nodiscard]] std::span<const float> current() const;

    void reset();

private:
    Utterance finish();
    Utterance cut();

    Options options_;
    std::vector<float> audio_;  // the pre-roll while idle, else the utterance
    std::vector<float> probabilities_;
    bool in_speech_ = false;
    int loud_run_ = 0;
    int quiet_run_ = 0;
};

}  // namespace captionear
