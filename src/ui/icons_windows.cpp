#include "icons.hpp"

#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QImage>
#include <QPainter>
#include <QPixmap>

#include <windows.h>

#include <memory>
#include <string_view>
#include <utility>

namespace icons {
namespace {

/// The taskbar has a setting of its own, apart from the one for apps.
bool taskbar_is_light() {
    DWORD light = 0;
    DWORD bytes = sizeof(light);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &bytes) == ERROR_SUCCESS && light != 0;
}

/// Windows tells every window when its colours change.
class ThemeWatcher : public QObject, public QAbstractNativeEventFilter {
public:
    ThemeWatcher(QObject* parent, std::function<void()> then) : QObject(parent), then_(std::move(then)) {
        QCoreApplication::instance()->installNativeEventFilter(this);
    }

    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override {
        const auto& event = *static_cast<const MSG*>(message);
        if (event.message != WM_SETTINGCHANGE || event.lParam == 0) return false;
        if (reinterpret_cast<const wchar_t*>(event.lParam) != std::wstring_view(L"ImmersiveColorSet")) return false;
        if (const bool light = taskbar_is_light(); std::exchange(light_, light) != light)
            QMetaObject::invokeMethod(this, [this] { then_(); }, Qt::QueuedConnection);
        return false;
    }

private:
    std::function<void()> then_;
    bool light_ = taskbar_is_light();
};

}  // namespace

QIcon tray(bool on) {
    const QColor colour = taskbar_is_light() ? QColor(25, 25, 25) : QColor(255, 255, 255);
    QIcon icon;
    for (const int size : {16, 22, 24, 32, 48}) {
        QImage picture(QStringLiteral(":/icons/%1-%2.png").arg(on ? QStringLiteral("captionear-symbolic") : QStringLiteral("captionear-off-symbolic")).arg(size));
        picture = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&picture);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(picture.rect(), colour);
        painter.end();
        icon.addPixmap(QPixmap::fromImage(picture));
    }
    return icon;
}

bool install() { return false; }

void when_taskbar_changes(QObject* context, std::function<void()> then) { new ThemeWatcher(context, std::move(then)); }

}  // namespace icons
