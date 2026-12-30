#include "overlay.hpp"

#include "desktop.hpp"

#include <QContextMenuEvent>
#include <QCursor>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace {

constexpr int kGap = 6;
constexpr QSize kHandleArea{120, 18};  // what the mouse can find while resting
constexpr QSize kHandle{64, 5};        // what is drawn of it
constexpr int kNewSentenceGapMs = 1500;
constexpr int kNoticedAfterMs = 500;    // the end of speech is only known after this much quiet
constexpr int kMaxHoldMs = 15000;       // longer than any one stretch of speech, but music can pass for speech forever
constexpr int kReadingMsPerChar = 60;   // about the pace film subtitles allow
constexpr int kMaxReadingMs = 10000;
constexpr int kLinesForSentences = 4;   // a whole sentence at once needs room
constexpr int kMessageMs = 4000;
constexpr int kSlowLoadingMs = 5000;
constexpr int kSlideMs = 220;
constexpr int kMaxSourceWidth = 180;  // microphones can have very long names
constexpr int kMouseGoneMs = 200;
constexpr int kShadowMargin = 28;       // beyond this it has faded out
constexpr int kShadowDrop = 6;          // as if lit from above
constexpr double kShadowBlur = 9.0;     // standard deviation
constexpr double kShadowDarkness = 0.35;

QFont caption_font(int size) {
#ifdef Q_OS_WIN
    QFont font(QStringLiteral("Segoe UI"));
#else
    QFont font(QStringLiteral("Noto Sans"));
#endif
    font.setPixelSize(size);
    font.setWeight(QFont::Medium);
    return font;
}

QFont original_font(int size) { return caption_font(std::max(12, size * 7 / 10)); }

