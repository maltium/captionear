#pragma once

#include <QImage>
#include <QObject>
#include <QRect>
#include <QTimer>

#include <memory>

class QWidget;

/// A live, blurred picture of whatever is behind a window, for a frosted glass
/// look. Works on any X11 desktop with compositing, not just one that offers
/// blur itself. Pictures only ever exist in memory, and only of the strip that is
/// asked for. On Windows, the system draws it itself. Elsewhere there is simply
/// no glass.
class Backdrop : public QObject {
    Q_OBJECT
public:
    /// Of the corners of the glass.
#ifdef Q_OS_WIN
    static constexpr int kRadius = 8;  // what Windows 11 rounds to
#else
    static constexpr int kRadius = 14;
#endif

    explicit Backdrop(const QWidget& window);
    ~Backdrop() override;

    /// Follows this part of the screen. An empty area stops all work.
    void set_area(const QRect& area);
    /// While the area is still growing: how much of it there is to see so far.
    void set_covered(const QRect& part);

    /// Covers the area exactly, at reduced size. Null if unavailable.
    [[nodiscard]] const QImage& image() const { return image_; }
    /// True if the glass is already there, behind the window, so that only what
    /// goes on top of it has to be drawn.
    [[nodiscard]] bool drawn_by_system() const { return drawn_by_system_; }

Q_SIGNALS:
    void changed();

private:
    struct Impl;
    void refresh();

    const QWidget& window_;
    std::unique_ptr<Impl> impl_;
    QRect area_;
    QImage image_;
    QTimer timer_;
    int still_frames_ = 0;
    bool drawn_by_system_ = false;
};
