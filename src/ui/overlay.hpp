#pragma once

#include "backdrop.hpp"
#include "settings.hpp"
#include "transcript_view.hpp"

#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

class QToolButton;

/// The subtitles on screen: transparent, always on top, never takes focus.
/// Unlocked, it can be dragged and shows buttons under the mouse. Locked, the
/// mouse goes straight through to whatever is behind.
class Overlay : public QWidget {
    Q_OBJECT
public:
    Overlay();

    void apply(const Settings& settings);
    void set_source_name(const QString& name);
    /// The buttons stay for as long as a menu that belongs to them is open.
    void set_menu_open(bool open);

    /// A short message shown while there are no captions. Transient ones
    /// disappear after a few seconds, and all of them once captions arrive.
    void show_message(const QString& message, bool transient);
    void clear_message();
    /// Shown with a moving indicator until called again with nothing. Goes
    /// before other messages, but captions go before this.
    void set_loading(const QString& what);
    /// The main captions, and optionally smaller ones above them in the
    /// language being spoken.
    enum class Line { main, original };
    void add_final(Line line, const QString& text);
    void set_draft(Line line, const QString& text, qsizetype stable);
    /// Text stays while someone is speaking, even if there is nothing new to
    /// show yet, and makes way for new text only after a real pause.
    void set_speaking(bool speaking);
    void clear();

Q_SIGNALS:
    void moved(QPoint anchor);
    void text_size_step(int step);
    void source_menu_wanted(QPoint position);
    void menu_wanted(QPoint position);
    void lock_wanted();
    void close_wanted();
    void translate_menu_wanted(QPoint position);

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void start_afresh_after_pause(Line line);
    void clear_if_quiet();
    [[nodiscard]] int hold_left() const;
    void text_changed();
    [[nodiscard]] int max_lines() const;
    void update_layout();
    void update_input();
    void update_backdrop();
    void cover_backdrop();
    [[nodiscard]] QPoint default_anchor() const;
    [[nodiscard]] QSize window_size(const QSize& content, const QRect& screen);
    void paint_shadow(QPainter& painter, const QRect& box);

    Settings settings_;
    [[nodiscard]] TranscriptView& view(Line line) { return line == Line::main ? transcript_ : original_; }
    [[nodiscard]] bool& after_pause(Line line) { return line == Line::main ? main_after_pause_ : original_after_pause_; }
    [[nodiscard]] bool has_text() const { return !transcript_.empty() || !original_.empty(); }

    Backdrop backdrop_{*this};
    TranscriptView transcript_;
    TranscriptView original_;
    bool speaking_ = false;
    QElapsedTimer quiet_since_;  // invalid until someone has spoken
    QElapsedTimer changed_at_;   // when text last arrived
    bool main_after_pause_ = false;  // the next text follows a pause, so it replaces what's there
    bool original_after_pause_ = false;
    int main_height_ = 0;
    int original_height_ = 0;  // including the gap below it

    /// When a line is added, everything above it moves up. These are the
    /// distances still to go, in pixels: at the start of the animation, or now.
    struct Slide {
        int main = 0;       // the lines of the main captions
        int original = 0;   // and of the others, within their own space
        int main_grew = 0;  // the space for the main captions
        int box_grew = 0;   // the whole box
    };
    void slide_up(const Slide& further);
    void place_controls();
    [[nodiscard]] Slide to_go() const;
    Slide slide_from_;
    QVariantAnimation slide_;
    QString message_;
    QString loading_;
    QTimer loading_slowly_;
    QVariantAnimation spinner_;
    [[nodiscard]] const QString& shown_message() const { return loading_.isEmpty() ? message_ : loading_; }
    [[nodiscard]] int spinner_space() const;

    QWidget* controls_;
    QToolButton* source_button_;
    QToolButton* translate_button_ = nullptr;
    QRect box_;  // the dark background behind the text
    /// The box and the buttons, on the screen. The window is larger, with room
    /// for more text and a shadow, because resizing it can leave traces of old
    /// pictures. The mouse only notices this part.
    QRect content_;
    QSize window_size_;       // so far the largest needed
    QRect window_screen_;     // and the screen that was for
    bool see_through_ = false;  // otherwise the window has to fit the content
    QImage shadow_;
    QSize shadow_for_;  // the size of box that shadow_ belongs to
    bool resting_ = false;  // nothing to say, so box_ is only a handle to find the buttons by
    QPoint anchor_;
    std::optional<QPoint> drag_offset_;
    bool menu_open_ = false;
    QTimer mouse_gone_;  // see leaveEvent()
    QTimer clear_timer_;
    int reading_ms_ = 0;  // for a sentence that appeared all at once
    QTimer message_timer_;
};
