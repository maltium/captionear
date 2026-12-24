#pragma once

#include "text.hpp"

#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

struct whisper_context;
struct whisper_vad_context;

namespace captionear {

struct Transcript {
    std::string text;
    std::string language;
    Confidence confidence;
};

enum class Quality { draft, final };

struct SpokenLanguage {
    std::string code;      // such as "en"; empty if unknown
    bool certain = false;  // chosen by the user, rather than what we last heard
};

/// Turns speech into text on the GPU. Use from one thread.
class WhisperEngine {
public:
    /// Throws std::runtime_error if the model can't be loaded.
    explicit WhisperEngine(const std::filesystem::path& model, bool use_gpu = true);
    ~WhisperEngine();
    WhisperEngine(const WhisperEngine&) = delete;
    WhisperEngine& operator=(const WhisperEngine&) = delete;

    /// Detects the language unless it's certain. Returns an empty transcript
    /// if stopped part-way, or for a draft too short to tell the language.
    [[nodiscard]] Transcript transcribe(std::span<const float> audio, const SpokenLanguage& language, Quality quality,
                                        std::stop_token stop);

    [[nodiscard]] static bool knows_language(const std::string& code);

private:
    [[nodiscard]] std::string detect(std::span<const float> audio, const std::string& likely, Quality quality);

    struct Deleter {
        void operator()(whisper_context* context) const;
    };
    std::unique_ptr<whisper_context, Deleter> context_;
    std::vector<float> padded_;
    int window_ = 0;  // of audio looked at, in steps of 20 ms; 0: all 30 s
};

/// Says how speech-like each 32 ms frame is, remembering what came before.
class SpeechDetector {
public:
    explicit SpeechDetector(const std::filesystem::path& model);
    ~SpeechDetector();
    SpeechDetector(const SpeechDetector&) = delete;
    SpeechDetector& operator=(const SpeechDetector&) = delete;

    /// One probability per Segmenter::kFrame samples; valid until the next call.
    [[nodiscard]] std::span<const float> probabilities(std::span<const float> audio);
    void reset();

private:
    struct Deleter {
        void operator()(whisper_vad_context* context) const;
    };
    std::unique_ptr<whisper_vad_context, Deleter> context_;
};

}  // namespace captionear
