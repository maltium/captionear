#include "desktop.hpp"

#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QMenu>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QWindow>

#include <windows.h>

namespace {

constexpr int kShortcutId = 1;
constexpr int kLookForMouseMs = 40;

/// Windows' number for a key, or 0.
UINT to_virtual_key(int key) {
    if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)) return static_cast<UINT>(key);
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24) return static_cast<UINT>(key - Qt::Key_F1 + VK_F1);
    switch (key) {
        case Qt::Key_Space: return VK_SPACE;
        case Qt::Key_Pause: return VK_PAUSE;
        case Qt::Key_ScrollLock: return VK_SCROLL;
        case Qt::Key_Insert: return VK_INSERT;
        case Qt::Key_Home: return VK_HOME;
        case Qt::Key_End: return VK_END;
        case Qt::Key_PageUp: return VK_PRIOR;
        case Qt::Key_PageDown: return VK_NEXT;
        default: break;
    }
    // Where the others are depends on the keyboard layout.
    if (key < Qt::Key_Space || key > Qt::Key_ydiaeresis) return 0;
    const auto found = VkKeyScanW(static_cast<wchar_t>(key));
    return found == -1 ? 0 : LOBYTE(found);
}

UINT to_windows_modifiers(Qt::KeyboardModifiers modifiers) {
    UINT mask = 0;
    if (modifiers & Qt::ShiftModifier) mask |= MOD_SHIFT;
    if (modifiers & Qt::ControlModifier) mask |= MOD_CONTROL;
    if (modifiers & Qt::AltModifier) mask |= MOD_ALT;
    if (modifiers & Qt::MetaModifier) mask |= MOD_WIN;
    return mask;
}

HWND handle_of(const QWidget& window) { return reinterpret_cast<HWND>(window.winId()); }

/// Windows can only let the mouse through a whole window, so switch that as the
/// mouse comes and goes.
class MouseArea : public QTimer {
public:
    explicit MouseArea(const QWidget& window) : QTimer(const_cast<QWidget*>(&window)), window_(window) {
        setInterval(kLookForMouseMs);
        connect(this, &QTimer::timeout, this, &MouseArea::look);
    }

    void set(const QRect& area) {
        area_ = area;
        look();
        if (!isActive()) start();
    }

private:
    void look() {
        const auto* window = window_.windowHandle();
        // While locked, Qt lets the mouse through, and there's nothing to do.
        if (!window || !window_.isVisible() || window->flags().testFlag(Qt::WindowTransparentForInput)) return stop();
        if (QGuiApplication::mouseButtons() != Qt::NoButton) return;  // it's being dragged
        const auto handle = handle_of(window_);
        const auto style = GetWindowLongPtrW(handle, GWL_EXSTYLE);
        const bool here = area_.contains(window_.mapFromGlobal(QCursor::pos()));
        const auto wanted = here ? style & ~LONG_PTR{WS_EX_TRANSPARENT} : style | WS_EX_TRANSPARENT;
        if (wanted != style) SetWindowLongPtrW(handle, GWL_EXSTYLE, wanted);
    }

    const QWidget& window_;
    QRect area_;
};

}  // namespace

struct GlobalShortcut::Impl : QAbstractNativeEventFilter {
    GlobalShortcut& owner;
    bool registered = false;

    explicit Impl(GlobalShortcut& shortcut) : owner(shortcut) { QCoreApplication::instance()->installNativeEventFilter(this); }
    ~Impl() override { release(); }

    void release() {
        if (registered) UnregisterHotKey(nullptr, kShortcutId);
        registered = false;
    }

    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override {
        const auto& event = *static_cast<const MSG*>(message);
        if (event.message != WM_HOTKEY || event.hwnd != nullptr || event.wParam != kShortcutId) return false;
        // Later: a receiver may change the shortcut.
        QMetaObject::invokeMethod(&owner, &GlobalShortcut::pressed, Qt::QueuedConnection);
        return true;
    }
};

GlobalShortcut::GlobalShortcut(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>(*this)) {}

GlobalShortcut::~GlobalShortcut() = default;

QString GlobalShortcut::set(const QKeySequence& shortcut) {
    impl_->release();
    if (shortcut.isEmpty()) return {};
    const auto combination = shortcut[0];
    const auto key = to_virtual_key(combination.key());
    if (key == 0) return tr("%1 can't be used as a shortcut.").arg(shortcut.toString(QKeySequence::NativeText));
    // Holding the keys down should count once, not repeat.
    const auto modifiers = to_windows_modifiers(combination.keyboardModifiers()) | MOD_NOREPEAT;
    impl_->registered = RegisterHotKey(nullptr, kShortcutId, modifiers, key) != 0;
    return impl_->registered ? QString() : tr("%1 is already used by another program.").arg(shortcut.toString(QKeySequence::NativeText));
}

/// Windows already does that with windows that have no button on the taskbar.
void show_on_all_workspaces(const QWidget&) {}

void catch_mouse_only_in(const QWidget& window, const QRect& area) {
    static QPointer<MouseArea> mouse;  // there is only one window that needs this
    if (!mouse || mouse->parent() != &window) mouse = new MouseArea(window);
    mouse->set(area);
}

bool is_composited() { return true; }

void let_others_come_forward() { AllowSetForegroundWindow(ASFW_ANY); }

void close_when_clicked_elsewhere(QMenu& menu) {
    auto* timer = new QTimer(&menu);
    timer->setInterval(kLookForMouseMs);
    QObject::connect(&menu, &QMenu::aboutToShow, timer, [timer] {
        for (const int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_ESCAPE}) (void)GetAsyncKeyState(key);  // forget older presses
        timer->start();
    });
    QObject::connect(&menu, &QMenu::aboutToHide, timer, &QTimer::stop);
    QObject::connect(timer, &QTimer::timeout, &menu, [&menu] {
        const auto pressed = [](int key) { return GetAsyncKeyState(key) != 0; };  // now, or since we last looked
        const bool clicked = pressed(VK_LBUTTON) | pressed(VK_RBUTTON) | pressed(VK_MBUTTON);
        if (pressed(VK_ESCAPE)) {
            menu.close();
            return;
        }
        if (!clicked) return;
        POINT mouse{};
        GetCursorPos(&mouse);
        DWORD process = 0;
        GetWindowThreadProcessId(WindowFromPoint(mouse), &process);
        if (process != GetCurrentProcessId()) menu.close();
    });
}
