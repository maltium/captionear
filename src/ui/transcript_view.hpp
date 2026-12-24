#pragma once

#include <QFont>
#include <QPainter>
#include <QString>

#include <memory>

class QTextLayout;

/// The last few lines of captions as one flowing text: finished sentences,
/// then the live draft. Older lines scroll off the top.
class TranscriptView {
public:
    TranscriptView();
    ~TranscriptView();

    void add_final(const QString& text);
    /// The first `stable` characters have settled; the rest is drawn fainter.
    void set_draft(const QString& text, qsizetype stable);
    void clear();
    [[nodiscard]] bool empty() const { return finished_.isEmpty() && draft_.isEmpty(); }

    /// Wraps the text and returns the height it needs.
    int lay_out(const QFont& font, int width, int max_lines);
    /// How far the last lay_out() moved the lines up that were already there.
    [[nodiscard]] int moved_up() const { return moved_up_; }

    /// `slide` is how far the lines still have to go to their places, and
    /// `covered` how much of the height at the top isn't in use yet.
    void paint(QPainter& painter, QPointF top_left, int slide = 0, int covered = 0) const;

private:
    QString finished_;
    QString draft_;
    qsizetype stable_ = 0;
    std::unique_ptr<QTextLayout> layout_;
    int first_line_ = 0;
    int moved_up_ = 0;
    int full_height_ = 0;  // of all lines that are still kept, or 0 if there were none
    int width_ = 0;
    QFont font_;
};
