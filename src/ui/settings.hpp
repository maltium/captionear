#pragma once

#include "captioner.hpp"
#include "models.hpp"
#include "audio_capture.hpp"

#include <QKeySequence>
#include <QPoint>
#include <QString>
#include <QStringList>

#include <optional>

/// What the user has chosen, kept in ~/.config/captionear/captionear.conf,
/// or %APPDATA%\captionear\captionear.ini on Windows.
struct Settings {
    enum class Translation { off, translated_only, with_original };

    captionear::CaptureTarget source;
    QString microphone_label;  // for when source is one that isn't connected
    QString language;  // empty: detect
    Translation translation = Translation::translated_only;
    QString translate_into = QStringLiteral("en");  // always one of captionear::kLanguages
    captionear::SpeechModel speech_model = captionear::SpeechModel::best;
    captionear::TranslationModel translation_model = captionear::TranslationModel::best;
    captionear::Pace pace = captionear::Pace::steady;
    int text_size = 26;
    int width_percent = 50;  // of the screen
    int max_lines = 2;
    int linger_seconds = 3;  // how long text stays after the last word
    bool glass = true;  // blur what is behind, where that is possible
    bool locked = false;
    std::optional<QPoint> anchor;  // bottom centre of the subtitles
    QKeySequence shortcut{Qt::CTRL | Qt::ALT | Qt::Key_C};

    static constexpr int kMinText = 12, kMaxText = 72;

    [[nodiscard]] static Settings load();
    void save() const;
};

/// "Italian" for "it", in the language of the interface.
[[nodiscard]] QString language_name(const QString& code);

/// The codes of captionear::kLanguages, sorted by those names.
[[nodiscard]] QStringList language_codes();
