#pragma once

#include <QIcon>

#include <functional>
#include <initializer_list>

namespace icons {

/// From the files that are part of the program, one for each size.
[[nodiscard]] QIcon bundled(const QString& name, std::initializer_list<int> sizes);

/// In colour, for windows and the app itself.
[[nodiscard]] QIcon app();

/// In one colour, dimmed while off. Once install() has put them in place the
/// desktop tints them to suit its panel; until then they're light grey. Windows
/// doesn't tint them, so there they come in the colour that suits its taskbar.
[[nodiscard]] QIcon tray(bool on);

/// Copies the icons to the user's icon folder, where the desktop looks for
/// them. True if that changed anything, so that the desktop may need a few
/// seconds to notice. Does nothing on Windows, which has no such folder.
bool install();

/// Calls `then` whenever tray() would give another icon than before. Only on Windows.
void when_taskbar_changes(QObject* context, std::function<void()> then);

}  // namespace icons
