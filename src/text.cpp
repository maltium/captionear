#include "text.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <utility>
#include <vector>

namespace captionear {
namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

bool is_word_byte(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte >= 0x80 || (c >= '0' && c <= '9') || (lower(c) >= 'a' && lower(c) <= 'z');
}

bool is_continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U; }

std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> result;
    std::string word;
    for (const char c : text) {
        if (is_word_byte(c) || c == '\'') {
            word += lower(c);
        } else if (!word.empty()) {
            result.push_back(std::exchange(word, {}));
        }
    }
    if (!word.empty()) result.push_back(std::move(word));
    return result;
}

bool is_loop(const std::vector<std::string>& list) {
    // The same three words in a row making up most of a long line.
    if (list.size() < 12) return false;
    std::map<std::string, std::size_t> counts;
    std::size_t most = 0;
    for (std::size_t i = 0; i + 2 < list.size(); ++i) {
        most = std::max(most, ++counts[list[i] + ' ' + list[i + 1] + ' ' + list[i + 2]]);
    }
    return most * 3 * 2 > list.size() && most >= 4;
}

/// Subtitle credits, which nobody says aloud but Whisper learned from. Only
/// ASCII is case-folded, so the Russian ones leave off the first letter.
bool is_credit(std::string_view text) {
    static constexpr std::array<std::string_view, 17> credits{
        "amara.org", "sous-titrage soci", "sous-titres r", "sous-titrage st", "untertitel im auftrag",
        "untertitelung des zdf", "untertitelung. br", "subtítulos realizados por", "subtítulos por la comunidad",
        "legendas pela comunidade", "sottotitoli creati dalla", "sottotitoli e revisione", "убтитры сделал",
        "убтитры создавал", "едактор субтитров", "字幕由", "ترجمة نانسي",
    };
    std::string folded(text);
    std::ranges::transform(folded, folded.begin(), lower);
    return folded.size() < 160 && std::ranges::any_of(credits, [&](std::string_view credit) {
        return folded.find(credit) != std::string::npos;
    });
}

}  // namespace

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
    while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
    return text;
}

bool equals_ignoring_case(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, {}, lower, lower);
}

std::size_t stable_prefix(std::string_view before, std::string_view now) {
    const auto mismatch = std::ranges::mismatch(before, now);
    auto length = static_cast<std::size_t>(mismatch.in2 - now.begin());
    if (length == now.size() && length == before.size()) return length;
    // Back up to the start of the word that differs. Text without spaces,
    // such as Japanese, only needs to back up to a whole character.
    const auto space = now.substr(0, length).rfind(' ');
    if (space != std::string_view::npos) return space;
    while (length > 0 && length < now.size() && is_continuation(now[length])) --length;
    const bool ascii_word = length > 0 && static_cast<unsigned char>(now[length - 1]) < 0x80;
    return ascii_word ? 0 : length;
}

bool looks_invented(std::string_view text, const Confidence& confidence) {
    if (std::ranges::none_of(text, is_word_byte)) return true;
    const auto list = words(text);
    if (is_loop(list)) return true;
    if (confidence.avg_logprob < -1.0F) return true;
    if (confidence.no_speech > 0.6F && confidence.avg_logprob < -0.5F) return true;

    // People do say these, so only drop them when Whisper itself has doubts.
    static constexpr std::array<std::string_view, 9> stock{
        "thank you", "thanks for watching", "thank you for watching", "thank you very much",
        "please subscribe", "you", "bye", "ご視聴ありがとうございました", "시청해주셔서 감사합니다",
    };
    std::string joined;
    for (const auto& word : list) joined += (joined.empty() ? "" : " ") + word;
    if (is_credit(text)) return true;
    const bool doubtful = confidence.no_speech > 0.3F || confidence.avg_logprob < -0.6F;
    return doubtful && std::ranges::find(stock, joined) != stock.end();
}

std::string_view tail(std::string_view text, std::size_t max_chars) {
    std::size_t start = text.size();
    for (std::size_t chars = 0; start > 0 && chars < max_chars; ++chars) {
        --start;
        while (start > 0 && is_continuation(text[start])) --start;
    }
    return text.substr(start);
}

}  // namespace captionear
