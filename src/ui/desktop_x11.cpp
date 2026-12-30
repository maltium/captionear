#include "desktop.hpp"

#include <QGuiApplication>
#include <QSocketNotifier>
#include <QWidget>

#include <array>

// Last, because Xlib defines macros such as None and Bool.
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/shapeconst.h>
#include <X11/keysym.h>

namespace {

struct DisplayCloser {
    void operator()(Display* display) const { XCloseDisplay(display); }
};
using DisplayPtr = std::unique_ptr<Display, DisplayCloser>;

bool on_x11() { return QGuiApplication::platformName() == QLatin1String("xcb"); }

KeySym to_keysym(int key) {
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return static_cast<KeySym>(key - Qt::Key_A + XK_a);
    if (key >= Qt::Key_F1 && key <= Qt::Key_F35) return static_cast<KeySym>(key - Qt::Key_F1 + XK_F1);
    // Printable Latin-1 characters have the same number in Qt and X11.
    if (key >= Qt::Key_Space && key <= Qt::Key_ydiaeresis) return static_cast<KeySym>(key);
    switch (key) {
        case Qt::Key_Pause: return XK_Pause;
        case Qt::Key_ScrollLock: return XK_Scroll_Lock;
        case Qt::Key_Insert: return XK_Insert;
        case Qt::Key_Home: return XK_Home;
        case Qt::Key_End: return XK_End;
        case Qt::Key_PageUp: return XK_Page_Up;
        case Qt::Key_PageDown: return XK_Page_Down;
        default: return NoSymbol;
    }
}

unsigned to_x11_modifiers(Qt::KeyboardModifiers modifiers) {
    unsigned mask = 0;
    if (modifiers & Qt::ShiftModifier) mask |= ShiftMask;
    if (modifiers & Qt::ControlModifier) mask |= ControlMask;
    if (modifiers & Qt::AltModifier) mask |= Mod1Mask;
    if (modifiers & Qt::MetaModifier) mask |= Mod4Mask;
    return mask;
}

// Caps Lock and Num Lock count as modifiers, so grab every combination.
constexpr std::array<unsigned, 4> kLocks{0U, LockMask, Mod2Mask, LockMask | Mod2Mask};

bool grab_failed = false;

}  // namespace

struct GlobalShortcut::Impl {
    DisplayPtr display;
    std::unique_ptr<QSocketNotifier> notifier;
    int keycode = 0;
    unsigned modifiers = 0;
    bool held = false;

    void release() {
        if (keycode == 0) return;
        for (const auto lock : kLocks) XUngrabKey(display.get(), keycode, modifiers | lock, DefaultRootWindow(display.get()));
        XSync(display.get(), False);
        keycode = 0;
        held = false;
    }
};

GlobalShortcut::GlobalShortcut(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>()) {
    if (!on_x11()) return;
    impl_->display.reset(XOpenDisplay(nullptr));
    if (!impl_->display) return;
    // Holding the keys down should count once, not repeat.
    XkbSetDetectableAutoRepeat(impl_->display.get(), True, nullptr);
    impl_->notifier = std::make_unique<QSocketNotifier>(ConnectionNumber(impl_->display.get()), QSocketNotifier::Read);
    connect(impl_->notifier.get(), &QSocketNotifier::activated, this, &GlobalShortcut::read_events);
}

GlobalShortcut::~GlobalShortcut() { impl_->notifier.reset(); }

QString GlobalShortcut::set(const QKeySequence& shortcut) {
    auto* display = impl_->display.get();
    if (!display) return tr("Global shortcuts only work on X11.");
    impl_->release();
    if (shortcut.isEmpty()) return {};

    const auto combination = shortcut[0];
    // Cinnamon and GNOME keep these for themselves without telling us, so
    // grabbing one appears to work but the key press never arrives.
    if (combination.keyboardModifiers() & Qt::MetaModifier)
        return tr("Your desktop handles Super shortcuts itself. To use one, add a custom shortcut in its Keyboard "
                  "settings that runs: %1 --toggle")
            .arg(QCoreApplication::applicationFilePath());
    const auto symbol = to_keysym(combination.key());
    const int keycode = symbol == NoSymbol ? 0 : XKeysymToKeycode(display, symbol);
    if (keycode == 0) return tr("%1 can't be used as a shortcut.").arg(shortcut.toString(QKeySequence::NativeText));
    const auto modifiers = to_x11_modifiers(combination.keyboardModifiers());

    XSync(display, False);
    grab_failed = false;
    auto* previous = XSetErrorHandler([](Display*, XErrorEvent*) {
        grab_failed = true;
        return 0;
    });
    for (const auto lock : kLocks)
        XGrabKey(display, keycode, modifiers | lock, DefaultRootWindow(display), False, GrabModeAsync, GrabModeAsync);
    XSync(display, False);
    XSetErrorHandler(previous);

    impl_->keycode = keycode;
    impl_->modifiers = modifiers;
    if (!grab_failed) return {};
    impl_->release();
    return tr("%1 is already used by another program.").arg(shortcut.toString(QKeySequence::NativeText));
}

void GlobalShortcut::read_events() {
    auto* display = impl_->display.get();
    int presses = 0;
    while (XPending(display) > 0) {
        XEvent event;
        XNextEvent(display, &event);
        if (event.type == KeyPress && !std::exchange(impl_->held, true)) ++presses;
        if (event.type == KeyRelease) impl_->held = false;
    }
    // After the loop: a receiver may change the shortcut.
    for (; presses > 0; --presses) Q_EMIT pressed();
}

void show_on_all_workspaces(const QWidget& window) {
    if (!on_x11()) return;
    const auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!x11) return;
    // Qt's own connection, so this arrives after it has created the window.
    auto* display = x11->display();
    const unsigned long all = 0xFFFFFFFF;
    XChangeProperty(display, window.winId(), XInternAtom(display, "_NET_WM_DESKTOP", False), XA_CARDINAL, 32,
                    PropModeReplace, reinterpret_cast<const unsigned char*>(&all), 1);
    XFlush(display);
}

void catch_mouse_only_in(const QWidget& window, const QRect& area) {
    if (!on_x11()) return;
    const auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!x11) return;
    const auto scale = window.devicePixelRatio();  // X11 counts real pixels
    const QRect real = QRectF(area.topLeft() * scale, QSizeF(area.size()) * scale).toAlignedRect();
    XRectangle rectangle{static_cast<short>(real.x()), static_cast<short>(real.y()),
                         static_cast<unsigned short>(real.width()), static_cast<unsigned short>(real.height())};
    const auto region = XFixesCreateRegion(x11->display(), &rectangle, 1);
    XFixesSetWindowShapeRegion(x11->display(), window.winId(), ShapeInput, 0, 0, region);
    XFixesDestroyRegion(x11->display(), region);
    XFlush(x11->display());
}

bool is_composited() {
    if (!on_x11()) return true;
    const auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!x11) return true;
    const auto name = QByteArray("_NET_WM_CM_S") + QByteArray::number(DefaultScreen(x11->display()));
    return XGetSelectionOwner(x11->display(), XInternAtom(x11->display(), name.constData(), False)) != 0;
}

void let_others_come_forward() {}

/// An open menu gets all clicks and keys here.
void close_when_clicked_elsewhere(QMenu&) {}
