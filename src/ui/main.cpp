#include "app.hpp"
#include "icons.hpp"
#include "models.hpp"
#include "translations.hpp"

#include <QApplication>
#include <QCommandLineParser>

int main(int argc, char** argv) {
    captionear::use_own_gpu_cache();
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("captionear"));
    QApplication::setApplicationDisplayName(QStringLiteral(APP_NAME));
    QApplication::setApplicationVersion(QStringLiteral(APP_VERSION));
    QApplication::setQuitOnLastWindowClosed(false);  // it lives in the tray

    translations::install();

    QCommandLineParser parser;
    parser.setApplicationDescription(QCoreApplication::translate("main", "Live subtitles for whatever your PC is playing"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption toggle(QStringLiteral("toggle"), QCoreApplication::translate("main", "Show or hide the subtitles."));
    const QCommandLineOption hidden(QStringLiteral("hidden"), QCoreApplication::translate("main", "Start in the tray, not listening."));
    const QCommandLineOption quit(QStringLiteral("quit"), QCoreApplication::translate("main", "Quit the running copy."));
    parser.addOptions({toggle, hidden, quit});
    parser.process(application);

    // Only one copy runs; a second launch just talks to it.
    const QByteArray command = parser.isSet(quit) ? "quit" : parser.isSet(toggle) ? "toggle" : parser.isSet(hidden) ? "" : "show";
    if (App::send_to_running(command) || parser.isSet(quit)) return 0;

    QApplication::setWindowIcon(icons::app());
    App app;
    app.set_on(!parser.isSet(hidden));
    return QApplication::exec();
}
