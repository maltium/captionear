#include "autostart.hpp"

#include <QCoreApplication>
#include <QDir>

#include <windows.h>

#include <string>

/// The list of programs that Windows starts on login. Its own settings switch one
/// off with a note in a second place, and then leave the list itself alone.
namespace autostart {
namespace {

constexpr auto* kList = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr auto* kSwitches = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
constexpr auto* kName = L"" APP_NAME;

/// --hidden: wait in the tray, without listening, until called up.
QString command() {
    return QLatin1Char('"') + QDir::toNativeSeparators(QCoreApplication::applicationFilePath()) + QStringLiteral("\" --hidden");
}

QString current() {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kList, kName, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS) return {};
    std::wstring text(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, kList, kName, RRF_RT_REG_SZ, nullptr, text.data(), &bytes) != ERROR_SUCCESS) return {};
    return QString::fromWCharArray(text.c_str());
}

bool switched_off() {
    BYTE note[12]{};
    DWORD bytes = sizeof(note);
    return RegGetValueW(HKEY_CURRENT_USER, kSwitches, kName, RRF_RT_REG_BINARY, nullptr, note, &bytes) == ERROR_SUCCESS && (note[0] & 1) != 0;
}

QString reason(LSTATUS error) { return error == ERROR_SUCCESS ? QString() : qt_error_string(static_cast<int>(error)); }

}  // namespace

bool enabled() { return !current().isEmpty() && !switched_off(); }

QString set_enabled(bool enabled) {
    if (!enabled) {
        const auto error = RegDeleteKeyValueW(HKEY_CURRENT_USER, kList, kName);
        return reason(error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error);
    }
    const auto text = command().toStdWString();
    const auto error = RegSetKeyValueW(HKEY_CURRENT_USER, kList, kName, REG_SZ, text.c_str(),
                                       static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)));
    if (error == ERROR_SUCCESS) RegDeleteKeyValueW(HKEY_CURRENT_USER, kSwitches, kName);
    return reason(error);
}

void refresh() {
    if (enabled() && current() != command()) (void)set_enabled(true);
}

}  // namespace autostart
