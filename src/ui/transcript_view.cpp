#include "transcript_view.hpp"

#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>

namespace {

/// Chinese and Japanese don't put spaces between sentences.
QString joined(const QString& before, const QString& after) {
    if (before.isEmpty() || after.isEmpty()) return before + after;
    const auto script = before.back().script();
    const bool no_space = script == QChar::Script_Han || script == QChar::Script_Hiragana ||
                          script == QChar::Script_Katakana ||
                          (before.back().unicode() >= 0x3000 && before.back().unicode() <= 0x303F) ||
                          (before.back().unicode() >= 0xFF00 && before.back().unicode() <= 0xFFEF);
    return no_space ? before + after : before + QLatin1Char(' ') + after;
}

}  // namespace

TranscriptView::TranscriptView() = default;
TranscriptView::~TranscriptView() = default;

void TranscriptView::add_final(const QString& text) {
    finished_ = joined(finished_, text);
    draft_.clear();
    stable_ = 0;
}

void TranscriptView::set_draft(const QString& text, qsizetype stable) {
    draft_ = text;
    stable_ = std::clamp<qsizetype>(stable, 0, text.size());
}

void TranscriptView::clear() {
    finished_.clear();
    draft_.clear();
    stable_ = 0;
    layout_.reset();
    full_height_ = 0;
}

int TranscriptView::lay_out(const QFont& font, int width, int max_lines) {
    layout_.reset();
    moved_up_ = 0;
    const int height_before = width == width_ && font == font_ ? full_height_ : 0;
    width_ = width;
    font_ = font;
    full_height_ = 0;
    if (empty()) return 0;
    const auto text = joined(finished_, draft_);
    layout_ = std::make_unique<QTextLayout>(text, font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout_->setTextOption(option);
    if (!draft_.isEmpty()) {
        QTextLayout::FormatRange unsettled;
        unsettled.length = static_cast<int>(draft_.size() - stable_);
        unsettled.start = static_cast<int>(text.size()) - unsettled.length;
        unsettled.format.setForeground(QColor(255, 255, 255, 165));
        layout_->setFormats({unsettled});
    }

    const bool from_right = text.isRightToLeft();  // Arabic and Hebrew
    qreal height = 0;
    layout_->beginLayout();
    for (auto line = layout_->createLine(); line.isValid(); line = layout_->createLine()) {
        line.setLineWidth(width);
        line.setPosition({from_right ? width - line.naturalTextWidth() : 0, height});
        height += std::ceil(line.height());
    }
    layout_->endLayout();
    if (layout_->lineCount() == 0) return 0;

    first_line_ = std::max(0, layout_->lineCount() - max_lines);
    const auto top = layout_->lineAt(first_line_).y();
    full_height_ = static_cast<int>(height);
    if (height_before > 0) moved_up_ = full_height_ - height_before;

    // Forget what scrolled off long ago. Cutting exactly at a line break means
    // the remaining text wraps the same way, so nothing jumps.
    if (constexpr int spare = 10; first_line_ > spare) {
        const auto first_kept = layout_->lineAt(first_line_ - spare);
        if (const auto cut = first_kept.textStart(); cut < finished_.size()) {
            finished_.remove(0, cut);
            full_height_ -= static_cast<int>(first_kept.y());
        }
    }
    return static_cast<int>(height - top);
}

void TranscriptView::paint(QPainter& painter, QPointF top_left, int slide, int covered) const {
    if (!layout_ || layout_->lineCount() == 0) return;
    const auto top = layout_->lineAt(first_line_).y();
    const auto bottom = layout_->boundingRect().bottom();
    const QRectF area(top_left + QPointF(-6, covered), QSizeF(width_ + 12, bottom - top + 2 - covered));
    const auto origin = top_left + QPointF(0, slide - top);
    painter.save();
    painter.setPen(Qt::white);
    // Lines on their way out are above the first one, and fade as they go.
    const auto leaving = std::clamp<qreal>(top_left.y() + slide - area.top(), 0, area.height());
    if (leaving > 0 && first_line_ > 0) {
        const auto opacity = painter.opacity();
        painter.setOpacity(opacity * std::min(1.0, slide / layout_->lineAt(first_line_).height()));
        painter.setClipRect(QRectF(area.topLeft(), QSizeF(area.width(), leaving)));
        layout_->draw(&painter, origin);
        painter.setOpacity(opacity);
    }
    painter.setClipRect(area.adjusted(0, leaving, 0, 0));
    layout_->draw(&painter, origin);
    painter.restore();
}