/// Drawn rather than typed, so they don't depend on which fonts there are.
/// `draw` works on a 16 by 16 grid, whatever the size.
QIcon drawn_icon(void (*draw)(QPainter&), int size) {
    QIcon icon;
    for (const int scale : {1, 2, 3}) {
        QPixmap pixmap(size * scale, size * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(size / 16.0, size / 16.0);
        draw(painter);
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

void draw_dots(QPainter& painter) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    for (const double x : {3.0, 8.0, 13.0}) painter.drawEllipse(QPointF(x, 8), 1.6, 1.6);
}

void draw_cross(QPainter& painter) {
    painter.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(3.5, 3.5), QPointF(12.5, 12.5));
    painter.drawLine(QPointF(12.5, 3.5), QPointF(3.5, 12.5));
}

/// The usual sign for translation: a Chinese character next to a letter.
void draw_translate(QPainter& painter) {
    painter.setPen(QPen(Qt::white, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawLine(QPointF(5, 1.2), QPointF(5, 3));
    painter.drawLine(QPointF(1, 3.1), QPointF(9, 3.1));
    QPainterPath strokes(QPointF(7.4, 3.1));
    strokes.quadTo(6.4, 7.4, 1.4, 10);
    strokes.moveTo(2.9, 5.2);
    strokes.quadTo(4.2, 7.8, 6.6, 9.2);
    painter.drawPath(strokes);
    painter.drawPolyline(QPolygonF({{7.8, 15}, {11.4, 6.8}, {15, 15}}));
    painter.drawLine(QPointF(9.1, 12.3), QPointF(13.7, 12.3));
}

/// The same letter in two sizes, side by side: the usual sign for text size.
/// Both stand on the same line.
void draw_letter(QPainter& painter, double height) {
    constexpr double kBase = 13.2;
    const double half = height * 0.42;
    const double bar = height * 0.34;                // how far up the crossbar is
    const double reach = half * (1 - bar / height);  // and how wide the letter is there
    painter.setPen(QPen(Qt::white, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPolyline(QPolygonF({{8 - half, kBase}, {8, kBase - height}, {8 + half, kBase}}));
    painter.drawLine(QPointF(8 - reach, kBase - bar), QPointF(8 + reach, kBase - bar));
}

void draw_small_letter(QPainter& painter) { draw_letter(painter, 6.6); }
void draw_large_letter(QPainter& painter) { draw_letter(painter, 10.8); }

void draw_padlock(QPainter& painter) {
    painter.setPen(QPen(Qt::white, 1.5, Qt::SolidLine, Qt::RoundCap));
    painter.setBrush(Qt::NoBrush);
    QPainterPath shackle(QPointF(5.1, 7));
    shackle.lineTo(5.1, 5);
    shackle.arcTo(QRectF(5.1, 2.1, 5.8, 5.8), 180, -180);
    shackle.lineTo(10.9, 7);
    painter.drawPath(shackle);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawRoundedRect(QRectF(3, 7, 10, 7), 1.6, 1.6);
}

/// The shadow of a rectangle this big, with kShadowMargin around it. Blurring a
/// rectangle comes down to blurring its width and its height.
QImage shadow_of(const QSize& box) {
    const auto blurred = [](int length) {
        std::vector<double> result(static_cast<std::size_t>(length + 2 * kShadowMargin));
        const auto edge = [](double distance) { return std::erf(distance / (kShadowBlur * std::sqrt(2.0))); };
        for (std::size_t i = 0; i < result.size(); ++i) {
            const double at = static_cast<double>(i) + 0.5 - kShadowMargin;
            result[i] = (edge(at) - edge(at - length)) / 2;
        }
        return result;
    };
    const auto across = blurred(box.width());
    const auto down = blurred(box.height());
    QImage image(static_cast<int>(across.size()), static_cast<int>(down.size()), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < image.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        const double row = down[static_cast<std::size_t>(y)] * kShadowDarkness * 255;
        for (std::size_t x = 0; x < across.size(); ++x) line[x] = qRgba(0, 0, 0, static_cast<int>(std::lround(row * across[x])));
    }
    return image;
}

}  // namespace

Overlay::Overlay()
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus),
      controls_(new QWidget(this)),
      source_button_(new QToolButton(controls_)) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle(QStringLiteral(APP_NAME));
    setCursor(Qt::SizeAllCursor);

    controls_->setCursor(Qt::ArrowCursor);
    controls_->setObjectName(QStringLiteral("controls"));
    controls_->setAttribute(Qt::WA_StyledBackground);
    controls_->setStyleSheet(QStringLiteral(
        "#controls { background: rgba(20,20,22,235); border-radius: 8px; }"
        "QToolButton { color: white; background: transparent; border: none; border-radius: 6px; padding: 5px 10px; }"
        "#close { padding: 5px 6px; }"
        "#text_size { background: rgba(255,255,255,22); border-radius: 6px; }"
        "#text_size QToolButton { padding: 5px 7px; }"
        "QToolButton:hover { background: rgba(255,255,255,45); }"
        "QToolButton:checked { background: rgba(53,132,228,200); }"
        "QToolButton:pressed { background: rgba(255,255,255,75); }"));
    auto* row = new QHBoxLayout(controls_);
    row->setContentsMargins(6, 5, 6, 5);
    row->setSpacing(8);
    source_button_->setToolTip(tr("Choose what to listen to"));
    row->addWidget(source_button_);
    connect(source_button_, &QToolButton::clicked, this, [this] {
        Q_EMIT source_menu_wanted(source_button_->mapToGlobal(QPoint(0, source_button_->height())));
    });
    const auto use_icon = [](QToolButton* button, void (*draw)(QPainter&), int size) {
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);  // the text stays for screen readers
        button->setIcon(drawn_icon(draw, size));
        button->setIconSize({size, size});
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);  // as tall as the others
    };
    const auto add = [&](const QString& text, const QString& tip, auto action) {
        auto* button = new QToolButton(controls_);
        button->setText(text);
        button->setToolTip(tip);
        connect(button, &QToolButton::clicked, this, action);
        row->addWidget(button);
        return button;
    };
    translate_button_ = add({}, {}, [] {});  // named in apply()
    translate_button_->setCheckable(true);
    use_icon(translate_button_, draw_translate, 18);
    connect(translate_button_, &QToolButton::clicked, this, [this] {
        translate_button_->toggle();  // it shows whether translation is on, which only the menu changes
        Q_EMIT translate_menu_wanted(translate_button_->mapToGlobal(QPoint(0, translate_button_->height())));
    });
    // Two halves of one control.
    auto* text_size = new QWidget(controls_);
    text_size->setObjectName(QStringLiteral("text_size"));
    text_size->setAttribute(Qt::WA_StyledBackground);
    auto* halves = new QHBoxLayout(text_size);
    halves->setContentsMargins(0, 0, 0, 0);
    halves->setSpacing(0);
    auto* smaller = add(tr("Smaller text"), tr("Smaller text"), [this] { Q_EMIT text_size_step(-1); });
    use_icon(smaller, draw_small_letter, 18);
    halves->addWidget(smaller);
    auto* larger = add(tr("Larger text"), tr("Larger text"), [this] { Q_EMIT text_size_step(1); });
    use_icon(larger, draw_large_letter, 18);
    halves->addWidget(larger);
    row->addWidget(text_size);
    auto* lock = add(tr("Lock"), tr("Let clicks pass through. Unlock from the tray icon."), [this] { Q_EMIT lock_wanted(); });
    use_icon(lock, draw_padlock, 16);
    auto* menu = add(tr("More"), tr("All options"), [] {});
    use_icon(menu, draw_dots, 16);
    connect(menu, &QToolButton::clicked, this,
            [this, menu] { Q_EMIT menu_wanted(menu->mapToGlobal(QPoint(0, menu->height()))); });
    auto* close = add(tr("Close"), tr("Stop listening and hide"), [this] { Q_EMIT close_wanted(); });
    close->setObjectName(QStringLiteral("close"));
    use_icon(close, draw_cross, 12);
    controls_->hide();

    connect(&backdrop_, &Backdrop::changed, this, [this] { update(box_); });

    slide_.setStartValue(1.0);
    slide_.setEndValue(0.0);
    slide_.setDuration(kSlideMs);
    slide_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&slide_, &QVariantAnimation::valueChanged, this, [this] {
        place_controls();
        cover_backdrop();
        update();
    });

    clear_timer_.setSingleShot(true);
    connect(&clear_timer_, &QTimer::timeout, this, &Overlay::clear_if_quiet);
    spinner_.setStartValue(0.0);
    spinner_.setEndValue(360.0);
    spinner_.setDuration(1000);
    spinner_.setLoopCount(-1);
    connect(&spinner_, &QVariantAnimation::valueChanged, this, [this] {
        if (!has_text()) update(box_);
    });
    loading_slowly_.setSingleShot(true);
    connect(&loading_slowly_, &QTimer::timeout, this, [this] {
        loading_ = tr("Still getting ready. This takes longest the first time.");
        update_layout();
    });

    mouse_gone_.setSingleShot(true);
    mouse_gone_.setInterval(kMouseGoneMs);
    connect(&mouse_gone_, &QTimer::timeout, this, [this] {
        if (drag_offset_ || menu_open_) return;
        controls_->hide();
        update_layout();
    });

    message_timer_.setSingleShot(true);
    connect(&message_timer_, &QTimer::timeout, this, [this] {
        if (!loading_.isEmpty()) return message_timer_.start(kMessageMs);  // nobody has seen it yet
        message_.clear();
        update_layout();
    });
}

