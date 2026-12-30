// What is saved is what comes back.
#include "settings.hpp"

#include <QCoreApplication>
#include <QSettings>
#include <QTemporaryDir>

#include <iostream>

namespace {

int failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::cerr << __FILE__ << ':' << __LINE__ << ": " << #condition << '\n'; \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

}  // namespace

int main(int argc, char** argv) {
    const QTemporaryDir folder;  // never the user's own settings
    qputenv("XDG_CONFIG_HOME", folder.path().toUtf8());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());  // the same, on Windows
    QCoreApplication application(argc, argv);

    Settings settings = Settings::load();
    CHECK(!settings.anchor);
    settings.anchor = QPoint(12, 34);
    settings.source = {captionear::CaptureTarget::Kind::microphone, "mic"};
    settings.save();
    CHECK(Settings::load().anchor == QPoint(12, 34));
    CHECK(Settings::load().source == settings.source);
    settings.anchor.reset();  // "Reset position"
    settings.save();
    CHECK(!Settings::load().anchor);

    if (failures == 0) std::cout << "all settings tests passed\n";
    return failures == 0 ? 0 : 1;
}
