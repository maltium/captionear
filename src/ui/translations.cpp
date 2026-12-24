#include "translations.hpp"

#include <QApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QTranslator>

namespace translations {

void install() {
    // English has a file too, for "1 line" and "2 lines". It stays underneath
    // the others, for whatever they lack.
    auto* english = new QTranslator(qApp);
    if (english->load(QStringLiteral(":/i18n/captionear_en.qm"))) QApplication::installTranslator(english);

    auto* ours = new QTranslator(qApp);
    if (!ours->load(QLocale(), QStringLiteral("captionear"), QStringLiteral("_"), QStringLiteral(":/i18n"))) return;
    const QLocale language(ours->language());
    if (language.language() == QLocale::English) return;

    // Qt's own texts, such as network errors, if the system has them.
    auto* qt = new QTranslator(qApp);
    if (qt->load(language, QStringLiteral("qtbase"), QStringLiteral("_"), QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QApplication::installTranslator(qt);
    QApplication::installTranslator(ours);
    QApplication::setLayoutDirection(language.textDirection());
}

QString text(const captionear::Problem& problem) {
    return QString::fromStdString(problem.text(QCoreApplication::translate("Problem", problem.what.c_str()).toStdString()));
}

}  // namespace translations
