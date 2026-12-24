#include "autostart.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>

namespace autostart {
namespace {

QString folder() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/autostart");
}

QString file_path() { return folder() + QStringLiteral("/captionear.desktop"); }

/// Quoted for an Exec line, which has its own escapes on top of the file's.
QString quoted(const QString& text) {
    QString result;
    for (const QChar c : text) {
        if (c == QLatin1Char('\\')) result += QStringLiteral("\\\\\\\\");
        else if (c == QLatin1Char('"') || c == QLatin1Char('`') || c == QLatin1Char('$')) result += QStringLiteral("\\\\") + c;
        else if (c == QLatin1Char('%')) result += QStringLiteral("%%");
        else result += c;
    }
    return QLatin1Char('"') + result + QLatin1Char('"');
}

/// The program may be on a drive that only appears some time after login, so
/// wait for it, for up to two hours.
QString exec_line() {
    // An AppImage runs from a temporary folder, so start its file instead.
    auto path = qEnvironmentVariable("APPIMAGE");
    if (path.isEmpty()) path = QCoreApplication::applicationFilePath();
    path = QLatin1Char('\'') + path.replace(QLatin1Char('\''), QStringLiteral("'\\''")) + QLatin1Char('\'');
    const auto script = QStringLiteral("p=%1; n=0; while [ ! -x \"$p\" ] && [ $n -lt 1440 ]; do sleep 5; n=$((n+1)); done; "
                                       "exec \"$p\" --hidden").arg(path);
    return QStringLiteral("Exec=sh -c ") + quoted(script);
}

QByteArray contents() {
    // --hidden: wait in the tray, without listening, until called up. The
    // delay gives the panel time to be ready for the tray icon.
    return QStringLiteral("[Desktop Entry]\n"
                          "Type=Application\n"
                          "Name=" APP_NAME "\n"
                          "Comment=%1\n"
                          "%2\n"
                          "Icon=captionear\n"
                          "Terminal=false\n"
                          "X-GNOME-Autostart-enabled=true\n"
                          "X-GNOME-Autostart-Delay=3\n")
        .arg(QCoreApplication::translate("main", "Live subtitles for whatever your PC is playing"), exec_line())
        .toUtf8();
}

QByteArray current() {
    QFile file(file_path());
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

}  // namespace

bool enabled() {
    const auto text = current();
    // The desktop's settings switch an entry off with one of these.
    return !text.isEmpty() && !text.contains("X-GNOME-Autostart-enabled=false") && !text.contains("Hidden=true");
}

QString set_enabled(bool enabled) {
    if (!enabled) {
        QFile file(file_path());
        return !file.exists() || file.remove() ? QString() : file.errorString();
    }
    QSaveFile file(file_path());
    if (QDir().mkpath(folder()) && file.open(QIODevice::WriteOnly) && file.write(contents()) >= 0 && file.commit()) return {};
    return file.errorString();
}

void refresh() {
    // Also when the app has been renamed.
    if (enabled() && current() != contents())
        (void)set_enabled(true);
}

}  // namespace autostart
