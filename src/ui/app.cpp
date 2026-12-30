#include "app.hpp"

#include "about.hpp"
#include "autostart.hpp"
#include "icons.hpp"
#include "audio_capture.hpp"
#include "text.hpp"
#include "translations.hpp"

#include <QActionGroup>
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <utility>

using captionear::Caption;
using captionear::CaptureTarget;
using captionear::SpeechModel;
using captionear::Status;
using captionear::TranslationModel;

namespace {

constexpr int kMaxSourceWidth = 360;  // pixels, in the menu

QString command_socket() {
#ifdef Q_OS_WIN
    // A name rather than a file, and shared by everyone who is logged in.
    return QStringLiteral("captionear-") + qEnvironmentVariable("USERNAME");
#else
    // The runtime folder is private to this user.
    const auto folder = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    return folder + QStringLiteral("/captionear.sock");
#endif
}

/// QMenu::clear() leaves submenus behind, so they'd pile up on every opening.
void empty(QMenu& menu) {
    menu.clear();
    qDeleteAll(menu.findChildren<QMenu*>(Qt::FindDirectChildrenOnly));
    qDeleteAll(menu.findChildren<QActionGroup*>(Qt::FindDirectChildrenOnly));
}

void add_choice(QMenu* menu, const QString& label, bool checked, auto action) {
    auto* item = menu->addAction(label);
    item->setCheckable(true);
    item->setChecked(checked);
    QObject::connect(item, &QAction::triggered, menu, action);
}

}  // namespace

App::App()
    : settings_(Settings::load()),
      can_translate_(captionear::installed(captionear::translation_models(translation_model()))),
      session_(
          captionear::Models::defaults(speech_model(), translation_model()),
          // These arrive on other threads; hand them to the interface thread.
          [this](const Caption& caption) {
              QMetaObject::invokeMethod(this, [this, caption] { show_caption(caption); }, Qt::QueuedConnection);
          },
          [this](const Caption& caption) {
              QMetaObject::invokeMethod(this, [this, caption] { show_translation(caption); }, Qt::QueuedConnection);
          },
          [this](const Status& status) {
              QMetaObject::invokeMethod(this, [this, status] { show_status(status); }, Qt::QueuedConnection);
          }) {
    connect(&overlay_, &Overlay::moved, this, [this](QPoint anchor) {
        settings_.anchor = anchor;
        settings_.save();
    });
    connect(&overlay_, &Overlay::text_size_step, this, [this](int step) {
        change([step](Settings& s) {
            s.text_size = std::clamp(s.text_size + 2 * step, Settings::kMinText, Settings::kMaxText);
        });
    });
    connect(&overlay_, &Overlay::lock_wanted, this, [this] { change([](Settings& s) { s.locked = true; }); });
    connect(&overlay_, &Overlay::close_wanted, this, [this] { set_on(false); });
    connect(&popup_menu_, &QMenu::aboutToShow, this, [this] { overlay_.set_menu_open(true); });
    connect(&popup_menu_, &QMenu::aboutToHide, this, [this] { overlay_.set_menu_open(false); });
    close_when_clicked_elsewhere(popup_menu_);
    connect(&overlay_, &Overlay::source_menu_wanted, this, [this](QPoint position) {
        empty(popup_menu_);
        fill_source_menu(popup_menu_);
        popup_menu_.popup(position);
    });
    connect(&overlay_, &Overlay::translate_menu_wanted, this, [this](QPoint position) {
        empty(popup_menu_);
        fill_translate_menu(popup_menu_);
        popup_menu_.popup(position);
    });
    connect(&overlay_, &Overlay::menu_wanted, this, [this](QPoint position) {
        empty(popup_menu_);
        fill_menu(popup_menu_, false);
        popup_menu_.popup(position);
    });

    connect(&models_window_, &ModelsWindow::installed, this, [this] {
        models_changed();
        const bool start = std::exchange(start_when_ready_, false) || models_window_.welcoming();
        if (start && !on_) set_on(true);
        else if (!models_window_.isVisible()) tray_.showMessage(QStringLiteral(APP_NAME), App::tr("The models are ready."));
    });
    connect(&models_window_, &ModelsWindow::removed, this, &App::models_changed);
    connect(&models_window_, &ModelsWindow::speech_chosen, this, &App::set_speech_model);
    connect(&models_window_, &ModelsWindow::model_chosen, this, &App::set_translation_model);
    connect(&models_window_, &ModelsWindow::progressed, this, &App::refresh_tray);
    connect(&models_window_, &ModelsWindow::failed, this, [this](const QString& reason) {
        if (!models_window_.isVisible()) tray_.showMessage(App::tr("The download stopped"), reason, QSystemTrayIcon::Warning);
    });

    connect(&tray_menu_, &QMenu::aboutToShow, this, [this] {
        empty(tray_menu_);
        fill_menu(tray_menu_, true);
    });
    connect(&tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) set_on(!on_);
    });
    tray_.setContextMenu(&tray_menu_);

    connect(&shortcut_, &GlobalShortcut::pressed, this, [this] { set_on(!on_); });
    const auto problem = shortcut_.set(settings_.shortcut);

    overlay_.set_source_name(source_name());
    overlay_.apply(effective());
    fill_menu(tray_menu_, true);
    refresh_tray();
    tray_.show();
    // Freshly installed icons aren't known to the desktop yet, so for now it
    // gets pictures instead.
    if (icons::install()) QTimer::singleShot(10'000, this, &App::refresh_tray);
    icons::when_taskbar_changes(this, [this] { refresh_tray(); });
    if (!problem.isEmpty())
        tray_.showMessage(App::tr("%1 shortcut").arg(QStringLiteral(APP_NAME)), App::tr("%1 Choose another from the tray menu.").arg(problem));
    listen_for_commands();
    autostart::refresh();
}

