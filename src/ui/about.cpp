#include "about.hpp"

#include "icons.hpp"
#include "models.hpp"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

#include <array>

namespace {

struct Credit {
    const char* name;
    const char* url;
    const char* purpose;
    const char* licence;
};

constexpr std::array kCredits{
    Credit{"Whisper", "https://github.com/openai/whisper", QT_TRANSLATE_NOOP("About", "speech recognition, by OpenAI"), "MIT"},
    Credit{"Hy-MT3", "https://huggingface.co/collections/tencent/hy-mt3", QT_TRANSLATE_NOOP("About", "translation, by Tencent"), "Apache 2.0"},
    Credit{"Silero VAD", "https://github.com/snakers4/silero-vad", QT_TRANSLATE_NOOP("About", "noticing when someone speaks"), "MIT"},
    Credit{"whisper.cpp", "https://github.com/ggml-org/whisper.cpp", QT_TRANSLATE_NOOP("About", "running the speech models"), "MIT"},
    Credit{"llama.cpp", "https://github.com/ggml-org/llama.cpp", QT_TRANSLATE_NOOP("About", "running the translation model"), "MIT"},
#ifndef Q_OS_WIN  // there, Windows itself does that
    Credit{"PipeWire", "https://pipewire.org", QT_TRANSLATE_NOOP("About", "listening to apps"), "MIT"},
#endif
    Credit{"Qt", "https://www.qt.io", QT_TRANSLATE_NOOP("About", "windows and menus"), "LGPL 3"},
};

/// Where translators find these texts.
struct About {
    Q_DECLARE_TR_FUNCTIONS(About)
};

QLabel* paragraph(const QString& text) {
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    return label;
}

struct Licence {
    const char* title;
    const char* file;
};

/// Everything that is part of the program, or shipped with it.
constexpr std::array kLicences{
    Licence{APP_NAME, "captionear"},
    Licence{"whisper.cpp, llama.cpp and ggml", "ggml"},
    Licence{"llamafile's matrix multiplication, part of ggml", "llamafile"},
    Licence{"YaRN, part of ggml", "yarn"},
    Licence{"Shaderc, SPIRV-Tools and glslang", "shaderc"},
    Licence{"Qt, used under the GNU LGPL 3 (source code: https://download.qt.io)", "lgpl-3"},
    Licence{"GNU GPL 3, which the LGPL builds on", "gpl-3"},
};

QString licence_texts() {
    const QString rule(72, QLatin1Char('='));
    QString text;
    for (const auto& licence : kLicences) {
        QFile file(QStringLiteral(":/licences/%1.txt").arg(QLatin1String(licence.file)));
        if (!file.open(QIODevice::ReadOnly)) continue;
        text += rule + QLatin1Char('\n') + QLatin1String(licence.title) + QLatin1Char('\n') + rule + QStringLiteral("\n\n") +
                QString::fromUtf8(file.readAll()).trimmed() + QStringLiteral("\n\n\n");
    }
    return text;
}

void show_licences(QWidget* parent) {
    auto* dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(About::tr("Licences"));
    auto* text = new QPlainTextEdit(licence_texts());
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Close)->setText(About::tr("Close"));
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(text);
    layout->addWidget(buttons);
    dialog->resize(QFontMetrics(text->font()).horizontalAdvance(QString(82, QLatin1Char('m'))) + 80, 520);
    dialog->show();
}

}  // namespace

void show_about() {
    const auto icon = icons::app();
    static QPointer<QDialog> dialog;
    if (!dialog) {
        dialog = new QDialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle(About::tr("About"));
        dialog->setWindowIcon(icon);

        auto* picture = new QLabel;
        picture->setPixmap(icon.pixmap(64, 64));
        auto* name = new QLabel(QApplication::applicationDisplayName());
        auto font = name->font();
        font.setPointSizeF(font.pointSizeF() * 1.8);
        font.setBold(true);
        name->setFont(font);
        auto* version = new QLabel(About::tr("Version %1").arg(QApplication::applicationVersion()));
        version->setForegroundRole(QPalette::PlaceholderText);
        version->setTextInteractionFlags(Qt::TextSelectableByMouse);

        auto* names = new QVBoxLayout;
        names->setSpacing(2);
        names->addStretch();
        names->addWidget(name);
        names->addWidget(version);
        names->addStretch();
        auto* header = new QHBoxLayout;
        header->setSpacing(16);
        header->addWidget(picture);
        header->addLayout(names, 1);

        const auto gpu = QString::fromStdString(captionear::gpu_name());
        auto credits = QStringLiteral("<table cellspacing='0' cellpadding='2'>");
        for (const auto& credit : kCredits)
            credits += QStringLiteral("<tr><td><a href='%1'>%2</a>&nbsp;&nbsp;</td><td>%3&nbsp;&nbsp;</td><td>%4</td></tr>")
                           .arg(QLatin1String(credit.url), QLatin1String(credit.name), About::tr(credit.purpose), QLatin1String(credit.licence));
        auto* built_with = new QLabel(credits + QStringLiteral("</table>"));
        built_with->setTextFormat(Qt::RichText);
        built_with->setTextInteractionFlags(Qt::TextBrowserInteraction);
        built_with->setOpenExternalLinks(true);
        auto* built_title = new QLabel(About::tr("Built with"));
        auto bold = built_title->font();
        bold.setBold(true);
        built_title->setFont(bold);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Close)->setText(About::tr("Close"));
        QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
        QObject::connect(buttons->addButton(About::tr("Licences"), QDialogButtonBox::HelpRole), &QPushButton::clicked, dialog,
                         [] { show_licences(dialog); });
        QObject::connect(buttons->addButton(About::tr("About Qt"), QDialogButtonBox::HelpRole), &QPushButton::clicked, dialog,
                         [] { QMetaObject::invokeMethod(qApp, &QApplication::aboutQt, Qt::QueuedConnection); });

        auto* layout = new QVBoxLayout(dialog);
        layout->setContentsMargins(22, 20, 22, 18);
        layout->setSpacing(14);
        layout->addLayout(header);
        layout->addWidget(paragraph(About::tr("Live subtitles for whatever your PC is playing, from one app or all of them, with "
                                          "translation if you want it.")));
        layout->addWidget(paragraph(About::tr("Everything is recognised and translated on this PC. Audio is never sent anywhere, "
                                          "and nothing is saved.")));
        layout->addWidget(paragraph(gpu.isEmpty() ? About::tr("Running on the processor, as no supported graphics card was found.")
                                                  : About::tr("Running on %1.").arg(gpu)));
        layout->addWidget(paragraph(About::tr("Free and open source, under the MIT licence.\n© 2026 The %1 authors")
                                        .arg(QApplication::applicationDisplayName())));
        layout->addWidget(built_title);
        layout->addWidget(built_with);
        layout->addWidget(buttons);
        dialog->setFixedWidth(480);
        buttons->button(QDialogButtonBox::Close)->setFocus();
    }
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
