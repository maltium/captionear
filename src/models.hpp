#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace captionear {

/// A model file as published. Links name an exact revision, so the size and
/// checksum always belong to what they lead to.
struct ModelFile {
    std::string_view name;
    std::string_view url;
    std::uint64_t size;
    std::string_view sha256;

    /// Where it is, if it's there in full; otherwise where it belongs.
    [[nodiscard]] std::filesystem::path path() const;
    [[nodiscard]] bool installed() const;
};

/// Best is OpenAI's large-v3-turbo. The others make more mistakes, but can keep
/// up on a PC without a graphics card.
enum class SpeechModel { best, small, base };

/// Best is the more natural of the two. Light needs about a third of the memory
/// and half the time, but tends to take figures of speech literally.
enum class TranslationModel { best, light };

/// What has to be there for speech recognition, and for translation. The model
/// itself comes last; before it is what all speech recognition needs.
[[nodiscard]] std::span<const ModelFile> speech_models(SpeechModel model);
[[nodiscard]] std::span<const ModelFile> translation_models(TranslationModel model);
[[nodiscard]] bool installed(std::span<const ModelFile> files);

/// The wanted one, or else the best that is installed.
[[nodiscard]] SpeechModel usable(SpeechModel wanted);
[[nodiscard]] TranslationModel usable(TranslationModel wanted);

/// Gives the app its own folder for the GPU code that the driver prepares. The
/// shared one of NVIDIA's driver can be full, and then every start is slow.
/// Call it first thing in main().
void use_own_gpu_cache();

/// Throws a Failure if the graphics card has no room for a model file and what
/// it needs to work. Call before loading one: whisper.cpp ends the whole program
/// when it runs out. Does nothing without a graphics card.
void require_gpu_memory(const std::filesystem::path& model, std::uint64_t to_work);

/// False if the models have to run on the processor.
[[nodiscard]] bool has_gpu();

/// The graphics card the models will run on. Empty without one.
[[nodiscard]] std::string gpu_name();

/// Memory of the graphics card the models will run on, in bytes. 0 without one.
[[nodiscard]] std::uint64_t gpu_memory();

/// Where downloads go: $CAPTIONEAR_MODELS, or else the user's data folder.
[[nodiscard]] std::filesystem::path model_folder();

struct Models {
    std::filesystem::path whisper;
    std::filesystem::path speech_detection;
    std::filesystem::path translation;
    bool use_gpu = true;

    bool operator==(const Models&) const = default;

    [[nodiscard]] static Models defaults(SpeechModel speech, TranslationModel translation);
};

}  // namespace captionear