App::~App() = default;

void App::set_on(bool on) {
    if (on == on_) return;
    if (on && !captionear::installed(captionear::speech_models(speech_model()))) {
        start_when_ready_ = true;
        models_window_.open_for(settings_.translation != Settings::Translation::off, speech_model(), translation_model());
        return;
    }
    on_ = on;
    if (on) {
        overlay_.clear();
        overlay_.set_loading(tr("Getting ready…"));
        overlay_.show();
        start_session();
    } else {
        session_.stop();
        overlay_.hide();
        overlay_.clear();
        overlay_.set_loading({});
    }
    refresh_tray();
}

void App::models_changed() {
    can_translate_ = captionear::installed(captionear::translation_models(translation_model()));
    session_.set_models(captionear::Models::defaults(speech_model(), translation_model()));
    overlay_.apply(effective());
    if (captionear::installed(captionear::speech_models(speech_model()))) restart_if_on();
    else set_on(false);  // the last one was removed
}

void App::set_speech_model(SpeechModel model) {
    if (!captionear::installed(captionear::speech_models(model))) {
        models_window_.open_for(false, model, translation_model(), ModelsWindow::Asked::speech);
        return;
    }
    const bool switching = speech_model() != model;
    change([=](Settings& s) { s.speech_model = model; });
    if (switching) models_changed();
}

SpeechModel App::speech_model() const { return captionear::usable(settings_.speech_model); }

void App::set_translation_model(TranslationModel model) {
    if (!captionear::installed(captionear::translation_models(model))) {
        models_window_.open_for(true, speech_model(), model, ModelsWindow::Asked::translation);
        return;
    }
    const bool switching = translation_model() != model;
    change([=](Settings& s) { s.translation_model = model; });
    if (switching) models_changed();
}

TranslationModel App::translation_model() const { return captionear::usable(settings_.translation_model); }

Settings App::effective() const {
    auto settings = settings_;
    if (!can_translate_) settings.translation = Settings::Translation::off;
    if (!captionear::has_gpu()) settings.pace = captionear::Pace::sentences;
    return settings;
}

void App::restart_if_on() {
    if (!on_) return;
    overlay_.clear();
    start_session();
}

