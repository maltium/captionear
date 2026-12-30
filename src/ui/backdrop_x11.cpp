#include "backdrop.hpp"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QPainter>
#include <QWidget>

#include <algorithm>
#include <array>
#include <span>
#include <vector>

// Last, because Xlib defines macros such as None and Bool.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>

namespace {

constexpr int kFrameMs = 33;
constexpr int kStillFrameMs = 150;  // while nothing behind is moving
constexpr int kStillAfter = 15;     // frames without a change
constexpr int kRescanMs = 400;  // how often to look at which windows are there
constexpr int kShrink = 4;      // blur a smaller picture: same look, far less work
constexpr int kRadius = 5;      // in shrunken pixels, per pass
constexpr int kMargin = kShrink * kRadius * 3;  // so the edges blur in what's beyond them
constexpr int kMaxLayers = 6;

struct DisplayCloser {
    void operator()(Display* display) const { XCloseDisplay(display); }
};
struct XFreer {
    void operator()(void* data) const { XFree(data); }
};
struct ImageDestroyer {
    void operator()(XImage* image) const { XDestroyImage(image); }
};

/// Averages each pixel with its neighbours along one direction.
void box_blur(QImage& image, bool horizontal) {
    const int lines = horizontal ? image.height() : image.width();
    const int length = horizontal ? image.width() : image.height();
    const auto stride = horizontal ? std::ptrdiff_t{4} : static_cast<std::ptrdiff_t>(image.bytesPerLine());
    const auto next_line = horizontal ? static_cast<std::ptrdiff_t>(image.bytesPerLine()) : std::ptrdiff_t{4};
    std::vector<std::array<int, 3>> source(static_cast<std::size_t>(length));
    uchar* const bits = image.bits();
    for (int line = 0; line < lines; ++line) {
        uchar* const start = bits + line * next_line;
        for (int i = 0; i < length; ++i) {
            const uchar* pixel = start + i * stride;
            source[static_cast<std::size_t>(i)] = {pixel[0], pixel[1], pixel[2]};
        }
        const auto at = [&](int i) -> const std::array<int, 3>& {
            return source[static_cast<std::size_t>(std::clamp(i, 0, length - 1))];
        };
        std::array<int, 3> sum{};
        for (int i = -kRadius; i <= kRadius; ++i)
            for (std::size_t c = 0; c < 3; ++c) sum[c] += at(i)[c];
        for (int i = 0; i < length; ++i) {
            uchar* pixel = start + i * stride;
            for (std::size_t c = 0; c < 3; ++c) {
                pixel[c] = static_cast<uchar>(sum[c] / (2 * kRadius + 1));
                sum[c] += at(i + kRadius + 1)[c] - at(i - kRadius)[c];
            }
        }
    }
}

}  // namespace

struct Backdrop::Impl {
    std::unique_ptr<Display, DisplayCloser> display;

    /// The composited contents of one window under ours.
    struct Layer {
        Display* display;
        Pixmap pixmap;
        QRect frame;
        bool opaque;
        Layer(Display* d, Pixmap p, QRect f, bool o) : display(d), pixmap(p), frame(f), opaque(o) {}
        Layer(Layer&& other) noexcept
            : display(other.display), pixmap(std::exchange(other.pixmap, 0)), frame(other.frame), opaque(other.opaque) {}
        Layer& operator=(Layer&&) = delete;
        ~Layer() {
            if (pixmap != 0) XFreePixmap(display, pixmap);
        }
    };
    std::vector<Layer> layers;  // top to bottom
    QRect scanned_area;
    QElapsedTimer scanned;

    /// Lists the windows below `own` that reach into the area.
    void scan(Window own, const QRect& area) {
        layers.clear();
        scanned_area = area;
        scanned.start();
        auto* d = display.get();
        const Window root = DefaultRootWindow(d);

        Window unused_root = 0;
        Window parent = 0;
        Window* list = nullptr;
        unsigned count = 0;
        // Window managers may wrap ours in a frame of their own.
        while (XQueryTree(d, own, &unused_root, &parent, &list, &count) != 0) {
            if (list) XFree(list);
            if (parent == root || parent == 0) break;
            own = parent;
        }
        if (XQueryTree(d, root, &unused_root, &parent, &list, &count) == 0 || !list) return;
        const std::unique_ptr<Window, XFreer> owner(list);
        const std::span windows(list, count);  // bottom to top
        const auto ours = std::ranges::find(windows, own);
        if (ours == windows.end()) return;

        for (auto it = std::make_reverse_iterator(ours); it != windows.rend() && layers.size() < kMaxLayers; ++it) {
            XWindowAttributes a;
            if (XGetWindowAttributes(d, *it, &a) == 0 || a.map_state != IsViewable || a.c_class != InputOutput) continue;
            const QRect frame(a.x, a.y, a.width + 2 * a.border_width, a.height + 2 * a.border_width);
            if (!frame.intersects(area)) continue;
            const Pixmap pixmap = XCompositeNameWindowPixmap(d, *it);
            // This fails on the server if the window isn't composited; asking
            // for its size is how we find out.
            Window r = 0;
            int x = 0, y = 0;
            unsigned w = 0, h = 0, border = 0, depth = 0;
            if (XGetGeometry(d, pixmap, &r, &x, &y, &w, &h, &border, &depth) == 0) continue;
            layers.emplace_back(d, pixmap, QRect(frame.topLeft(), QSize(static_cast<int>(w), static_cast<int>(h))),
                                depth == 24);
            if (depth == 24 && frame.contains(area)) break;  // nothing below can show through
        }
    }

