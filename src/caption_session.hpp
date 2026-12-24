#pragma once

#include "captioner.hpp"
#include "models.hpp"
#include "pipewire_capture.hpp"
#include "problem.hpp"
#include "translator.hpp"

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

namespace captionear {

struct Status {
    enum class Kind { off, loading, loading_translation, loaded, waiting, listening, speaking, quiet, reconnecting, fell_behind, untranslated, failed };
    Kind kind = Kind::off;
    Problem problem;  // for the last four
};

/// Everything needed to turn audio into captions, behind an on/off
/// switch that never blocks the caller. While off, nothing is captured; the
/// model stays in GPU memory for a while so that turning on again is instant.
class CaptionSession {
public:
    struct Request {
        CaptureTarget source;
        std::string language;  // empty: detect
        std::string translate_into;  // a code from kLanguages; empty: don't translate
        Pace pace = Pace::steady;
        bool operator==(const Request&) const = default;
    };
    using CaptionCallback = std::function<void(const Caption&)>;
    using StatusCallback = std::function<void(const Status&)>;

    /// Callbacks run on background threads and must not call back into this.
    /// `on_translation` gets every caption again, translated, a little later, if
    /// the request asks for that. Speech already in that language comes unchanged.
    CaptionSession(Models models, CaptionCallback on_caption, CaptionCallback on_translation, StatusCallback on_status,
                   std::chrono::seconds keep_model = std::chrono::minutes(5));

    /// Starts, or switches to something else if already running.
    void start(Request request);
    void stop();

    /// For models that were installed, removed or chosen since. Takes effect at once.
    void set_models(Models models);

private:
    void run(std::stop_token stop);
    /// Captions `request` until it changes. Returns the reason if it failed.
    std::optional<Problem> serve(const Request& request, std::stop_token stop);
    void load_models();
    [[nodiscard]] Models models();
    [[nodiscard]] bool still_wanted(const Request& request);

    const CaptionCallback on_caption_;
    const CaptionCallback on_translation_;
    const StatusCallback on_status_;
    const std::chrono::seconds keep_model_;

    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::optional<Request> wanted_;
    Models models_;
    unsigned models_version_ = 0;  // so that a running session notices a change

    // Only used on thread_.
    std::unique_ptr<WhisperEngine> engine_;
    std::unique_ptr<SpeechDetector> detector_;
    std::unique_ptr<TranslationEngine> translation_engine_;  // lent to a Translator while serving
    std::filesystem::path speech_loaded_;
    std::filesystem::path translation_loaded_;

    std::jthread thread_;  // last: stops and joins before the rest goes away
};

}  // namespace captionear