void App::change(const std::function<void(Settings&)>& edit) {
    edit(settings_);
    settings_.save();
    overlay_.apply(effective());
}

/// `label` is what the user knows it as.
void App::set_source(const CaptureTarget& source, const QString& label) {
    if (source == settings_.source) return;
    change([&](Settings& s) {
        s.source = source;
        s.microphone_label = source.kind == CaptureTarget::Kind::microphone && !source.name.empty() ? label : QString();
    });
    overlay_.set_source_name(source_name());
    restart_if_on();
    refresh_tray();
}

QString App::source_name() const {
    const auto& source = settings_.source;
    if (source.kind == CaptureTarget::Kind::system) return tr("All audio");
    if (source.kind == CaptureTarget::Kind::app) return QString::fromStdString(source.name);
    return settings_.microphone_label.isEmpty() ? tr("Microphone") : settings_.microphone_label;
}

void App::start_session() {
    captioned_ = false;
    overlay_.clear_message();  // such as why it stopped last time
    session_.start({settings_.source, settings_.language.toStdString(),
                    translating() ? settings_.translate_into.toStdString() : std::string(), effective().pace});
}

void App::set_translation(Settings::Translation translation) {
    const bool was_on = translating();
    change([=](Settings& s) { s.translation = translation; });
    if (translation != Settings::Translation::off && !can_translate_) {
        models_window_.open_for(true, speech_model(), translation_model());
        return;
    }
    if (was_on != translating()) restart_if_on();
    else overlay_.clear();
}

void App::set_translate_into(const QString& code) {
    const bool changed = settings_.translate_into != code;
    change([&](Settings& s) { s.translate_into = code; });
    // Someone who picks a language wants to see it.
    if (settings_.translation == Settings::Translation::off || !can_translate_) set_translation(Settings::Translation::translated_only);
    else if (changed) restart_if_on();
}

void App::show_caption(const Caption& caption) {
    if (!on_) return;  // it was on its way when we stopped
    // While translating, this is only the smaller line. Speech that needs
    // no translation has no need for it: the main line says the same.
    if (translating() && (settings_.translation != Settings::Translation::with_original || caption.language == settings_.translate_into.toStdString())) return;
    show(translating() ? Overlay::Line::original : Overlay::Line::main, caption);
}

void App::show_translation(const Caption& caption) {
    if (on_ && translating()) show(Overlay::Line::main, caption);
}

void App::show(Overlay::Line line, const Caption& caption) {
    const auto text = QString::fromStdString(caption.text);
    captioned_ = captioned_ || !text.isEmpty();
    if (caption.is_final) {
        overlay_.add_final(line, text);
    } else {
        const auto stable = QString::fromUtf8(caption.text.data(), static_cast<qsizetype>(caption.stable)).size();
        overlay_.set_draft(line, text, stable);
    }
}

void App::show_status(const Status& status) {
    if (status.kind == Status::Kind::quiet) overlay_.set_speaking(false);  // even if it was on its way when we stopped
    if (!on_) return;
    using Source = CaptureTarget::Kind;
    const auto source = settings_.source.kind;
    switch (status.kind) {
        case Status::Kind::off: break;
        case Status::Kind::loading: overlay_.set_loading(tr("Getting ready…")); break;
        case Status::Kind::loading_translation: overlay_.set_loading(tr("Loading translation…")); break;
        case Status::Kind::loaded: overlay_.set_loading({}); break;
        case Status::Kind::waiting:
        case Status::Kind::listening:
            // Apps stop and restart their audio all the time. After the first
            // captions it's clear what we are doing, so don't keep saying it.
            if (captioned_) overlay_.clear_message();
            else if (status.kind == Status::Kind::waiting)
                overlay_.show_message(source == Source::system       ? tr("Waiting for something to play")
                                      : source == Source::microphone ? tr("Waiting for a microphone")
                                                                     : tr("Waiting for %1 to play something").arg(source_name()), true);
            else
                overlay_.show_message(source == Source::system       ? tr("Listening to all audio")
                                      : source == Source::microphone ? tr("Listening to your microphone")
                                                                     : tr("Listening to %1").arg(source_name()), true);
            break;
        case Status::Kind::speaking: overlay_.set_speaking(true); break;
        case Status::Kind::quiet: break;
        case Status::Kind::untranslated:
            overlay_.set_loading({});
            tray_.showMessage(tr("Subtitles won't be translated"), translations::text(status.problem), QSystemTrayIcon::Warning);
            break;
        case Status::Kind::reconnecting: overlay_.show_message(tr("Reconnecting to your PC's audio…"), false); break;
        case Status::Kind::fell_behind: break;  // the captions simply jump ahead
        case Status::Kind::failed:
            overlay_.set_loading({});
            overlay_.clear();
            overlay_.show_message(tr("Subtitles stopped: %1").arg(translations::text(status.problem)), false);
            break;
    }
}

