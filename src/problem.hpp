#pragma once

#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

/// Marks English text that the user interface translates where it shows it.
/// `context` is where translators find it.
#define TRANSLATABLE(context, text) text

namespace captionear {

/// Something that went wrong, in a form that can still be translated.
struct Problem {
    std::string what;    // English
    std::string detail;  // such as a file name. Takes the place of %1, or else follows in brackets

    /// `translated` is `what` in another language.
    [[nodiscard]] std::string text(std::string translated) const {
        if (detail.empty()) return translated;
        if (const auto place = translated.find("%1"); place != std::string::npos) return translated.replace(place, 2, detail);
        return translated + " (" + detail + ")";
    }
    [[nodiscard]] std::string text() const { return text(what); }
};

/// Use with TRANSLATABLE("Problem", …).
class Failure : public std::runtime_error {
public:
    explicit Failure(const char* what, std::string detail = {}) : Failure(Problem{what, std::move(detail)}) {}

    [[nodiscard]] const Problem& problem() const { return problem_; }

private:
    explicit Failure(Problem problem) : std::runtime_error(problem.text()), problem_(std::move(problem)) {}

    Problem problem_;
};

[[nodiscard]] inline Problem problem_of(const std::exception& error) {
    if (const auto* failure = dynamic_cast<const Failure*>(&error)) return failure->problem();
    return {error.what(), {}};
}

}  // namespace captionear
