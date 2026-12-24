#pragma once

#include <QString>

/// Starting on login, through the desktop's own autostart folder. The file
/// there is the only record, so the desktop's Startup Applications settings
/// and our menu always agree.
namespace autostart {

[[nodiscard]] bool enabled();

/// Returns why it couldn't be changed, or an empty string if it worked.
[[nodiscard]] QString set_enabled(bool enabled);

/// If enabled, points it at this copy of the program, in case it has moved.
void refresh();

}  // namespace autostart
