#include "models_window.hpp"

#include "icons.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QFile>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace {

using captionear::ModelFile;
using captionear::SpeechModel;
using captionear::TranslationModel;

constexpr std::array kSpeechModels{SpeechModel::best, SpeechModel::small, SpeechModel::base};
constexpr std::array kModels{TranslationModel::best, TranslationModel::light};
constexpr int kTitleBar = 40;        // room for the one the desktop adds
constexpr int kShortestList = 120;
constexpr std::uint64_t kRoomForBestSpeech = 3'500'000'000;  // it takes 2.2 GB
constexpr std::uint64_t kRoomForBest = 10'000'000'000;  // everything takes 7.5 GB, and the desktop needs some too

QString size_text(qint64 bytes) { return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat); }

/// Such as "1.6 GB", or "1.2 GB left of 1.6 GB".
QString state_text(std::span<const ModelFile> files) {
    if (captionear::installed(files)) return QObject::tr("Installed");
    qint64 total = 0;
    qint64 present = 0;
    for (const auto& file : files) {
        total += static_cast<qint64>(file.size);
        present += ModelDownloader::present(file);
    }
    return present > total / 100 ? QObject::tr("%1 left of %2").arg(size_text(total - present), size_text(total)) : size_text(total);
}

QString time_text(double seconds) {
    if (seconds < 60) return QObject::tr("less than a minute left");
    const int minutes = static_cast<int>(std::ceil(seconds / 60));
    return minutes < 90 ? QObject::tr("about %n minute(s) left", nullptr, minutes) : QObject::tr("about %n hour(s) left", nullptr, (minutes + 30) / 60);
}

/// Only layouts with wrapping text in them have a height for a width.
int height_of(QLayout* layout, int width) {
    return layout->hasHeightForWidth() ? layout->totalHeightForWidth(width) : layout->totalMinimumSize().height();
}

QLabel* small_label(const QString& text) {
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    label->setForegroundRole(QPalette::PlaceholderText);
    return label;
}

}  // namespace

