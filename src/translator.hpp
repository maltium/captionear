#pragma once

#include "captioner.hpp"
#include "problem.hpp"
#include "translation_engine.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace captionear {

/// Translates captions on its own thread, so transcription never
/// waits for it. Final captions are translated in order, but when too many are
/// waiting the oldest are skipped, so that subtitles stay live. Of the drafts
/// only the newest is translated.
class Translator {
public:
    /// Returns the engine, loading it if need be. Called at once, on the
    /// translation thread, so that it's ready by the time someone speaks.
    using Loader = std::function<TranslationEngine&()>;
    using CaptionCallback = std::function<void(const Caption&)>;
    using ErrorCallback = std::function<void(const Problem&)>;

    static constexpr std::size_t kLiveBacklog = 3;
    static constexpr std::size_t kSkipNothing = static_cast<std::size_t>(-1);

    /// `into` is the code of one of kLanguages. Speech already in that language
    /// comes unchanged. Callbacks run on the translation thread. After an error, captions keep
    /// coming but in their original language.
    Translator(std::string into, Loader load, CaptionCallback on_caption, ErrorCallback on_error,
               std::size_t max_waiting = kLiveBacklog);

    void submit(const Caption& caption);

    /// True when everything submitted so far has been dealt with.
    [[nodiscard]] bool idle() const;

private:
    struct Waiting {
        Caption caption;
        std::chrono::steady_clock::time_point since;
    };

    void run(std::stop_token stop);
    void handle(Waiting waiting, std::stop_token stop);

    const std::string into_;
    const std::string into_name_;
    const Loader load_;
    const CaptionCallback on_caption_;
    const ErrorCallback on_error_;
    const std::size_t max_waiting_;

    mutable std::mutex mutex_;
    std::condition_variable_any ready_;
    std::deque<Waiting> finals_;
    std::optional<Waiting> draft_;
    bool busy_ = false;

    // Only used on thread_.
    TranslationEngine* engine_ = nullptr;  // none if it failed
    std::string context_;
    std::string context_language_;
    std::string last_draft_;

    std::jthread thread_;  // last: stops and joins before the rest goes away
};

}  // namespace captionear
