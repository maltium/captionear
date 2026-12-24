#pragma once

#include "problem.hpp"

#include <QString>

namespace translations {

/// Shows the app in the system's language if there is a translation, otherwise
/// in English. Call before any text is made.
void install();

[[nodiscard]] QString text(const captionear::Problem& problem);

}  // namespace translations