void App::refresh_tray() {
    tray_.setIcon(icons::tray(on_));
    if (const auto download = models_window_.summary(); !download.isEmpty()) {
        tray_.setToolTip(tr("%1: %2").arg(QStringLiteral(APP_NAME), download));
        return;
    }
    const auto name = QStringLiteral(APP_NAME);
    tray_.setToolTip(!on_                      ? tr("%1: off").arg(name)
                     : settings_.source.kind == CaptureTarget::Kind::system     ? tr("%1: listening to all audio").arg(name)
                     : settings_.source.kind == CaptureTarget::Kind::microphone ? tr("%1: listening to your microphone").arg(name)
                                                                                : tr("%1: listening to %2").arg(name, source_name()));
}

void App::fill_source_menu(QMenu& menu) {
    using Kind = CaptureTarget::Kind;
    auto* group = new QActionGroup(&menu);
    bool found = false;
    const auto add = [&](const QString& label, const CaptureTarget& source) {
        // Long names would make a very wide menu. A lone & would be taken as a keyboard hint.
        auto text = menu.fontMetrics().elidedText(label, Qt::ElideRight, kMaxSourceWidth);
        auto* action = menu.addAction(text.replace(QLatin1Char('&'), QLatin1String("&&")), this,
                                      [this, source, label] { set_source(source, label); });
        const auto& now = settings_.source;
        const bool chosen = source.kind == now.kind && captionear::equals_ignoring_case(source.name, now.name);
        found = found || chosen;
        action->setCheckable(true);
        action->setChecked(chosen);
        group->addAction(action);
    };
    captionear::Sources sources;
    bool reached = true;
    try {
        sources = captionear::AudioCapture::list_sources();
    } catch (const std::exception&) {
        reached = false;
    }

    add(tr("All audio"), {});
    menu.addSeparator();
    for (const auto& app : sources.apps) add(QString::fromStdString(app.name), {Kind::app, app.name});
    if (!reached) menu.addAction(tr("Can't reach your PC's audio"))->setEnabled(false);
    if (!found && settings_.source.kind == Kind::app) add(tr("%1 (not open)").arg(source_name()), settings_.source);

    menu.addSeparator();
    add(tr("Default microphone"), {Kind::microphone, {}});
    for (const auto& microphone : sources.microphones)
        add(QString::fromStdString(microphone.label), {Kind::microphone, microphone.name});
    if (!found) add(tr("%1 (not connected)").arg(source_name()), settings_.source);
}

void App::fill_translate_menu(QMenu& menu) {
    for (const auto& [label, choice] : {std::pair{tr("Off"), Settings::Translation::off},
                                        std::pair{tr("Translation only"), Settings::Translation::translated_only},
                                        std::pair{tr("Translation and original"), Settings::Translation::with_original}}) {
        add_choice(&menu, label, settings_.translation == choice, [this, choice = choice] { set_translation(choice); });
    }
    menu.addSeparator();
    //: %1 is a language, such as "German".
    auto* into = menu.addMenu(tr("Into %1").arg(language_name(settings_.translate_into)));
    for (const auto& language : language_codes()) {
        add_choice(into, language_name(language), settings_.translate_into == language, [=, this] { set_translate_into(language); });
    }
    menu.addSeparator();
    for (const auto& [label, model] : {std::pair{tr("Best quality"), TranslationModel::best},
                                       std::pair{tr("Light: faster, needs less memory"), TranslationModel::light}}) {
        const bool here = captionear::installed(captionear::translation_models(model));
        add_choice(&menu, here ? label : tr("%1 (download…)").arg(label), can_translate_ && translation_model() == model,
                   [this, model = model] { set_translation_model(model); });
    }
}

