#pragma once

#include "audio_buffer.hpp"
#include "problem.hpp"
#include "segmenter.hpp"
#include "whisper_engine.hpp"

#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace captionear {

/// Fast shows every draft at once, steady only the words that have settled, and
/// sentences only what is final.
enum class Pace { fast, steady, sentences };

struct Caption {
    std::string text;
    std::string language;
    bool is_final = false;
    std::size_t stable = 0;  // bytes at the start that have stopped changing
    std::chrono::milliseconds compute{};
    std::chrono::milliseconds delay{};  // since the last word was heard (finals only)
};

/// Turns buffered audio into captions on its own thread: drafts while someone
/// is speaking, then one final line per utterance. An empty final caption
/// means "drop the draft, it wasn't speech".
class Captioner {
public:
    using CaptionCallback = std::function<void(const Caption&)>;
    using SpeechCallback = std::function<void(bool speaking)>;
    using ErrorCallback = std::function<void(const Problem&)>;

    /// Callbacks run on the caption thread. `language` empty means detect it.
    Captioner(AudioBuffer& audio, WhisperEngine& engine, SpeechDetector& detector, std::string language,
              bool drafts, CaptionCallback on_caption, SpeechCallback on_speech, ErrorCallback on_error);

    /// True once every caption is out after the audio buffer was closed, or after an error.
    [[nodiscard]] bool done() const { return done_; }

private:
    void run(std::stop_token stop);
    void step(std::stop_token stop);
    void draft(std::stop_token stop);
    void report_speech(bool speaking);
    void finish(const Segmenter::Utterance& utterance, std::stop_token stop);
    [[nodiscard]] SpokenLanguage language() const;

    AudioBuffer& audio_;
    WhisperEngine& engine_;
    SpeechDetector& detector_;
    const std::string fixed_language_;
    const bool drafts_;
    CaptionCallback on_caption_;
    SpeechCallback on_speech_;
    ErrorCallback on_error_;

    Segmenter segmenter_;
    std::vector<float> pending_;  // less than one frame, awaiting more audio
    std::chrono::steady_clock::time_point last_audio_;
    std::string heard_language_;
    std::string draft_text_;
    std::size_t drafted_samples_ = 0;
    bool draft_shown_ = false;
    bool speaking_ = false;  // as last reported
    std::atomic<bool> done_ = false;

    std::jthread thread_;  // last: stops and joins before the rest goes away
};

}  // namespace captionear
