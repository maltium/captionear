#pragma once

#include <QKeySequence>
#include <QObject>
#include <QRect>
#include <QString>

#include <memory>

class QMenu;
class QWidget;

/// A keyboard shortcut that works whichever window is active. On Linux, only
/// with X11.
class GlobalShortcut : public QObject {
    Q_OBJECT
public:
    explicit GlobalShortcut(QObject* parent = nullptr);
    ~GlobalShortcut() override;

    /// Replaces the current shortcut; an empty one just removes it. Returns
    /// why it couldn't be set, or an empty string if it worked.
    [[nodiscard]] QString set(const QKeySequence& shortcut);

Q_SIGNALS:
    void pressed();

private:
    struct Impl;
    void read_events();
    std::unique_ptr<Impl> impl_;
};

/// Puts a window on every workspace. Call just before it is shown.
void show_on_all_workspaces(const QWidget& window);

/// Lets the mouse through to whatever is behind, except inside `area`. Until
/// Qt::WindowTransparentForInput changes, which starts over.
void catch_mouse_only_in(const QWidget& window, const QRect& area);

/// Whether windows can be see-through.
[[nodiscard]] bool is_composited();

/// Lets the copy of the program that is already running bring its windows to the
/// front, now that the user has started it again.
void let_others_come_forward();

/// Closes this menu on a click in another program too, or on Escape. Our window
/// is never the active one, and then Windows doesn't tell us about those.
void close_when_clicked_elsewhere(QMenu& menu);
