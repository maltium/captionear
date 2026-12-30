#include "backdrop.hpp"

#include <QWidget>

#include <windows.h>

#include <dwmapi.h>

#include <cmath>

/// Windows can blur what is behind a window by itself, but only behind all of it,
/// and ours is larger than its box. So a second window goes right underneath, as
/// large as the box and with nothing in it but the blur.
namespace {

constexpr int kCheckMs = 500;  // whether it's still right underneath

/// SetWindowCompositionAttribute has never been documented, but it's what gives
/// the blur since Windows 10. The documented way only works in the active window.
struct AccentPolicy {
    int state;
    DWORD flags;
    DWORD colour;  // ABGR
    DWORD animation;
};
struct CompositionAttribute {
    DWORD attribute;
    void* data;
    SIZE_T size;
};
constexpr int kAccentBlur = 3;
constexpr DWORD kAccentAttribute = 19;
using SetCompositionAttribute = BOOL(WINAPI*)(HWND, CompositionAttribute*);

/// Windows' "Transparency effects" setting. Without them we'd get a flat colour.
bool transparency_wanted() {
    DWORD wanted = 1;
    DWORD bytes = sizeof(wanted);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"EnableTransparency",
                 RRF_RT_REG_DWORD, nullptr, &wanted, &bytes);
    return wanted != 0;
}

HWND make_window(bool& rounds_corners) {
    static const auto set_attribute = reinterpret_cast<SetCompositionAttribute>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute")));
    if (!set_attribute) return nullptr;
    constexpr auto* name = L"CaptionearBackdrop";
    static const ATOM registered = [] {
        WNDCLASSW type{};
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = name;
        return RegisterClassW(&type);
    }();
    if (registered == 0) return nullptr;
    const auto window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, name, L"", WS_POPUP,
                                        0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    AccentPolicy policy{kAccentBlur, 0, 0, 0};
    CompositionAttribute attribute{kAccentAttribute, &policy, sizeof(policy)};
    if (window && !set_attribute(window, &attribute)) {
        DestroyWindow(window);
        return nullptr;
    }
    // The blur ignores a window's shape on Windows 11, which rounds corners by
    // itself if asked. Windows 10 doesn't know this, and there the shape counts.
    if (window) {
        const DWORD corners = DWMWCP_ROUND;
        const COLORREF border = DWMWA_COLOR_NONE;
        rounds_corners = SUCCEEDED(DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners)));
        DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border, sizeof(border));
    }
    return window;
}

}  // namespace

struct Backdrop::Impl {
    HWND window = nullptr;
    SIZE shaped{};
    bool rounds_corners = false;

    ~Impl() {
        if (window) DestroyWindow(window);
    }

    void hide() {
        if (window) ShowWindow(window, SW_HIDE);
    }

    /// `area` is a part of the screen, as Qt counts it.
    void place(const QWidget& above, const QRect& area) {
        const auto owner = reinterpret_cast<HWND>(above.winId());
        RECT frame{};
        GetWindowRect(owner, &frame);
        const auto scale = above.devicePixelRatio();
        const auto real = [scale](int length) { return static_cast<int>(std::lround(length * scale)); };
        const auto offset = area.topLeft() - above.geometry().topLeft();
        const SIZE size{real(offset.x() + area.width()) - real(offset.x()), real(offset.y() + area.height()) - real(offset.y())};
        if (!rounds_corners && (size.cx != shaped.cx || size.cy != shaped.cy)) {
            shaped = size;
            SetWindowRgn(window, CreateRoundRectRgn(0, 0, size.cx + 1, size.cy + 1, real(2 * Backdrop::kRadius), real(2 * Backdrop::kRadius)), FALSE);
        }
        SetWindowPos(window, owner, frame.left + real(offset.x()), frame.top + real(offset.y()), size.cx, size.cy,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
    }
};

Backdrop::Backdrop(const QWidget& window) : window_(window), impl_(std::make_unique<Impl>()) {
    timer_.setInterval(kCheckMs);
    connect(&timer_, &QTimer::timeout, this, [this] {
        if (GetWindow(reinterpret_cast<HWND>(window_.winId()), GW_HWNDNEXT) != impl_->window) impl_->place(window_, area_);
    });
}

Backdrop::~Backdrop() = default;

void Backdrop::set_area(const QRect& area) {
    if (area.isEmpty() || (area_.isEmpty() && !transparency_wanted())) {
        area_ = {};
        drawn_by_system_ = false;
        timer_.stop();
        impl_->hide();
        return;
    }
    if (!impl_->window) impl_->window = make_window(impl_->rounds_corners);
    if (!impl_->window) return;
    area_ = area;
    drawn_by_system_ = true;
    impl_->place(window_, area);
    timer_.start();
}

void Backdrop::set_covered(const QRect& part) {
    if (area_.isEmpty()) return;
    area_ = part;
    impl_->place(window_, part);
}
