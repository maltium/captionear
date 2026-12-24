#include "caption_session.hpp"

#include "steadier.hpp"

#include "pipewire_capture.hpp"

#include <atomic>
#include <stdexcept>
#include <utility>

namespace captionear {

using namespace std::chrono_literals;

CaptionSession::CaptionSession(Models models, CaptionCallback on_caption, CaptionCallback on_translation,
                               StatusCallback on_status, std::chrono::seconds keep_model)
    : on_caption_(std::move(on_caption)),
      on_translation_(std::move(on_translation)),
      on_status_(std::move(on_status)),
      keep_model_(keep_model),
      models_(std::move(models)),
      thread_([this](std::stop_token stop) { run(std::move(stop)); }) {}

void CaptionSession::start(Request request) {
    {
        const std::lock_guard lock(mutex_);
        wanted_ = std::move(request);
    }
    changed_.notify_all();
}

void CaptionSession::stop() {
    {
        const std::lock_guard lock(mutex_);
        wanted_.reset();
    }
    changed_.notify_all();
}

void CaptionSession::set_models(Models models) {
    {
        const std::lock_guard lock(mutex_);
        if (models == models_) return;
        models_ = std::move(models);
        ++models_version_;
    }
    changed_.notify_all();
}

Models CaptionSession::models() {
    const std::lock_guard lock(mutex_);
    return models_;
}

bool CaptionSession::still_wanted(const Request& request) {
    const std::lock_guard lock(mutex_);
    return wanted_ == request;
}

void CaptionSession::run(std::stop_token stop) {
    while (!stop.stop_requested()) {
        std::unique_lock lock(mutex_);
        const auto wanted = [this] { return wanted_.has_value(); };
        if (engine_) {
            if (!changed_.wait_for(lock, stop, keep_model_, wanted) && !stop.stop_requested()) {
                engine_.reset();  // unused for a while: give the GPU memory back
                translation_engine_.reset();
                continue;
            }
        } else {
            changed_.wait(lock, stop, wanted);
        }
        if (stop.stop_requested()) return;
        const Request request = *wanted_;
        lock.unlock();

        if (const auto problem = serve(request, stop)) {
            {
                // Don't retry in a loop; the next start() tries again.
                const std::lock_guard relock(mutex_);
                if (wanted_ == request) wanted_.reset();
            }
            engine_.reset();
            translation_engine_.reset();
            on_status_({Status::Kind::failed, *problem});
        } else if (!stop.stop_requested()) {
            const std::lock_guard relock(mutex_);
            if (!wanted_) on_status_({Status::Kind::off, {}});
        }
    }
}

void CaptionSession::load_models() {
    const auto files = models();
    if (!detector_) detector_ = std::make_unique<SpeechDetector>(files.speech_detection);
    if (speech_loaded_ != files.whisper) engine_.reset();  // another was chosen
    if (!engine_) {
        on_status_({Status::Kind::loading, {}});
        engine_ = std::make_unique<WhisperEngine>(files.whisper, files.use_gpu);
        speech_loaded_ = files.whisper;
    }
    detector_->reset();
}

std::optional<Problem> CaptionSession::serve(const Request& request, std::stop_token stop) try {
    const auto version = [this] {
        const std::lock_guard lock(mutex_);
        return models_version_;
    }();
    load_models();
    if (stop.stop_requested() || !still_wanted(request)) return std::nullopt;

    // One each, as they revise their drafts separately. The callbacks run on
    // different threads, but each of these is only used on one.
    Steadier steady_original(request.pace);
    Steadier steady_translation(request.pace);

    if (translation_loaded_ != models().translation) translation_engine_.reset();  // another was chosen

    if (request.translate_into.empty() || translation_engine_) on_status_({Status::Kind::loaded, {}});

    std::optional<Translator> translator;
    if (!request.translate_into.empty()) {
        translator.emplace(
            request.translate_into,
            [this]() -> TranslationEngine& {
                if (!translation_engine_) {
                    on_status_({Status::Kind::loading_translation, {}});
                    const auto files = models();
                    translation_engine_ = std::make_unique<TranslationEngine>(files.translation, files.use_gpu);
                    translation_loaded_ = files.translation;
                    on_status_({Status::Kind::loaded, {}});
                }
                return *translation_engine_;
            },
            [&](const Caption& caption) {
                if (const auto shown = steady_translation.pass(caption)) on_translation_(*shown);
            },
            [this](const Problem& problem) { on_status_({Status::Kind::untranslated, problem}); });
    } else {
        translation_engine_.reset();  // switched off: no reason to hold on to the memory
    }

    AudioBuffer audio;
    std::mutex failure_mutex;
    std::optional<Problem> failure;
    const Captioner captioner(
        audio, *engine_, *detector_, request.language, request.pace != Pace::sentences,
        [&](const Caption& caption) {
            if (const auto shown = steady_original.pass(caption)) on_caption_(*shown);
            if (translator) translator->submit(caption);
        },
        [this](bool speaking) { on_status_({speaking ? Status::Kind::speaking : Status::Kind::quiet, {}}); },
        [&](const Problem& problem) {
            const std::lock_guard lock(failure_mutex);
            failure = problem;
        });

    const auto on_links = [this](int count) {
        on_status_({count > 0 ? Status::Kind::listening : Status::Kind::waiting, {}});
    };
    std::optional<PipeWireCapture> capture;
    bool reported = false;
    while (!stop.stop_requested()) {
        if (capture && capture->disconnected()) {
            capture.reset();
            on_status_({Status::Kind::reconnecting, {TRANSLATABLE("Problem", "lost the connection to PipeWire"), {}}});
            reported = true;
        }
        if (!capture) {
            try {
                capture.emplace(request.source,
                                [&](std::span<const float> samples) { audio.push(samples); }, on_links);
                reported = false;
            } catch (const std::runtime_error& error) {
                if (!std::exchange(reported, true)) on_status_({Status::Kind::reconnecting, problem_of(error)});
            }
        }
        if (const auto dropped = audio.take_dropped(); dropped >= kSampleRate)
            on_status_({Status::Kind::fell_behind, {TRANSLATABLE("Problem", "skipped %1 s of audio"), std::to_string(dropped / kSampleRate)}});
        {
            const std::lock_guard lock(failure_mutex);
            if (failure) return failure;
        }
        std::unique_lock lock(mutex_);
        if (changed_.wait_for(lock, stop, 500ms, [&] { return wanted_ != request || models_version_ != version; })) break;
    }
    return std::nullopt;
} catch (const std::exception& error) {
    return problem_of(error);
}

}  // namespace captionear
