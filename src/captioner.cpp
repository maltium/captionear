#include "captioner.hpp"

#include <algorithm>
#include <utility>

namespace captionear {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr std::size_t kDraftEvery = kSampleRate * 2 / 5;     // 400 ms of new audio
constexpr std::size_t kDetectAfter = kSampleRate * 3 / 2;    // a language heard for less isn't worth remembering
constexpr milliseconds kPoll{100};
constexpr milliseconds kStreamGone{300};  // no audio at all: the app paused or closed

milliseconds since(Clock::time_point start) { return std::chrono::duration_cast<milliseconds>(Clock::now() - start); }

}  // namespace

Captioner::Captioner(AudioBuffer& audio, WhisperEngine& engine, SpeechDetector& detector, std::string language,
                     bool drafts, CaptionCallback on_caption, SpeechCallback on_speech, ErrorCallback on_error)
    : audio_(audio),
      engine_(engine),
      detector_(detector),
      fixed_language_(std::move(language)),
      drafts_(drafts),
      on_caption_(std::move(on_caption)),
      on_speech_(std::move(on_speech)),
      on_error_(std::move(on_error)),
      last_audio_(Clock::now()),
      thread_([this](std::stop_token stop) { run(std::move(stop)); }) {}

void Captioner::run(std::stop_token stop) {
    try {
        while (!stop.stop_requested() && !done_) step(stop);
    } catch (const std::exception& error) {
        on_error_(problem_of(error));
    }
    report_speech(false);
    done_ = true;
}

void Captioner::report_speech(bool speaking) {
    if (std::exchange(speaking_, speaking) != speaking) on_speech_(speaking);
}

void Captioner::step(std::stop_token stop) {
    const bool ended = audio_.closed();  // before taking the audio, so none can slip in between
    auto fresh = audio_.pop_all(stop, kPoll);
    if (stop.stop_requested()) return;
    if (!fresh.empty()) {
        last_audio_ = Clock::now();
    } else if (segmenter_.in_speech() && (ended || since(last_audio_) >= kStreamGone)) {
        // A paused app sends nothing, not silence. Finish the sentence anyway.
        fresh.assign(Segmenter::kFrame, 0.0F);
    } else {
        done_ = ended;
        return;
    }

    pending_.insert(pending_.end(), fresh.begin(), fresh.end());
    const auto usable = pending_.size() - pending_.size() % Segmenter::kFrame;
    const std::span<const float> frames(pending_.data(), usable);
    const auto probabilities = detector_.probabilities(frames);

    for (std::size_t i = 0; i < probabilities.size() && !stop.stop_requested(); ++i) {
        const auto frame = frames.subspan(i * Segmenter::kFrame).first<Segmenter::kFrame>();
        if (const auto utterance = segmenter_.feed(frame, probabilities[i])) finish(*utterance, stop);
        // At once, as finishing the next one may take a while.
        if (segmenter_.in_speech()) report_speech(true);
    }
    pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(usable));

    report_speech(segmenter_.in_speech());  // after the captions of what has ended

    // One draft per pass however much arrived, so drafts can never pile up.
    if (drafts_ && segmenter_.in_speech() && segmenter_.current().size() >= drafted_samples_ + kDraftEvery) draft(stop);
}

SpokenLanguage Captioner::language() const {
    if (!fixed_language_.empty()) return {fixed_language_, true};
    return {heard_language_, false};
}

void Captioner::draft(std::stop_token stop) {
    const auto start = Clock::now();
    const auto audio = segmenter_.current();
    drafted_samples_ = audio.size();
    auto result = engine_.transcribe(audio, language(), Quality::draft, stop);
    if (stop.stop_requested() || looks_invented(result.text, result.confidence)) return;

    const auto stable = stable_prefix(draft_text_, result.text);
    draft_text_ = result.text;
    draft_shown_ = true;
    on_caption_({std::move(result.text), std::move(result.language), false, stable, since(start), {}});
}

void Captioner::finish(const Segmenter::Utterance& utterance, std::stop_token stop) {
    const auto start = Clock::now();
    auto result = engine_.transcribe(utterance.audio, language(), Quality::final, stop);
    draft_text_.clear();
    drafted_samples_ = 0;
    if (stop.stop_requested()) return;

    if (looks_invented(result.text, result.confidence)) {
        if (std::exchange(draft_shown_, false)) {
            Caption nothing;
            nothing.is_final = true;
            on_caption_(nothing);
        }
        return;
    }
    draft_shown_ = false;
    if (utterance.audio.size() >= kDetectAfter) heard_language_ = result.language;
    const milliseconds quiet(utterance.trailing_quiet * 1000 / kSampleRate);
    const auto size = result.text.size();
    on_caption_({std::move(result.text), std::move(result.language), true, size, since(start),
                 quiet + since(last_audio_)});
}

}  // namespace captionear
