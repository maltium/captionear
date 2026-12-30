#include "models.hpp"

#include "problem.hpp"

#include <ggml-backend.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace captionear {
namespace {

constexpr ModelFile kSpeechDetection{
    "ggml-silero-v5.1.2.bin",
    "https://huggingface.co/ggml-org/whisper-vad/resolve/9ffd54a1e1ee413ddf265af9913beaf518d1639b/"
    "ggml-silero-v5.1.2.bin",
    885'098, "29940d98d42b91fbd05ce489f3ecf7c72f0a42f027e4875919a28fb4c04ea2cf"};
constexpr std::array kBestSpeech{
    kSpeechDetection,
    ModelFile{"ggml-large-v3-turbo.bin",
              "https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/"
              "ggml-large-v3-turbo.bin",
              1'624'555'275, "1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69"},
};
constexpr std::array kSmallSpeech{
    kSpeechDetection,
    ModelFile{"ggml-small.bin",
              "https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/"
              "ggml-small.bin",
              487'601'967, "1be3a9b2063867b937e64e2ec7483364a79917e157fa98c5d94b5c1fffea987b"},
};
constexpr std::array kBaseSpeech{
    kSpeechDetection,
    ModelFile{"ggml-base.bin",
              "https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/"
              "ggml-base.bin",
              147'951'465, "60ed5bc3dd14eea856493d334349b405782ddcaf0028d4b5df4088345fba2efe"},
};
constexpr std::array kBestTranslation{
    ModelFile{"Hy-MT3-7B-Q4_K_M.gguf",
              "https://huggingface.co/tencent/Hy-MT3-7B-GGUF/resolve/4447cb3fa166b0a9b7219fe942a7fa979ac46423/"
              "Hy-MT3-7B-Q4_K_M.gguf",
              5'145'531'232, "e08a5098918c6615e1a84fbe714637237bfdc832e17761bdde4bb65878eb17c9"},
};
constexpr std::array kLightTranslation{
    ModelFile{"Hy-MT3-1.8B-Q4_K_M.gguf",
              "https://huggingface.co/tencent/Hy-MT3-1.8B-GGUF/resolve/02969629feae5b30a9c084179517a5de188f8862/"
              "Hy-MT3-1.8B-Q4_K_M.gguf",
              1'348'432'160, "bae6e591103654ff43ef0de7d1492f6e6df1f955505f6bb2cc52e86fc399a942"},
};

const char* setting(const char* name) {
    const char* value = std::getenv(name);
    return value && *value ? value : nullptr;
}

bool complete(const std::filesystem::path& path, std::uint64_t size) {
    std::error_code error;
    return std::filesystem::file_size(path, error) == size && !error;
}

}  // namespace

std::filesystem::path model_folder() {
    if (const char* folder = setting("CAPTIONEAR_MODELS")) return folder;
#ifdef _WIN32
    const char* local = setting("LOCALAPPDATA");
    return std::filesystem::path(local ? local : ".") / "captionear" / "models";
#else
    if (const char* data = setting("XDG_DATA_HOME")) return std::filesystem::path(data) / "captionear" / "models";
    const char* home = setting("HOME");
    return std::filesystem::path(home ? home : ".") / ".local/share/captionear/models";
#endif
}

std::filesystem::path ModelFile::path() const {
    const auto usual = model_folder() / name;
    if (complete(usual, size) || setting("CAPTIONEAR_MODELS")) return usual;
#ifdef CAPTIONEAR_MODEL_DIR
    // Running from a source folder that has its own copies.
    const auto source = std::filesystem::path(CAPTIONEAR_MODEL_DIR) / name;
    if (complete(source, size)) return source;
#endif
    return usual;
}

bool ModelFile::installed() const { return complete(path(), size); }

std::span<const ModelFile> speech_models(SpeechModel model) {
    switch (model) {
        case SpeechModel::small: return kSmallSpeech;
        case SpeechModel::base: return kBaseSpeech;
        case SpeechModel::best: break;
    }
    return kBestSpeech;
}
std::span<const ModelFile> translation_models(TranslationModel model) {
    if (model == TranslationModel::light) return kLightTranslation;
    return kBestTranslation;
}
bool installed(std::span<const ModelFile> files) { return std::ranges::all_of(files, &ModelFile::installed); }

SpeechModel usable(SpeechModel wanted) {
    if (installed(speech_models(wanted))) return wanted;
    for (const auto other : {SpeechModel::best, SpeechModel::small, SpeechModel::base})
        if (installed(speech_models(other))) return other;
    return wanted;
}

TranslationModel usable(TranslationModel wanted) {
    const auto other = wanted == TranslationModel::best ? TranslationModel::light : TranslationModel::best;
    return !installed(translation_models(wanted)) && installed(translation_models(other)) ? other : wanted;
}

void use_own_gpu_cache() {
#ifndef _WIN32  // there, the driver has no setting for it
    const char* cache = setting("XDG_CACHE_HOME");
    const char* home = setting("HOME");
    if (!cache && !home) return;
    const auto folder = (cache ? std::filesystem::path(cache) : std::filesystem::path(home) / ".cache") / "captionear" / "gpu";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (!error) setenv("__GL_SHADER_DISK_CACHE_PATH", folder.c_str(), 0);  // 0: keep the user's own choice
#endif
}

bool has_gpu() {
    static const bool found = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU) != nullptr ||
                              ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_IGPU) != nullptr;
    return found;
}

void require_gpu_memory(const std::filesystem::path& model, std::uint64_t to_work) {
    auto* device = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
    if (!device) device = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_IGPU);
    std::error_code missing;
    const auto size = std::filesystem::file_size(model, missing);
    if (!device || missing) return;  // loading it will say what's wrong

    // Not every driver knows how much is free, so see if we can have it.
    struct Free {
        void operator()(ggml_backend_buffer_t buffer) const { ggml_backend_buffer_free(buffer); }
    };
    std::vector<std::unique_ptr<ggml_backend_buffer, Free>> taken;
    const std::uint64_t needed = size + to_work;
    constexpr std::uint64_t kPiece = 512ULL << 20;  // drivers limit how much one can be
    for (std::uint64_t have = 0; have < needed; have += kPiece) {
        const auto piece = static_cast<std::size_t>(std::min(kPiece, needed - have));
        taken.emplace_back(ggml_backend_buft_alloc_buffer(ggml_backend_dev_buffer_type(device), piece));
        if (taken.back()) continue;
        const auto tenths = (needed + 99'999'999) / 100'000'000;
        throw Failure(TRANSLATABLE("Problem", "the graphics card's memory is full (this needs %1 free). Close other programs that "
                                              "use it, or choose a smaller model"),
                      std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " GB");
    }
}

std::string gpu_name() {
    auto* device = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
    return device ? ggml_backend_dev_description(device) : "";
}

std::uint64_t gpu_memory() {
    auto* device = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
    if (!device) return 0;
    std::size_t free = 0;
    std::size_t total = 0;
    ggml_backend_dev_memory(device, &free, &total);
    return total;
}

Models Models::defaults(SpeechModel speech, TranslationModel translation) {
    return {speech_models(speech).back().path(), kSpeechDetection.path(), translation_models(translation).front().path(), true};
}

}  // namespace captionear
