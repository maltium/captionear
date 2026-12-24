#pragma once

#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>

namespace captionear {

/// Translates sentences on the GPU. Use from one thread.
class TranslationEngine {
public:
    /// Throws std::runtime_error if the model can't be loaded.
    explicit TranslationEngine(const std::filesystem::path& model, bool use_gpu = true);
    ~TranslationEngine();
    TranslationEngine(const TranslationEngine&) = delete;
    TranslationEngine& operator=(const TranslationEngine&) = delete;

    /// `into` is a language's name in English, such as "Italian".
    /// `context` is what was said just before, which settles things like "he"
    /// or "she" in languages that leave them out. Empty if stopped part-way.
    [[nodiscard]] std::string translate(const std::string& text, std::string_view into, const std::string& context,
                                        std::stop_token stop);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace captionear
