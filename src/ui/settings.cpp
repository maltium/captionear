#include "settings.hpp"

#include "languages.hpp"

#include <QCoreApplication>
#include <QSettings>

#include <algorithm>
#include <array>
#include <string>

namespace {

constexpr std::array kTranslationNames{"off", "english", "both"};  // in the order of Settings::Translation
constexpr std::array kModelNames{"best", "light"};  // in the order of captionear::TranslationModel
constexpr std::array kSpeechNames{"best", "small", "base"};  // in the order of captionear::SpeechModel
constexpr std::array kPaceNames{"fast", "steady", "sentences"};  // in the order of captionear::Pace

#ifdef Q_OS_WIN
constexpr auto kFormat = QSettings::IniFormat;  // a file there too, rather than the registry
#else
constexpr auto kFormat = QSettings::NativeFormat;
#endif

}  // namespace

QString language_name(const QString& code) {
    const auto name = captionear::language_name(code.toStdString());
    return name ? QCoreApplication::translate("Language", std::string(*name).c_str()) : code;
}

QStringList language_codes() {
    QStringList codes;
    for (const auto& language : captionear::kLanguages) codes << QString::fromStdString(std::string(language.code));
    std::ranges::sort(codes, [](const QString& a, const QString& b) {
        return QString::localeAwareCompare(language_name(a), language_name(b)) < 0;
    });
    return codes;
}

Settings Settings::load() {
    const QSettings file(kFormat, QSettings::UserScope, QStringLiteral("captionear"), QStringLiteral("captionear"));
    Settings s;
    using Kind = captionear::CaptureTarget::Kind;
    if (const auto app = file.value("app").toString(); !app.isEmpty()) s.source = {Kind::app, app.toStdString()};
    if (file.value("microphone", false).toBool()) s.source = {Kind::microphone, file.value("microphone_name").toString().toStdString()};
    s.microphone_label = file.value("microphone_label").toString();
    s.language = file.value("language").toString();
    const auto translation = std::ranges::find(kTranslationNames, file.value("translation").toString());
    if (translation != kTranslationNames.end())
        s.translation = static_cast<Translation>(translation - kTranslationNames.begin());
    if (const auto into = file.value("translate_into").toString(); captionear::language_name(into.toStdString()))
        s.translate_into = into;
    const auto model = std::ranges::find(kModelNames, file.value("translation_model").toString());
    if (model != kModelNames.end())
        s.translation_model = static_cast<captionear::TranslationModel>(model - kModelNames.begin());
    const auto speech = std::ranges::find(kSpeechNames, file.value("speech_model").toString());
    if (speech != kSpeechNames.end())
        s.speech_model = static_cast<captionear::SpeechModel>(speech - kSpeechNames.begin());
    const auto pace = std::ranges::find(kPaceNames, file.value("pace").toString());
    if (pace != kPaceNames.end()) s.pace = static_cast<captionear::Pace>(pace - kPaceNames.begin());
    s.text_size = std::clamp(file.value("text_size", s.text_size).toInt(), kMinText, kMaxText);
    s.width_percent = std::clamp(file.value("width_percent", s.width_percent).toInt(), 20, 95);
    s.max_lines = std::clamp(file.value("max_lines", s.max_lines).toInt(), 1, 8);
    s.linger_seconds = std::clamp(file.value("linger_seconds", s.linger_seconds).toInt(), 1, 30);
    s.glass = file.value("glass", s.glass).toBool();
    s.locked = file.value("locked", s.locked).toBool();
    if (file.contains("anchor")) s.anchor = file.value("anchor").toPoint();
    s.shortcut = QKeySequence::fromString(file.value("shortcut", s.shortcut.toString()).toString());
    return s;
}

void Settings::save() const {
    QSettings file(kFormat, QSettings::UserScope, QStringLiteral("captionear"), QStringLiteral("captionear"));
    const auto name = QString::fromStdString(source.name);
    const bool microphone = source.kind == captionear::CaptureTarget::Kind::microphone;
    file.setValue("app", microphone ? QString() : name);
    file.setValue("microphone", microphone);
    file.setValue("microphone_name", microphone ? name : QString());
    file.setValue("microphone_label", microphone_label);
    file.setValue("language", language);
    file.setValue("translation", QString::fromLatin1(kTranslationNames.at(static_cast<std::size_t>(translation))));
    file.setValue("translate_into", translate_into);
    file.setValue("speech_model", QString::fromLatin1(kSpeechNames.at(static_cast<std::size_t>(speech_model))));
    file.setValue("translation_model", QString::fromLatin1(kModelNames.at(static_cast<std::size_t>(translation_model))));
    file.setValue("pace", QString::fromLatin1(kPaceNames.at(static_cast<std::size_t>(pace))));
    file.setValue("text_size", text_size);
    file.setValue("width_percent", width_percent);
    file.setValue("max_lines", max_lines);
    file.setValue("linger_seconds", linger_seconds);
    file.setValue("glass", glass);
    file.setValue("locked", locked);
    if (anchor) file.setValue("anchor", *anchor);
    else file.remove("anchor");  // or the old position would come back
    file.setValue("shortcut", shortcut.toString());
}
