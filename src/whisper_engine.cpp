#include "whisper_engine.hpp"

#include "audio_buffer.hpp"
#include "models.hpp"
#include "problem.hpp"

#include <whisper.h>

#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

namespace captionear {
namespace {

/// Errors go into our exceptions instead of straight to the terminal: whisper
/// also logs one when we cancel it on purpose, such as when quitting.
std::mutex log_mutex;
std::string last_log_error;

void quiet_logs() {
    static const bool done = [] {
        whisper_log_set(
            [](ggml_log_level level, const char* text, void*) {
                if (level != GGML_LOG_LEVEL_ERROR) return;
                const std::lock_guard lock(log_mutex);
                last_log_error = trimmed(text);
            },
            nullptr);
        return true;
    }();
    (void)done;
}

[[noreturn]] void fail(const char* what, std::string detail = {}) {
    const std::lock_guard lock(log_mutex);
    if (detail.empty()) detail = last_log_error;
    else if (!last_log_error.empty()) detail += " (" + last_log_error + ")";
    throw Failure(what, std::move(detail));
}

/// Whisper looks at 30 s at a time, padding what is shorter. The Segmenter cuts
/// at 12 s, so on the processor we save it more than half of the work.
constexpr int kShortWindow = 640;  // 12.8 s

constexpr std::uint64_t kWorkingMemory = 600'000'000;  // on the graphics card, besides the model itself

int cpu_threads() { return static_cast<int>(std::clamp(std::thread::hardware_concurrency() / 2, 1U, 8U)); }

}  // namespace

void WhisperEngine::Deleter::operator()(whisper_context* context) const { whisper_free(context); }
void SpeechDetector::Deleter::operator()(whisper_vad_context* context) const { whisper_vad_free(context); }

WhisperEngine::WhisperEngine(const std::filesystem::path& model, bool use_gpu) {
    quiet_logs();
    if (use_gpu) require_gpu_memory(model, kWorkingMemory);
    auto params = whisper_context_default_params();
    params.use_gpu = use_gpu;
    params.flash_attn = use_gpu;
    context_.reset(whisper_init_from_file_with_params(model.string().c_str(), params));
    if (!context_) fail(TRANSLATABLE("Problem", "could not load the speech recognition model %1"), model.string());
    if (!use_gpu || !has_gpu()) window_ = kShortWindow;
    // Detecting a language uses the window of the last run, so there has to be one.
    // The first run also compiles GPU kernels. Do it now, not on someone's first words.
    const std::vector<float> silence(kSampleRate * 2, 0.0F);
    (void)transcribe(silence, {"en", true}, Quality::draft, {});
}

WhisperEngine::~WhisperEngine() = default;

bool WhisperEngine::knows_language(const std::string& code) { return whisper_lang_id(code.c_str()) >= 0; }

/// Picks the language, or returns nothing if a draft should wait for more audio.
/// Guesses from a second or two of speech are often wildly wrong, so the less
/// there is to go on, the stronger the evidence has to be.
std::string WhisperEngine::detect(std::span<const float> audio, const std::string& likely, Quality quality) {
    constexpr std::size_t enough_to_guess = kSampleRate * 3 / 2;
    constexpr std::size_t plenty = kSampleRate * 4;
    if (audio.size() < enough_to_guess && !likely.empty()) return likely;
    if (audio.size() < enough_to_guess && quality == Quality::draft) return {};

    std::vector<float> odds(static_cast<std::size_t>(whisper_lang_max_id()) + 1);
    if (whisper_pcm_to_mel(context_.get(), audio.data(), static_cast<int>(audio.size()), cpu_threads()) != 0)
        fail(TRANSLATABLE("Problem", "speech recognition failed"));
    const int best = whisper_lang_auto_detect(context_.get(), 0, cpu_threads(), odds.data());
    if (best < 0) fail(TRANSLATABLE("Problem", "could not detect the language"));

    const float needed = audio.size() >= plenty ? 0.5F : 0.8F;
    if (odds[static_cast<std::size_t>(best)] >= needed) return whisper_lang_str(best);
    if (!likely.empty()) return likely;
    return quality == Quality::final ? whisper_lang_str(best) : std::string();
}

Transcript WhisperEngine::transcribe(std::span<const float> audio, const SpokenLanguage& language, Quality quality,
                                     std::stop_token stop) {
    // Whisper is unreliable on clips under about a second.
    constexpr std::size_t min_samples = kSampleRate * 5 / 4;
    if (audio.size() < min_samples) {
        padded_.assign(audio.begin(), audio.end());
        padded_.resize(min_samples, 0.0F);
        audio = padded_;
    }

    const auto code = language.certain ? language.code : detect(audio, language.code, quality);
    if (code.empty() || stop.stop_requested()) return {};

    const bool final = quality == Quality::final;
    auto params = whisper_full_default_params(final ? WHISPER_SAMPLING_BEAM_SEARCH : WHISPER_SAMPLING_GREEDY);
    params.n_threads = cpu_threads();
    params.beam_search.beam_size = final ? 5 : 1;
    params.greedy.best_of = 1;
    params.temperature_inc = final ? 0.2F : 0.0F;  // retries when the output loops
    params.language = code.c_str();
    params.audio_ctx = window_;
    params.no_context = true;  // one mistake shouldn't echo through later lines
    params.no_timestamps = true;
    params.single_segment = true;
    params.suppress_blank = true;
    params.suppress_nst = true;
    params.print_progress = false;
    params.print_realtime = false;
    params.print_timestamps = false;
    params.print_special = false;
    params.abort_callback = [](void* token) { return static_cast<std::stop_token*>(token)->stop_requested(); };
    params.abort_callback_user_data = &stop;

    if (whisper_full(context_.get(), params, audio.data(), static_cast<int>(audio.size())) != 0) {
        if (stop.stop_requested()) return {};
        fail(TRANSLATABLE("Problem", "speech recognition failed"));
    }

    Transcript result;
    float logprob = 0.0F;
    int tokens = 0;
    const int segments = whisper_full_n_segments(context_.get());
    for (int i = 0; i < segments; ++i) {
        result.text += whisper_full_get_segment_text(context_.get(), i);
        result.confidence.no_speech =
            std::max(result.confidence.no_speech, whisper_full_get_segment_no_speech_prob(context_.get(), i));
        for (int t = 0; t < whisper_full_n_tokens(context_.get(), i); ++t) {
            const auto token = whisper_full_get_token_data(context_.get(), i, t);
            if (token.id >= whisper_token_eot(context_.get())) continue;
            logprob += token.plog;
            ++tokens;
        }
    }
    result.text = std::string(trimmed(result.text));
    if (tokens > 0) result.confidence.avg_logprob = logprob / static_cast<float>(tokens);
    result.language = code;
    return result;
}

SpeechDetector::SpeechDetector(const std::filesystem::path& model) {
    quiet_logs();
    auto params = whisper_vad_default_context_params();
    params.n_threads = 1;
    params.use_gpu = false;  // tiny model: the trip to the GPU would cost more
    context_.reset(whisper_vad_init_from_file_with_params(model.string().c_str(), params));
    if (!context_) fail(TRANSLATABLE("Problem", "could not load the speech detection model %1"), model.string());
    reset();  // whisper.cpp leaves its memory of earlier frames uninitialised
}

SpeechDetector::~SpeechDetector() = default;

std::span<const float> SpeechDetector::probabilities(std::span<const float> audio) {
    if (audio.empty()) return {};
    if (!whisper_vad_detect_speech_no_reset(context_.get(), audio.data(), static_cast<int>(audio.size()))) {
        fail(TRANSLATABLE("Problem", "speech detection failed"));
    }
    return {whisper_vad_probs(context_.get()), static_cast<std::size_t>(whisper_vad_n_probs(context_.get()))};
}

void SpeechDetector::reset() { whisper_vad_reset_state(context_.get()); }

}  // namespace captionear