ModelsWindow::ModelsWindow() : downloader_(new ModelDownloader) {
    downloader_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, downloader_, &QObject::deleteLater);
    thread_.start();

    auto* window = new QVBoxLayout(this);
    window->setContentsMargins(22, 20, 22, 18);
    window->setSpacing(14);
    welcome_ = make_welcome();
    window->addWidget(welcome_);
    choices_ = new QScrollArea;
    choices_->setFrameShape(QFrame::NoFrame);
    choices_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    choices_->setWidgetResizable(true);
    window->addWidget(choices_);
    auto* list = new QWidget;
    auto* layout = new QVBoxLayout(list);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);

    auto* intro = new QLabel(tr("%1 works entirely on this PC, so it needs its models here. This is a one-time "
                                "download. Nothing you listen to is ever sent anywhere.")
                                 .arg(QStringLiteral(APP_NAME)));
    intro->setWordWrap(true);
    layout->addWidget(intro);

    suggestion_ = new QLabel;
    suggestion_->setWordWrap(true);
    suggestion_->hide();
    layout->addWidget(suggestion_);

    const auto add_row = [this](QGridLayout* grid, QButtonGroup* group, const QString& name, const QString& note) {
        const Row row{new QRadioButton(name), new QLabel, new QPushButton(tr("Remove"))};
        const int line = grid->rowCount();
        group->addButton(row.button);
        row.remove->setAutoDefault(false);  // Enter always means Download
        grid->addWidget(row.button, line, 0);
        grid->addWidget(row.state, line, 1, Qt::AlignRight);
        grid->addWidget(row.remove, line, 2);
        auto* text = small_label(note);
        text->setContentsMargins(24, 0, 0, 6);
        grid->addWidget(text, line + 1, 0, 1, 3);
        connect(row.button, &QRadioButton::clicked, this, &ModelsWindow::refresh);
        return row;
    };
    const auto add_grid = [layout](int indent) {
        auto* grid = new QGridLayout;
        grid->setContentsMargins(indent, 0, 0, 0);
        grid->setColumnStretch(0, 1);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(4);
        layout->addLayout(grid);
        return grid;
    };

    auto* speech_title = new QLabel(tr("<b>Speech recognition</b> writes down what is said, in about 100 languages."));
    speech_title->setWordWrap(true);
    layout->addWidget(speech_title);
    auto* speech_grid = add_grid(0);
    auto* speech_group = new QButtonGroup(this);
    speech_[0] = add_row(speech_grid, speech_group, tr("Best quality"),
                         tr("The fewest mistakes, even with noise. Needs a graphics card with 4 GB of memory or more."));
    speech_[1] = add_row(speech_grid, speech_group, tr("Small"),
                         tr("More mistakes, mostly in languages other than English. For older graphics cards, or a PC without "
                            "one, where subtitles come a few seconds late."));
    speech_[2] = add_row(speech_grid, speech_group, tr("Base"),
                         tr("The fastest, but only good with clear English. For slow PCs without a graphics card."));

    translation_ = new QCheckBox(tr("Translation"));
    auto bold = translation_->font();
    bold.setBold(true);
    translation_->setFont(bold);
    translation_->setChecked(true);
    layout->addWidget(translation_);
    auto* translation_grid = add_grid(24);
    auto* translation_group = new QButtonGroup(this);
    models_[0] = add_row(translation_grid, translation_group, tr("Best quality"),
                         tr("The most natural, and the safer choice for languages other than English. Needs a graphics card "
                            "with 10 GB or more."));
    models_[1] = add_row(translation_grid, translation_group, tr("Light"),
                         tr("Twice as fast, but often takes figures of speech literally. Needs a graphics card with 6 GB or "
                            "more. Without one, it adds up to 3 seconds."));

    for (std::size_t i = 0; i < speech_.size(); ++i) {
        const auto files = captionear::speech_models(kSpeechModels[i]);
        connect(speech_[i].button, &QRadioButton::clicked, this, [this, i, files] {
            if (captionear::installed(files)) Q_EMIT speech_chosen(kSpeechModels[i]);
        });
        connect(speech_[i].remove, &QPushButton::clicked, this, [this, i, files] { remove(files.back(), speech_[i].button->text()); });
    }
    for (std::size_t i = 0; i < models_.size(); ++i) {
        const auto files = captionear::translation_models(kModels[i]);
        connect(models_[i].button, &QRadioButton::clicked, this, [this, i, files] {
            if (captionear::installed(files)) Q_EMIT model_chosen(kModels[i]);
        });
        connect(models_[i].remove, &QPushButton::clicked, this, [this, i, files] { remove(files.back(), models_[i].button->text()); });
    }
    speech_[0].button->setChecked(true);
    models_[0].button->setChecked(true);

    bar_ = new QProgressBar;
    bar_->setRange(0, 1000);
    status_ = new QLabel;
    status_->setWordWrap(true);
    choices_->setWidget(list);
    window->addWidget(bar_);
    window->addWidget(status_);
    window->addStretch();

    auto* buttons = new QHBoxLayout;
    download_ = new QPushButton;
    download_->setDefault(true);
    close_ = new QPushButton;
    close_->setAutoDefault(false);
    choose_ = new QPushButton(tr("Choose models…"));
    choose_->setAutoDefault(false);
    connect(choose_, &QPushButton::clicked, this, [this] { show_welcome(false); });
    buttons->addWidget(choose_);
    buttons->addStretch();
    buttons->addWidget(close_);
    buttons->addWidget(download_);
    window->addLayout(buttons);
    setFixedWidth(540);

    connect(close_, &QPushButton::clicked, this, &QDialog::close);
    connect(translation_, &QCheckBox::toggled, also_translate_, &QCheckBox::setChecked);
    connect(also_translate_, &QCheckBox::toggled, translation_, &QCheckBox::setChecked);
    connect(translation_, &QCheckBox::toggled, this, &ModelsWindow::refresh);
    connect(download_, &QPushButton::clicked, this, [this] {
        if (!downloading_) return download();
        downloading_ = false;  // whatever it still reports from before no longer counts
        QMetaObject::invokeMethod(downloader_, &ModelDownloader::stop, Qt::QueuedConnection);
        refresh();
        status_->setText(tr("Paused. It will carry on from here."));
        Q_EMIT progressed();
    });

    connect(downloader_, &ModelDownloader::progress, this, [this](qint64 done, qint64 total, double speed) {
        if (!downloading_) return;
        const double part = total > 0 ? static_cast<double>(done) / static_cast<double>(total) : 0;
        const int percent = static_cast<int>(part * 100);
        const bool moved = std::exchange(percent_, percent) != percent;
        bar_->setRange(0, 1000);
        bar_->setValue(static_cast<int>(part * 1000));
        //: Such as "1.2 GB of 1.6 GB, 20 MB/s, about 5 minutes left".
        status_->setText(speed > 1000 ? tr("%1 of %2, %3/s, %4")
                                            .arg(size_text(done), size_text(total), size_text(static_cast<qint64>(speed)),
                                                 time_text(static_cast<double>(total - done) / speed))
                                      : tr("%1 of %2, waiting for the server…").arg(size_text(done), size_text(total)));
        if (moved) Q_EMIT progressed();
    });
    connect(downloader_, &ModelDownloader::checking, this, [this] {
        if (!downloading_) return;
        bar_->setRange(0, 0);  // busy
        status_->setText(tr("Checking the download…"));
    });
    connect(downloader_, &ModelDownloader::stopped, this, [this] {
        if (!downloading_) refresh();  // the last of it has been saved
    });
    connect(downloader_, &ModelDownloader::finished, this, [this] {
        if (!downloading_) return;
        downloading_ = false;
        refresh();
        if (welcoming_) {
            greeting_->setText(tr("You're all set"));
            about_->setText(tr("Play something, and its subtitles appear at the bottom of your screen. Move the mouse over them "
                               "to choose what to listen to, translate, or change how they look.<br><br>The ear in your "
                               "system tray turns them on and off."));
            status_->clear();
            show_welcome(true);
        } else {
            status_->setText(tr("Done. Everything is ready."));
        }
        Q_EMIT progressed();
        Q_EMIT speech_chosen(selected_speech());
        if (translation_->isChecked()) Q_EMIT model_chosen(selected());
        Q_EMIT installed();
    });
    connect(downloader_, &ModelDownloader::failed, this, [this](const QString& reason) {
        if (!downloading_) return;
        downloading_ = false;
        refresh();
        status_->setText(reason);
        Q_EMIT progressed();
        Q_EMIT failed(reason);
    });
}

