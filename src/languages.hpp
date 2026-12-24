#pragma once

#include "problem.hpp"

#include <array>
#include <optional>
#include <string_view>

namespace captionear {

struct Language {
    std::string_view code;  // as speech recognition reports it
    std::string_view name;  // in English, as the translation models know it
};

/// What the menus offer, both to listen for and to translate into. The models
/// know more, but these are the ones they are good at. Sorted by name.
inline constexpr std::array kLanguages{
    Language{"ar", TRANSLATABLE("Language", "Arabic")},
    Language{"zh", TRANSLATABLE("Language", "Chinese")},
    Language{"cs", TRANSLATABLE("Language", "Czech")},
    Language{"nl", TRANSLATABLE("Language", "Dutch")},
    Language{"en", TRANSLATABLE("Language", "English")},
    Language{"fr", TRANSLATABLE("Language", "French")},
    Language{"de", TRANSLATABLE("Language", "German")},
    Language{"el", TRANSLATABLE("Language", "Greek")},
    Language{"he", TRANSLATABLE("Language", "Hebrew")},
    Language{"hi", TRANSLATABLE("Language", "Hindi")},
    Language{"hu", TRANSLATABLE("Language", "Hungarian")},
    Language{"id", TRANSLATABLE("Language", "Indonesian")},
    Language{"it", TRANSLATABLE("Language", "Italian")},
    Language{"ja", TRANSLATABLE("Language", "Japanese")},
    Language{"ko", TRANSLATABLE("Language", "Korean")},
    Language{"no", TRANSLATABLE("Language", "Norwegian")},
    Language{"pl", TRANSLATABLE("Language", "Polish")},
    Language{"pt", TRANSLATABLE("Language", "Portuguese")},
    Language{"ro", TRANSLATABLE("Language", "Romanian")},
    Language{"ru", TRANSLATABLE("Language", "Russian")},
    Language{"es", TRANSLATABLE("Language", "Spanish")},
    Language{"sv", TRANSLATABLE("Language", "Swedish")},
    Language{"th", TRANSLATABLE("Language", "Thai")},
    Language{"tr", TRANSLATABLE("Language", "Turkish")},
    Language{"uk", TRANSLATABLE("Language", "Ukrainian")},
    Language{"vi", TRANSLATABLE("Language", "Vietnamese")},
};

/// The English name for a code, or nothing if it isn't one of kLanguages.
[[nodiscard]] constexpr std::optional<std::string_view> language_name(std::string_view code) {
    for (const auto& language : kLanguages)
        if (language.code == code) return language.name;
    return std::nullopt;
}

}  // namespace captionear
