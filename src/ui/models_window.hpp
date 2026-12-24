#pragma once

#include "model_downloader.hpp"

#include <QDialog>
#include <QThread>

#include <array>
#include <span>
#include <vector>

class QCheckBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QScrollArea;

/// Where the models are downloaded and removed. Closing it leaves a download
/// running. Someone who has none yet is welcomed first, with models already
/// picked for them.
class ModelsWindow : public QDialog {
    Q_OBJECT
public:
    ModelsWindow();
    ~ModelsWindow() override;

    /// Which of the models, if any, the user has just asked for by name.
    enum class Asked { neither, speech, translation };

    /// `translation`: suggest downloading that as well. The models are the ones
    /// to select. Where none is installed, that's only a default and gives way
    /// to a suggestion, unless it was asked for.
    void open_for(bool translation, captionear::SpeechModel speech_model, captionear::TranslationModel translation_model,
                  Asked asked = Asked::neither);

    /// Whether this is someone's first time here.
    [[nodiscard]] bool welcoming() const { return welcoming_; }
    /// For a tooltip; empty when nothing is being downloaded.
    [[nodiscard]] QString summary() const;

Q_SIGNALS:
    void installed();  // everything asked for is there now
    void removed();
    void speech_chosen(captionear::SpeechModel model);     // it is installed
    void model_chosen(captionear::TranslationModel model);  // it is installed
    void progressed();
    void failed(const QString& reason);

private:
    [[nodiscard]] QWidget* make_welcome();
    /// Either the welcome or the full choice of models.
    void show_welcome(bool welcome);
    void refresh();
    void fit_height();
    void download();
    void remove(const captionear::ModelFile& file, const QString& name);
    void suggest(bool speech, bool translation);
    [[nodiscard]] captionear::SpeechModel selected_speech() const;
    [[nodiscard]] captionear::TranslationModel selected() const;
    [[nodiscard]] std::vector<captionear::ModelFile> wanted() const;

    /// One model that can be chosen.
    struct Row {
        QRadioButton* button = nullptr;
        QLabel* state = nullptr;
        QPushButton* remove = nullptr;
    };
    void show_state(const Row& row, std::span<const captionear::ModelFile> files);

    QThread thread_;
    ModelDownloader* downloader_;  // lives on thread_
    bool downloading_ = false;
    bool welcoming_ = false;
    QWidget* welcome_;
    QLabel* greeting_;
    QLabel* about_;
    QLabel* picked_;               // what will be downloaded, and why
    QCheckBox* also_translate_;    // the same choice as translation_
    QPushButton* choose_;
    QScrollArea* choices_;         // scrolls where the screen is too short for it
    std::array<Row, 3> speech_{};  // in the order of captionear::SpeechModel
    QCheckBox* translation_;
    std::array<Row, 2> models_{};  // in the order of captionear::TranslationModel
    QLabel* suggestion_;
    QLabel* status_;
    QProgressBar* bar_;
    QPushButton* download_;
    QPushButton* close_;
    int percent_ = 0;
};