QWidget* ModelsWindow::make_welcome() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(20, 14, 20, 6);
    layout->setSpacing(10);

    auto* picture = new QLabel;
    picture->setPixmap(icons::app().pixmap(112, 112));
    picture->setAlignment(Qt::AlignCenter);
    layout->addWidget(picture);

    greeting_ = new QLabel(tr("Welcome to %1").arg(QStringLiteral(APP_NAME)));
    greeting_->setAlignment(Qt::AlignCenter);
    auto large = greeting_->font();
    large.setPointSizeF(large.pointSizeF() * 2);
    large.setBold(true);
    greeting_->setFont(large);
    layout->addWidget(greeting_);

    about_ = new QLabel(tr("Live subtitles for anything your PC plays, or your microphone, translated if you like. It all "
                           "happens on this PC, so <b>nothing you listen to is ever sent anywhere</b>."));
    about_->setTextFormat(Qt::RichText);
    about_->setAlignment(Qt::AlignCenter);
    about_->setWordWrap(true);
    layout->addWidget(about_);
    layout->addSpacing(10);

    picked_ = small_label({});
    picked_->setAlignment(Qt::AlignCenter);
    layout->addWidget(picked_);
    also_translate_ = new QCheckBox;
    also_translate_->setChecked(true);
    layout->addWidget(also_translate_, 0, Qt::AlignCenter);
    return page;
}