    QImage picture(const QRect& area) const {
        QImage result(area.size(), QImage::Format_RGB32);
        result.fill(QColor(40, 42, 48));  // where there is only wallpaper
        QPainter painter(&result);
        bool any = false;
        for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
            const QRect part = layer->frame.intersected(area);
            if (part.isEmpty()) continue;
            const std::unique_ptr<XImage, ImageDestroyer> data(
                XGetImage(display.get(), layer->pixmap, part.x() - layer->frame.x(), part.y() - layer->frame.y(),
                          static_cast<unsigned>(part.width()), static_cast<unsigned>(part.height()), AllPlanes, ZPixmap));
            if (!data || data->bits_per_pixel != 32) continue;
            const QImage view(reinterpret_cast<const uchar*>(data->data), part.width(), part.height(),
                              data->bytes_per_line,
                              layer->opaque ? QImage::Format_RGB32 : QImage::Format_ARGB32_Premultiplied);
            painter.drawImage(part.topLeft() - area.topLeft(), view);
            any = true;
        }
        painter.end();
        return any ? result : QImage();
    }
};

Backdrop::Backdrop(const QWidget& window) : window_(window), impl_(std::make_unique<Impl>()) {
    // In a Wayland session, X11 only knows about some of the windows, so we could
    // end up showing one that isn't really what's behind us.
    if (QGuiApplication::platformName() != QLatin1String("xcb") || qEnvironmentVariableIsSet("WAYLAND_DISPLAY")) return;
    impl_->display.reset(XOpenDisplay(nullptr));
    int event = 0, error = 0, major = 0, minor = 2;
    if (!impl_->display || !XCompositeQueryExtension(impl_->display.get(), &event, &error) ||
        !XCompositeQueryVersion(impl_->display.get(), &major, &minor)) {
        impl_->display.reset();
        return;
    }
    // Windows can close between our listing and reading them. That's expected,
    // but Xlib's own handler would end the program.
    XSetErrorHandler([](Display*, XErrorEvent*) { return 0; });
    timer_.setInterval(kFrameMs);
    connect(&timer_, &QTimer::timeout, this, &Backdrop::refresh);
}

Backdrop::~Backdrop() = default;

void Backdrop::set_area(const QRect& area) {
    if (area == area_ && (area.isEmpty() || timer_.isActive())) return;
    area_ = area;
    if (area.isEmpty() || !impl_->display) {
        timer_.stop();
        image_ = {};
        impl_->layers.clear();
        return;
    }
    timer_.start();
    refresh();
}

void Backdrop::set_covered(const QRect&) {}  // the picture is only drawn where it's needed

void Backdrop::refresh() {
    const QRect wide = area_.adjusted(-kMargin, -kMargin, kMargin, kMargin);
    if (!impl_->scanned.isValid() || impl_->scanned.hasExpired(kRescanMs) || impl_->scanned_area != wide)
        impl_->scan(window_.winId(), wide);

    auto picture = impl_->picture(wide);
    if (!picture.isNull()) {
        picture = picture.scaled(wide.size() / kShrink, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                      .convertToFormat(QImage::Format_RGB32);
        for (int pass = 0; pass < 3; ++pass) {
            box_blur(picture, true);
            box_blur(picture, false);
        }
        constexpr int margin = kMargin / kShrink;
        picture = picture.copy(margin, margin, picture.width() - 2 * margin, picture.height() - 2 * margin);
    }
    if (picture == image_) {  // a still picture needs no repainting
        if (++still_frames_ == kStillAfter) timer_.setInterval(kStillFrameMs);
        return;
    }
    if (still_frames_ >= kStillAfter) timer_.setInterval(kFrameMs);
    still_frames_ = 0;
    image_ = std::move(picture);
    Q_EMIT changed();
}
