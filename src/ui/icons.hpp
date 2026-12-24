#pragma once

#include <QIcon>

namespace icons {

/// In colour, for windows and the app itself.
[[nodiscard]] QIcon app();

/// In one colour, dimmed while off. Once install() has put them in place the
/// desktop tints them to suit its panel; until then they're light grey.
[[nodiscard]] QIcon tray(bool on);

/// Copies the icons to the user's icon folder, where the desktop looks for
/// them. True if that changed anything, so that the desktop may need a few
/// seconds to notice.
bool install();

}  // namespace icons