void App::fill_menu(QMenu& menu, bool with_translation) {
    menu.addAction(on_ ? tr("Stop subtitles") : tr("Start subtitles"), this, [this] { set_on(!on_); });
    auto* lock = menu.addAction(tr("Lock (clicks pass through)"));
    lock->setCheckable(true);
    lock->setChecked(settings_.locked);
    connect(lock, &QAction::triggered, this, [this](bool checked) { change([=](Settings& s) { s.locked = checked; }); });
    menu.addSeparator();

    fill_source_menu(*menu.addMenu(tr("Listen to")));

    auto* languages = menu.addMenu(tr("Spoken language"));
    const auto set_language = [this](const QString& code) {
        change([&](Settings& s) { s.language = code; });
        restart_if_on();
    };
    add_choice(languages, tr("Detect automatically"), settings_.language.isEmpty(), [=] { set_language({}); });
    languages->addSeparator();
    for (const auto& language : language_codes()) {
        add_choice(languages, language_name(language), settings_.language == language, [=] { set_language(language); });
    }

    auto* recognition = menu.addMenu(tr("Speech recognition"));
    for (const auto& [label, model] : {std::pair{tr("Best quality"), SpeechModel::best},
                                       std::pair{tr("Small: faster, more mistakes"), SpeechModel::small},
                                       std::pair{tr("Base: fastest, many mistakes"), SpeechModel::base}}) {
        const bool here = captionear::installed(captionear::speech_models(model));
        add_choice(recognition, here ? label : tr("%1 (download…)").arg(label), here && speech_model() == model,
                   [this, model = model] { set_speech_model(model); });
    }
    recognition->addSeparator();
    recognition->addAction(tr("What's the difference?"), this,
                           [this] { models_window_.open_for(false, speech_model(), translation_model()); });

    if (with_translation) fill_translate_menu(*menu.addMenu(tr("Translate")));

    auto* pace = menu.addMenu(tr("Speed"));
    if (!captionear::has_gpu()) {  // see effective()
        pace->setTitle(tr("Speed: whole sentences, as there's no graphics card"));
        pace->setEnabled(false);
    }
    for (const auto& [label, value] : {std::pair{tr("Fastest: words may change"), captionear::Pace::fast},
                                       std::pair{tr("Balanced: words appear once settled"), captionear::Pace::steady},
                                       std::pair{tr("Steadiest: whole sentences"), captionear::Pace::sentences}}) {
        add_choice(pace, label, settings_.pace == value, [this, value = value] {
            change([=](Settings& s) { s.pace = value; });
            restart_if_on();
        });
    }

    auto* look = menu.addMenu(tr("Appearance"));
    for (const auto& [label, percent] :
         {std::pair{tr("Narrow"), 35}, std::pair{tr("Medium"), 50}, std::pair{tr("Wide"), 70}}) {
        add_choice(look, label, settings_.width_percent == percent,
                   [this, percent = percent] { change([=](Settings& s) { s.width_percent = percent; }); });
    }
    look->addSeparator();
    for (const int lines : {1, 2, 3, 5}) {
        add_choice(look, tr("%n line(s)", nullptr, lines), settings_.max_lines == lines,
                   [this, lines] { change([=](Settings& s) { s.max_lines = lines; }); });
    }
    look->addSeparator();
    add_choice(look, tr("Blurred glass"), settings_.glass,
               [this](bool checked) { change([=](Settings& s) { s.glass = checked; }); });
    look->addSeparator();
    for (const int seconds : {2, 3, 5, 8}) {
        add_choice(look, tr("Clear after %n second(s)", nullptr, seconds), settings_.linger_seconds == seconds,
                   [this, seconds] { change([=](Settings& s) { s.linger_seconds = seconds; }); });
    }
    look->addSeparator();
    look->addAction(tr("Larger text"), this, [this] { Q_EMIT overlay_.text_size_step(1); });
    look->addAction(tr("Smaller text"), this, [this] { Q_EMIT overlay_.text_size_step(-1); });
    look->addSeparator();
    look->addAction(tr("Reset position"), this, [this] { change([](Settings& s) { s.anchor.reset(); }); });

    const auto keys = settings_.shortcut.toString(QKeySequence::NativeText);
    menu.addAction(keys.isEmpty() ? tr("Set shortcut…") : tr("Shortcut: %1…").arg(keys), this, &App::edit_shortcut);
    menu.addAction(tr("Models…"), this, [this] { models_window_.open_for(false, speech_model(), translation_model()); });
    add_choice(&menu, tr("Start on login"), autostart::enabled(), [this](bool checked) {
        if (const auto problem = autostart::set_enabled(checked); !problem.isEmpty())
            tray_.showMessage(tr("Couldn't change Start on login"), problem, QSystemTrayIcon::Warning);
    });
    menu.addSeparator();
    menu.addAction(tr("About %1").arg(QStringLiteral(APP_NAME)), this, [] { show_about(); });
    menu.addAction(tr("Quit"), qApp, &QApplication::quit);
}

