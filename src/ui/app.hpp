#pragma once

#include "caption_session.hpp"
#include "models_window.hpp"
#include "overlay.hpp"
#include "settings.hpp"
#include "desktop.hpp"

#include <QLocalServer>
#include <QMenu>
#include <QObject>
#include <QSystemTrayIcon>

/// Ties the subtitles, tray icon, shortcut and caption engine together.
class App : public QObject {
    Q_OBJECT
public:
    App();
    ~App() override;

    void set_on(bool on);

    /// Sends a command ("show", "toggle" or "quit") to a copy that is already
    /// running. False if there isn't one.
    static bool send_to_running(const QByteArray& command);

private:
    void listen_for_commands();
    void run_command(const QByteArray& command);
    void show_status(const captionear::Status& status);
    void show_caption(const captionear::Caption& caption);
    void show_translation(const captionear::Caption& caption);
    void set_translation(Settings::Translation translation);
    void set_translate_into(const QString& code);
    void start_session();
    void show(Overlay::Line line, const captionear::Caption& caption);
    void change(const std::function<void(Settings&)>& edit);
    void restart_if_on();
    void set_source(const captionear::CaptureTarget& source, const QString& label);

    /// The bar has a button of its own for translation; the tray only has this.
    void fill_menu(QMenu& menu, bool with_translation);
    void fill_translate_menu(QMenu& menu);
    void fill_source_menu(QMenu& menu);
    void edit_shortcut();
    void refresh_tray();
    void models_changed();
    void set_speech_model(captionear::SpeechModel model);
    [[nodiscard]] captionear::SpeechModel speech_model() const;  // the one that will be used
    void set_translation_model(captionear::TranslationModel model);
    [[nodiscard]] captionear::TranslationModel translation_model() const;  // the one that will be used
    /// The settings as they can be followed: translation needs its model, and
    /// drafts need a graphics card to keep up.
    [[nodiscard]] Settings effective() const;
    [[nodiscard]] bool translating() const { return effective().translation != Settings::Translation::off; }
    [[nodiscard]] QString source_name() const;

    Settings settings_;
    bool on_ = false;
    bool captioned_ = false;  // since the session started
    bool start_when_ready_ = false;  // subtitles were asked for before the models were there
    bool can_translate_ = false;
    Overlay overlay_;
    ModelsWindow models_window_;
    QMenu tray_menu_;
    QMenu popup_menu_;
    QSystemTrayIcon tray_;
    GlobalShortcut shortcut_;
    QLocalServer commands_;
    captionear::CaptionSession session_;  // last: its thread stops before the rest goes away
};