void ModelsWindow::show_welcome(bool welcome) {
    welcoming_ = welcome;
    setWindowTitle(welcome ? tr("Welcome") : tr("Models"));
    welcome_->setVisible(welcome);
    choices_->setVisible(!welcome);
    refresh();
    resize(width(), minimumHeight());
}

ModelsWindow::~ModelsWindow() {
    thread_.quit();
    thread_.wait();
}

SpeechModel ModelsWindow::selected_speech() const {
    const auto row = std::ranges::find_if(speech_, [](const Row& each) { return each.button->isChecked(); });
    return row == speech_.end() ? SpeechModel::best : kSpeechModels[static_cast<std::size_t>(row - speech_.begin())];
}

TranslationModel ModelsWindow::selected() const {
    return models_[1].button->isChecked() ? TranslationModel::light : TranslationModel::best;
}

/// Everything the selected models consist of.
std::vector<ModelFile> ModelsWindow::wanted() const {
    const auto speech = captionear::speech_models(selected_speech());
    std::vector<ModelFile> files(speech.begin(), speech.end());
    if (translation_->isChecked()) {
        const auto translation = captionear::translation_models(selected());
        files.insert(files.end(), translation.begin(), translation.end());
    }
    return files;
}

/// For someone who has none yet.
void ModelsWindow::suggest(bool speech, bool translation) {
    if (!suggestion_->text().isEmpty()) return;  // once is enough: it's their choice after that
    const auto memory = captionear::gpu_memory();
    const auto& speech_row = speech_[memory >= kRoomForBestSpeech ? 0 : 1];
    const auto& translation_row = models_[memory >= kRoomForBest ? 0 : 1];
    if (speech) speech_row.button->setChecked(true);
    if (translation) translation_row.button->setChecked(true);
    if (memory == 0) {
        suggestion_->setText(tr("No graphics card was found, so subtitles will come a few seconds late. The models suggested "
                                "below suit that best."));
        picked_->setText(tr("First, a one-time download. No graphics card was found, so these are the models that suit your "
                            "processor. Subtitles will come a few seconds late."));
    } else {
        suggestion_->setText(tr("The models suggested below suit your graphics card, which has %1 of memory.")
                                 .arg(size_text(static_cast<qint64>(memory))));
        picked_->setText(tr("First, a one-time download, picked to suit your graphics card."));
    }
    suggestion_->show();
}

void ModelsWindow::open_for(bool translation, SpeechModel speech_model, TranslationModel translation_model, Asked asked) {
    if (!downloading_) {
        if (translation) translation_->setChecked(true);
        const bool any_speech = std::ranges::any_of(
            kSpeechModels, [](auto each) { return captionear::installed(captionear::speech_models(each)); });
        const bool any_translation = std::ranges::any_of(
            kModels, [](auto each) { return captionear::installed(captionear::translation_models(each)); });
        if (!any_speech || !any_translation) suggest(!any_speech, !any_translation);
        if (any_speech || asked == Asked::speech) speech_[static_cast<std::size_t>(speech_model)].button->setChecked(true);
        if (any_translation || asked == Asked::translation)
            models_[static_cast<std::size_t>(translation_model)].button->setChecked(true);
        status_->clear();
        show_welcome(!any_speech && asked == Asked::neither);
    }
    show();
    raise();
    activateWindow();
}

QString ModelsWindow::summary() const {
    return downloading_ ? tr("downloading models, %1%").arg(percent_) : QString();
}

void ModelsWindow::show_state(const Row& row, std::span<const ModelFile> files) {
    const auto model = files.last(1);  // what comes with it is tiny
    row.state->setText(state_text(model));
    // Copies that came with the source code aren't ours to delete.
    row.remove->setVisible(!downloading_ && model.front().installed() &&
                           model.front().path().parent_path() == captionear::model_folder());
}