void App::edit_shortcut() {
    (void)shortcut_.set({});  // so that the current keys can be typed
    QDialog dialog;
    dialog.setWindowTitle(tr("Shortcut"));
    dialog.setWindowIcon(icons::app());
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(tr("Press the keys that should show and hide subtitles:")));
    auto* edit = new QKeySequenceEdit(settings_.shortcut);
    layout->addWidget(edit);
    auto* problem_label = new QLabel;
    problem_label->setWordWrap(true);
    layout->addWidget(problem_label);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("OK"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto keys = edit->keySequence();
        const QKeySequence first = keys.isEmpty() ? QKeySequence() : QKeySequence(keys[0]);
        if (!first.isEmpty() && first[0].keyboardModifiers() == Qt::NoModifier &&
            !(first[0].key() >= Qt::Key_F1 && first[0].key() <= Qt::Key_F35)) {
#ifdef Q_OS_WIN
            problem_label->setText(tr("Add Ctrl, Alt or the Windows key, or you couldn't type that key any more."));
#else
            problem_label->setText(tr("Add Ctrl, Alt or Super, or you couldn't type that key any more."));
#endif
            return;
        }
        if (const auto problem = shortcut_.set(first); !problem.isEmpty()) {
            problem_label->setText(problem);
            return;
        }
        settings_.shortcut = first;
        settings_.save();
        dialog.accept();
    });
    edit->setFocus();
    if (dialog.exec() != QDialog::Accepted) (void)shortcut_.set(settings_.shortcut);
}

bool App::send_to_running(const QByteArray& command) {
    QLocalSocket socket;
    socket.connectToServer(command_socket());
    if (!socket.waitForConnected(500)) return false;
    let_others_come_forward();
    socket.write(command + '\n');
    return socket.waitForBytesWritten(500);
}

void App::listen_for_commands() {
    commands_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&commands_, &QLocalServer::newConnection, this, [this] {
        while (auto* socket = commands_.nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            const auto read = [this, socket] {
                while (socket->canReadLine()) run_command(socket->readLine(32).trimmed());
            };
            connect(socket, &QLocalSocket::readyRead, this, read);
            read();  // it may have arrived already
        }
    });
    if (!commands_.listen(command_socket())) {
        // Nobody answered at startup, so this was left behind by a crash.
        QLocalServer::removeServer(command_socket());
        commands_.listen(command_socket());
    }
}

void App::run_command(const QByteArray& command) {
    if (command == "show") set_on(true);
    else if (command == "toggle") set_on(!on_);
    else if (command == "quit") qApp->quit();
}