void Overlay::apply(const Settings& settings) {
    settings_ = settings;
    window_size_ = {};
    const bool translating = settings.translation != Settings::Translation::off;
    const auto into = language_name(settings.translate_into);
    translate_button_->setChecked(translating);
    translate_button_->setToolButtonStyle(translating ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
    translate_button_->setText(translating ? QStringLiteral(" %1  ▾").arg(into) : tr("Translate"));
    //: %1 is a language, such as "German".
    translate_button_->setToolTip(translating ? tr("Translating into %1").arg(into) : tr("Translate"));
    anchor_ = settings.anchor.value_or(default_anchor());
    // The screen it was on may be gone.
    if (!QGuiApplication::screenAt(anchor_ - QPoint(0, 1))) anchor_ = default_anchor();
    update_input();
    update_layout();
}

void Overlay::set_source_name(const QString& name) {
    const auto short_name = source_button_->fontMetrics().elidedText(name, Qt::ElideRight, kMaxSourceWidth);
    source_button_->setText(short_name + QStringLiteral("  ▾"));
    update_layout();
}

void Overlay::set_menu_open(bool open) {
    menu_open_ = open;
    const auto mouse = mapFromGlobal(QCursor::pos());
    const bool over_us = controls_->geometry().contains(mouse) || box_.contains(mouse);
    if (!open && !over_us) controls_->hide();  // the mouse left while the menu was open
    update_layout();
}

void Overlay::show_message(const QString& message, bool transient) {
    message_ = message;
    if (transient) message_timer_.start(kMessageMs);
    else message_timer_.stop();
    update_layout();
}

void Overlay::set_loading(const QString& what) {
    if (what == loading_) return;
    if (what.isEmpty()) {
        loading_slowly_.stop();
        spinner_.stop();
        if (message_timer_.isActive()) message_timer_.start(kMessageMs);  // it can only be read from now on
    } else if (loading_.isEmpty()) {
        loading_slowly_.start(kSlowLoadingMs);
        spinner_.start();
    } else if (!loading_slowly_.isActive()) {
        return;  // already explaining why it takes so long
    }
    loading_ = what;
    update_layout();
}

/// To the left of the message, as wide as the text is high.
int Overlay::spinner_space() const { return loading_.isEmpty() ? 0 : std::max(14, settings_.text_size * 2 / 3) * 3 / 2; }

void Overlay::clear_message() {
    message_.clear();
    message_timer_.stop();
    update_layout();
}

void Overlay::add_final(Line line, const QString& text) {
    if (!text.isEmpty()) start_afresh_after_pause(line);
    view(line).add_final(text);
    // Other paces show the words as they come, so they have mostly been read.
    const bool all_at_once = settings_.pace == captionear::Pace::sentences;
    reading_ms_ = all_at_once ? std::min(static_cast<int>(text.size()) * kReadingMsPerChar, kMaxReadingMs) : 0;
    if (text.isEmpty()) {  // only takes back a draft, so it's no reason to stay up longer
        update_layout();
        return;
    }
    text_changed();
}

void Overlay::set_draft(Line line, const QString& text, qsizetype stable) {
    start_afresh_after_pause(line);
    view(line).set_draft(text, stable);
    text_changed();
}

void Overlay::clear() {
    transcript_.clear();
    original_.clear();
    clear_timer_.stop();
    update_layout();
}

/// Sentences spoken in one go flow together. After a pause, the previous one
/// has been read and would only be in the way of the next.
void Overlay::start_afresh_after_pause(Line line) {
    if (!std::exchange(after_pause(line), false)) return;
    if (!changed_at_.isValid() || changed_at_.hasExpired(reading_ms_)) view(line).clear();
}

void Overlay::set_speaking(bool speaking) {
    if (std::exchange(speaking_, speaking) == speaking) return;
    if (speaking) {
        const bool pause = quiet_since_.isValid() && quiet_since_.hasExpired(kNewSentenceGapMs - kNoticedAfterMs);
        if (pause) main_after_pause_ = original_after_pause_ = true;
    } else {
        quiet_since_.start();
        // The usual time counts from here, unless there's longer to go anyway.
        const int linger = std::min(settings_.linger_seconds * 1000, hold_left());
        if (has_text()) clear_timer_.start(std::max(linger, reading_ms_ - static_cast<int>(changed_at_.elapsed())));
    }
}

/// How much longer speech alone may keep the text there.
int Overlay::hold_left() const {
    if (!changed_at_.isValid()) return 0;
    return static_cast<int>(std::max<qint64>(0, kMaxHoldMs - changed_at_.elapsed()));
}

void Overlay::clear_if_quiet() {
    if (const int left = hold_left(); speaking_ && left > 0) clear_timer_.start(left);
    else clear();
}

void Overlay::text_changed() {
    changed_at_.start();
    clear_timer_.start(std::max(settings_.linger_seconds * 1000, reading_ms_));
    clear_message();  // or it would be back at the next pause
}

int Overlay::max_lines() const {
    return settings_.pace == captionear::Pace::sentences ? std::max(settings_.max_lines, kLinesForSentences) : settings_.max_lines;
}

QPoint Overlay::default_anchor() const {
    const auto area = QGuiApplication::primaryScreen()->availableGeometry();
    return {area.center().x(), area.bottom() - area.height() / 14};
}

Overlay::Slide Overlay::to_go() const {
    if (slide_.state() != QAbstractAnimation::Running) return {};
    const auto part = [left = slide_.currentValue().toDouble()](int from) { return static_cast<int>(std::lround(from * left)); };
    return {part(slide_from_.main), part(slide_from_.original), part(slide_from_.main_grew), part(slide_from_.box_grew)};
}

/// Carries on from wherever a slide that is still going has got to. Moving down
/// happens at once: that's a correction, or the text has gone.
void Overlay::slide_up(const Slide& further) {
    if (further.main == 0 && further.original == 0 && further.main_grew == 0 && further.box_grew == 0) return;
    const auto now = to_go();
    slide_from_ = {std::max(0, now.main + further.main), std::max(0, now.original + further.original),
                   std::max(0, now.main_grew + further.main_grew), std::max(0, now.box_grew + further.box_grew)};
    slide_.stop();
    if (slide_from_.main > 0 || slide_from_.original > 0 || slide_from_.main_grew > 0 || slide_from_.box_grew > 0) slide_.start();
}

/// The buttons sit on top of the box, so they go up with it.
void Overlay::place_controls() {
    if (controls_->isVisibleTo(this)) {
        const auto space = content_.translated(-geometry().topLeft());
        controls_->move(space.left() + (space.width() - controls_->width()) / 2, space.top() + (menu_open_ ? 0 : to_go().box_grew));
    }
}

/// Enough for as much text as the settings allow, so that it rarely has to grow.
QSize Overlay::window_size(const QSize& content, const QRect& screen) {
    if (std::exchange(window_screen_, screen) != screen) window_size_ = {};
    const auto lines = [this](const QFont& font) { return max_lines() * (QFontMetrics(font).height() + 1); };
    const int pad_y = settings_.text_size / 3;
    const QSize expected(std::max(screen.width() * settings_.width_percent / 100, controls_->sizeHint().width()),
                         lines(caption_font(settings_.text_size)) + lines(original_font(settings_.text_size)) + 3 * pad_y + kGap +
                             controls_->sizeHint().height());
    const QSize margin(2 * kShadowMargin, 2 * kShadowMargin);
    window_size_ = window_size_.expandedTo(expected + margin).expandedTo(content + margin).boundedTo(screen.size());
    return window_size_;
}

void Overlay::update_layout() {
    const auto* screen = QGuiApplication::screenAt(anchor_ - QPoint(0, 1));
    if (!screen) screen = QGuiApplication::primaryScreen();
    const auto area = screen->geometry();

    const int pad_x = settings_.text_size * 2 / 3;
    const int pad_y = settings_.text_size / 3;
    QSize box;
    const QSize box_before = main_height_ + original_height_ > 0 ? box_.size() : QSize();
    const int main_height_before = main_height_;
    main_height_ = 0;
    original_height_ = 0;
    resting_ = !has_text() && shown_message().isEmpty();
    if (has_text()) {
        // Fixed width, so the box doesn't jump about as words arrive.
        const int width = area.width() * settings_.width_percent / 100;
        main_height_ = transcript_.lay_out(caption_font(settings_.text_size), width - 2 * pad_x, max_lines());
        original_height_ = original_.lay_out(original_font(settings_.text_size), width - 2 * pad_x, max_lines());
        if (original_height_ > 0 && main_height_ > 0) original_height_ += pad_y;
        box = {width, main_height_ + original_height_ + 2 * pad_y};
        if (box.width() == box_before.width())
            slide_up({transcript_.moved_up(), original_.moved_up(), main_height_ - main_height_before, box.height() - box_before.height()});
        else slide_.stop();
    } else if (!shown_message().isEmpty()) {
        const QFontMetrics metrics(caption_font(std::max(14, settings_.text_size * 2 / 3)));
        const int width = std::min(metrics.horizontalAdvance(shown_message()) + spinner_space() + 2 * pad_x + 2, area.width() * 9 / 10);
        box = {width, metrics.height() + 2 * pad_y};
    } else if (!settings_.locked) {
        box = kHandleArea;
    }

    QSize total = box;
    if (controls_->isVisibleTo(this)) {
        controls_->adjustSize();
        total = {std::max(box.width(), controls_->width()), box.height() + kGap + controls_->height()};
        // Under an open menu the buttons mustn't move down when text disappears.
        if (menu_open_) total.setHeight(std::max(total.height(), content_.height()));
    }

    // The bottom centre stays put; more lines or buttons grow upwards.
    QRect frame(QPoint(anchor_.x() - total.width() / 2, anchor_.y() - total.height()), total.expandedTo({1, 1}));
    frame.moveLeft(std::max(area.left(), std::min(frame.left(), area.right() + 1 - frame.width())));
    frame.moveTop(std::max(area.top(), std::min(frame.top(), area.bottom() + 1 - frame.height())));
    if (!has_text()) slide_.stop();
    content_ = frame;
    QRect window = frame;
    if (see_through_) {
        // Window managers may not let it cross the edges of the screen, so there
        // it stops while the content goes on.
        window.setSize(window_size(frame.size(), area));
        window.moveLeft(std::clamp(frame.center().x() - window.width() / 2, area.left(), area.right() + 1 - window.width()));
        window.moveTop(std::clamp(frame.bottom() + kShadowMargin - window.height(), area.top(), area.bottom() + 1 - window.height()));
    }
    const auto within = frame.topLeft() - window.topLeft();
    box_ = QRect(within + QPoint((total.width() - box.width()) / 2, total.height() - box.height()), box);
    if (window != geometry()) setGeometry(window);
    update_input();
    place_controls();
    update_backdrop();
    update();
}

void Overlay::update_backdrop() {
    const bool wanted = settings_.glass && isVisible() && !resting_ && !box_.isEmpty();
    backdrop_.set_area(wanted ? box_.translated(geometry().topLeft()) : QRect());
    cover_backdrop();
}

void Overlay::cover_backdrop() {
    backdrop_.set_covered(box_.adjusted(0, to_go().box_grew, 0, 0).translated(geometry().topLeft()));
}

void Overlay::update_input() {
    if (settings_.locked) controls_->hide();
    if (auto* window = windowHandle()) window->setFlag(Qt::WindowTransparentForInput, settings_.locked);
    if (!settings_.locked && isVisible()) catch_mouse_only_in(*this, content_.translated(-geometry().topLeft()));
}

/// Only around the box: under it, it would show through and darken it.
void Overlay::paint_shadow(QPainter& painter, const QRect& box) {
    if (!see_through_) return;
    if (box.size() != shadow_for_) {
        shadow_ = shadow_of(box.size());
        shadow_for_ = box.size();
    }
    QPainterPath around;
    around.addRect(rect());
    QPainterPath inside;
    inside.addRoundedRect(QRectF(box).adjusted(1, 1, -1, -1), Backdrop::kRadius - 1, Backdrop::kRadius - 1);
    painter.save();
    painter.setClipPath(around - inside);
    painter.drawImage(box.topLeft() + QPoint(-kShadowMargin, kShadowDrop - kShadowMargin), shadow_);
    painter.restore();
}

void Overlay::paintEvent(QPaintEvent*) {
    if (box_.isEmpty()) return;
    QPainter painter(this);
#ifdef Q_OS_WIN
    // The mouse falls through where nothing at all is drawn, such as between the
    // box and the buttons.
    if (controls_->isVisibleTo(this)) painter.fillRect(content_.translated(-geometry().topLeft()), QColor(0, 0, 0, 1));
#endif
    painter.setRenderHint(QPainter::Antialiasing);
    if (resting_) {
        // Almost invisible, but the mouse only reaches what is drawn at all.
        painter.fillRect(box_, QColor(0, 0, 0, 1));
        QRectF handle(QPointF(), kHandle);
        handle.moveCenter(QRectF(box_).center());
        painter.setPen(QPen(QColor(0, 0, 0, 90), 1));
        painter.setBrush(QColor(255, 255, 255, 110));
        painter.drawRoundedRect(handle, kHandle.height() / 2.0, kHandle.height() / 2.0);
        return;
    }
    const auto slide = to_go();
    const auto box = box_.adjusted(0, slide.box_grew, 0, 0);  // as far as it has grown
    paint_shadow(painter, box);
    if (const auto& glass = backdrop_.image(); !glass.isNull() || backdrop_.drawn_by_system()) {
        QPainterPath shape;
        shape.addRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), Backdrop::kRadius, Backdrop::kRadius);
        if (!glass.isNull()) {
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            QBrush blurred(glass);
            blurred.setTransform(QTransform::fromTranslate(box_.x(), box_.y())
                                     .scale(double(box_.width()) / glass.width(), double(box_.height()) / glass.height()));
            painter.fillPath(shape, blurred);
        }
        // Dark enough for white text to stay readable over a white page.
        painter.fillPath(shape, QColor(14, 15, 18, 140));
        painter.strokePath(shape, QPen(QColor(255, 255, 255, 48), 1));
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(12, 12, 14, 200));
        painter.drawRoundedRect(box, 10, 10);
    }

    const int pad_x = settings_.text_size * 2 / 3;
    if (has_text()) {
        const auto top_left = box_.topLeft() + QPointF(pad_x, settings_.text_size / 3);
        transcript_.paint(painter, top_left + QPointF(0, original_height_), slide.main, slide.main_grew);
        painter.setOpacity(0.75);
        const int covered = std::max(0, slide.box_grew - slide.main_grew);
        original_.paint(painter, top_left + QPointF(0, slide.main_grew), slide.original, covered);
        return;
    }
    painter.setFont(caption_font(std::max(14, settings_.text_size * 2 / 3)));
    painter.setPen(QColor(255, 255, 255, 215));
    const auto inside = box_.adjusted(pad_x + spinner_space(), 0, -pad_x, 0);
    if (!loading_.isEmpty()) {
        const double size = spinner_space() * 0.6;
        const QRectF circle(box_.left() + pad_x, QRectF(box_).center().y() - size / 2, size, size);
        painter.save();
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(255, 255, 255, 70), 2));
        painter.drawEllipse(circle);
        painter.setPen(QPen(QColor(255, 255, 255, 230), 2, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(circle, static_cast<int>(-16 * spinner_.currentValue().toDouble()), 16 * 100);
        painter.restore();
    }
    painter.drawText(inside, Qt::AlignCenter,
                     painter.fontMetrics().elidedText(shown_message(), Qt::ElideRight, inside.width() + 2));
}