void ModelsWindow::refresh() {
    const bool active = downloading_;
    for (std::size_t i = 0; i < speech_.size(); ++i) {
        show_state(speech_[i], captionear::speech_models(kSpeechModels[i]));
        speech_[i].button->setEnabled(!active);
    }
    bool either = false;
    for (std::size_t i = 0; i < models_.size(); ++i) {
        const auto files = captionear::translation_models(kModels[i]);
        show_state(models_[i], files);
        either = either || captionear::installed(files);
    }
    if (either) translation_->setChecked(true);
    translation_->setEnabled(!active && !either);
    for (const auto& row : models_) row.button->setEnabled(!active && translation_->isChecked());

    const bool speech = captionear::installed(captionear::speech_models(selected_speech()));
    const bool translation = captionear::installed(captionear::translation_models(selected()));
    const bool complete = speech && (translation || !translation_->isChecked());
    if (complete) suggestion_->hide();
    also_translate_->setText(tr("Include translation (%1)").arg(state_text(captionear::translation_models(selected()))));
    also_translate_->setEnabled(translation_->isEnabled());
    also_translate_->setVisible(!complete);
    picked_->setVisible(!complete);
    choose_->setVisible(welcoming_ && !active && !complete);
    bar_->setVisible(active);
    download_->setVisible(active || !complete);
    qint64 left = 0;
    for (const auto& file : wanted()) left += static_cast<qint64>(file.size) - ModelDownloader::present(file);
    //: %1 is a size, such as "1.6 GB".
    download_->setText(active ? tr("Pause") : tr("Download %1").arg(size_text(left)));
    close_->setText(active ? tr("Hide") : complete ? tr("Close") : tr("Not now"));

    fit_height();
}

/// High enough for everything, or else as high as the screen allows, with the
/// buttons always in sight.
void ModelsWindow::fit_height() {
    const auto margins = layout()->contentsMargins();
    const int list = height_of(choices_->widget()->layout(), width() - margins.left() - margins.right());
    choices_->setFixedHeight(list);
    // Text that wraps isn't counted in full until the window has been shown.
    layout()->activate();
    int height = height_of(layout(), width());
    const int too_much = height - (screen()->availableGeometry().height() - kTitleBar);
    if (welcoming_ || too_much <= 0) return setMinimumHeight(height);
    choices_->setFixedHeight(std::max(kShortestList, list - too_much));
    layout()->activate();
    height = height_of(layout(), width());
    setMinimumHeight(height);
    if (this->height() > height) resize(width(), height);
}

void ModelsWindow::download() {
    const auto files = wanted();
    downloading_ = true;
    status_->setText(tr("Connecting…"));
    bar_->setValue(0);
    refresh();
    QMetaObject::invokeMethod(downloader_, [this, files] { downloader_->start(files); }, Qt::QueuedConnection);
}

void ModelsWindow::remove(const ModelFile& file, const QString& name) {
    // Our own buttons: Qt's are only translated if Qt's translations are there.
    QMessageBox question(QMessageBox::Question, windowTitle(),
                         tr("Remove the “%1” model and free %2? You can download it again later.")
                             .arg(name, size_text(static_cast<qint64>(file.size))),
                         QMessageBox::NoButton, this);
    const auto* yes = question.addButton(tr("Remove"), QMessageBox::AcceptRole);
    question.setDefaultButton(question.addButton(tr("Cancel"), QMessageBox::RejectRole));
    question.exec();
    if (question.clickedButton() != yes) return;
    QFile model(QString::fromStdString(file.path().string()));
    const bool gone = model.remove();
    // refresh() checks it again if the other one is there.
    if (std::ranges::none_of(kModels, [](auto each) { return captionear::installed(captionear::translation_models(each)); }))
        translation_->setChecked(false);
    refresh();
    status_->setText(gone ? tr("Removed.") : tr("Can't remove it: %1.").arg(model.errorString()));
    Q_EMIT removed();
}
