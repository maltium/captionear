#pragma once

#include <QImage>
#include <QObject>
#include <QRect>
#include <QTimer>

#include <memory>

class QWidget;

/// A live, blurred picture of whatever is behind a window, for a frosted glass
/// look. Works on any X11 desktop with compositing, not just one that offers
/// blur itself. Elsewhere there is simply no picture. Pictures only ever exist
/// in memory, and only of the strip that is asked for.
class Backdrop : public QObject {
    Q_OBJECT
public:
    explicit Backdrop(const QWidget& window);
    ~Backdrop() override;

    /// Follows this part of the screen. An empty area stops all work.
    void set_area(const QRect& area);

    /// Covers the area exactly, at reduced size. Null if unavailable.
    [[nodiscard]] const QImage& image() const { return image_; }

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
};