void Overlay::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    see_through_ = is_composited();
    update_layout();
    update_input();
    show_on_all_workspaces(*this);
    QTimer::singleShot(0, this, [this] {  // once it is really on screen
        update_input();
        update_backdrop();
    });
}

void Overlay::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    update_backdrop();
}

void Overlay::enterEvent(QEnterEvent*) {
    mouse_gone_.stop();
    if (settings_.locked) return;
    controls_->show();
    update_layout();
}

/// The buttons change the part that notices the mouse, which by itself can make
/// it enter or leave. That's reported late, so following it at once would be out of step:
/// the buttons would come and go without end. So first see if it stays away.
void Overlay::leaveEvent(QEvent*) { mouse_gone_.start(); }

void Overlay::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) drag_offset_ = event->globalPosition().toPoint() - anchor_;
}

void Overlay::mouseMoveEvent(QMouseEvent* event) {
    if (!drag_offset_) return;
    anchor_ = event->globalPosition().toPoint() - *drag_offset_;
    update_layout();
}

void Overlay::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !drag_offset_) return;
    drag_offset_.reset();
    // Remember where it really ended up, in case an edge stopped it.
    anchor_ = {content_.center().x() + 1, content_.bottom() + 1};
    settings_.anchor = anchor_;
    Q_EMIT moved(anchor_);
}

void Overlay::wheelEvent(QWheelEvent* event) {
    if (event->angleDelta().y() != 0) Q_EMIT text_size_step(event->angleDelta().y() > 0 ? 1 : -1);
}

void Overlay::contextMenuEvent(QContextMenuEvent* event) { Q_EMIT menu_wanted(event->globalPos()); }
