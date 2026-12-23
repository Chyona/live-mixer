#include "Controls.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QRadialGradient>
#include <QShowEvent>
#include <QStyleOption>
#include <QTextDocument>
#include <QTimer>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>

namespace {

QString cssColor(const QColor &color)
{
    if (color.alpha() == 255) {
        return color.name(QColor::HexRgb);
    }
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(color.red())
        .arg(color.green())
        .arg(color.blue())
        .arg(color.alpha());
}

void drawPill(QPainter *painter, const QRectF &rect, const QColor &fill,
              const QColor &border, int radius = -1)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    if (fill.alpha() > 0) {
        painter->setBrush(fill);
    } else {
        painter->setBrush(Qt::NoBrush);
    }
    if (border.alpha() > 0) {
        painter->setPen(QPen(border, 1.0));
    } else {
        painter->setPen(Qt::NoPen);
    }
    const qreal r = radius < 0 ? rect.height() / 2.0 : radius;
    painter->drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), r, r);
    painter->restore();
}

QColor chipColor(Chip::Tone tone)
{
    switch (tone) {
    case Chip::Ok:
        return Theme::Success;
    case Chip::Run:
        return Theme::Primary;
    case Chip::Ai:
        return Theme::Ai;
    case Chip::Error:
    case Chip::Live:
        return Theme::Danger;
    case Chip::Neutral:
        break;
    }
    return Theme::Text2;
}

} // namespace

namespace Ui {

QLabel *label(const QString &text, int pixelSize, int weight, const QColor &color,
              QWidget *parent)
{
    auto *result = new QLabel(text, parent);
    result->setFont(Theme::font(pixelSize, weight));
    result->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(cssColor(color)));
    result->setContentsMargins(0, 0, 0, 0);
    result->setMargin(0);
    result->setTextFormat(Qt::PlainText);
    result->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    return result;
}

QLabel *richLabel(const QString &html, int pixelSize, const QColor &color, QWidget *parent)
{
    auto *result = new QLabel(html, parent);
    result->setFont(Theme::font(pixelSize));
    result->setTextFormat(Qt::RichText);
    result->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(cssColor(color)));
    result->setContentsMargins(0, 0, 0, 0);
    result->setMargin(0);
    result->setTextInteractionFlags(Qt::NoTextInteraction);
    return result;
}

QVBoxLayout *vbox(QWidget *owner, const QMargins &margins, int spacing)
{
    auto *layout = new QVBoxLayout(owner);
    layout->setContentsMargins(margins);
    layout->setSpacing(spacing);
    return layout;
}

QHBoxLayout *hbox(QWidget *owner, const QMargins &margins, int spacing)
{
    auto *layout = new QHBoxLayout(owner);
    layout->setContentsMargins(margins);
    layout->setSpacing(spacing);
    return layout;
}

QLabel *separator(bool vertical, QWidget *parent)
{
    auto *line = new QLabel(parent);
    if (vertical) {
        line->setFixedWidth(1);
        line->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    } else {
        line->setFixedHeight(1);
        line->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    line->setStyleSheet(QStringLiteral("background:%1;").arg(Theme::Border.name()));
    return line;
}

QString toneColorName(const QString &tone)
{
    if (tone == QLatin1String("ok") || tone == QLatin1String("success")) {
        return QStringLiteral("ok");
    }
    if (tone == QLatin1String("run") || tone == QLatin1String("primary")) {
        return QStringLiteral("run");
    }
    if (tone == QLatin1String("ai")) {
        return QStringLiteral("ai");
    }
    if (tone == QLatin1String("err") || tone == QLatin1String("danger")) {
        return QStringLiteral("err");
    }
    return QStringLiteral("neutral");
}

} // namespace Ui

// -----------------------------------------------------------------------------
// Card
// -----------------------------------------------------------------------------

Card::Card(QWidget *parent, int radius)
    : Card(Theme::Surface1, Theme::Border, radius, parent)
{
}

Card::Card(const QColor &fill, const QColor &border, int radius, QWidget *parent)
    : QWidget(parent)
    , m_radius(radius)
    , m_fill(fill)
    , m_border(border)
    , m_hoverFill(fill)
    , m_hoverBorder(border)
{
    setAttribute(Qt::WA_StyledBackground, false);
    setAutoFillBackground(false);
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);
}

void Card::setCardColors(const QColor &fill, const QColor &border)
{
    if (m_fill == fill && m_border == border && m_hoverFill == fill
        && m_hoverBorder == border) {
        return;
    }
    m_fill = fill;
    m_border = border;
    m_hoverFill = fill;
    m_hoverBorder = border;
    update();
}

void Card::setRadius(int radius)
{
    m_radius = radius;
    update();
}

void Card::setHoverColors(const QColor &fill, const QColor &border)
{
    if (m_hoverFill == fill && m_hoverBorder == border) {
        return;
    }
    m_hoverFill = fill;
    m_hoverBorder = border;
    update();
}

void Card::setClickable(bool clickable)
{
    m_clickable = clickable;
    m_hoverEnabled = m_hoverEnabled || clickable;
    setCursor(clickable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    setAttribute(Qt::WA_Hover, m_hoverEnabled);
    update();
}

void Card::setHoverEnabled(bool enabled)
{
    if (m_hoverEnabled == enabled) {
        return;
    }
    m_hoverEnabled = enabled;
    setAttribute(Qt::WA_Hover, enabled);
    update();
}

void Card::setBorderWidth(qreal width)
{
    m_borderWidth = width;
    update();
}

void Card::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const bool active = m_hoverEnabled && (m_hovered || m_pressed);
    const QColor fill = active && m_hoverFill.alpha() > 0 ? m_hoverFill : m_fill;
    const QColor border = active ? m_hoverBorder : m_border;

    if (fill.alpha() > 0) {
        painter.setBrush(fill);
    } else {
        painter.setBrush(Qt::NoBrush);
    }
    if (border.alpha() > 0 && m_borderWidth > 0) {
        painter.setPen(QPen(border, m_borderWidth));
    } else {
        painter.setPen(Qt::NoPen);
    }
    const QRectF r = rect().adjusted(m_borderWidth / 2.0, m_borderWidth / 2.0,
                                     -m_borderWidth / 2.0, -m_borderWidth / 2.0);
    painter.drawRoundedRect(r, m_radius, m_radius);
}

void Card::enterEvent(QEnterEvent *event)
{
    if (m_hoverEnabled) {
        m_hovered = true;
        update();
    }
    QWidget::enterEvent(event);
}

void Card::leaveEvent(QEvent *event)
{
    m_hovered = false;
    m_pressed = false;
    update();
    QWidget::leaveEvent(event);
}

void Card::mousePressEvent(QMouseEvent *event)
{
    if (m_clickable && event->button() == Qt::LeftButton) {

        m_pressed = true;
        update();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void Card::mouseReleaseEvent(QMouseEvent *event)
{
    const bool shouldClick = m_clickable && m_pressed && rect().contains(event->position().toPoint());
    m_pressed = false;
    update();
    if (shouldClick && event->button() == Qt::LeftButton) {
        emit clicked();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

// -----------------------------------------------------------------------------
// Button
// -----------------------------------------------------------------------------

Button::Button(const QString &text, Variant variant, QWidget *parent)
    : QAbstractButton(parent)
    , m_variant(variant)
{
    setText(text);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setFixedHeight(m_height);
    setFont(Theme::font(12));
    setAccessibleName(text);
}

void Button::setLeadingGlyph(Icons::Glyph glyph)
{
    if (m_hasGlyph && m_glyph == glyph) {
        return;
    }
    m_hasGlyph = true;
    m_glyph = glyph;
    updateGeometry();
    update();
}

void Button::setCompact(bool compact)
{
    m_fontSize = compact ? 11 : 12;
    m_height = compact ? 24 : 32;
    m_padding = compact ? 9 : 13;
    setFixedHeight(m_height);
    updateGeometry();
    update();
}

void Button::setVariant(Variant variant)
{
    if (m_variant == variant) {
        return;
    }
    m_variant = variant;
    updateGeometry();
    update();
}

void Button::setProgressPercent(int percent)
{
    const int next = percent < 0 ? -1 : qBound(0, percent, 100);
    if (next == m_progressPercent) {
        return;
    }
    m_progressPercent = next;
    update();
}

void Button::setCornerRadius(int radius)
{
    m_radius = radius;
    update();
}

void Button::setTextColor(const QColor &color)
{
    if (m_textColor == color) {
        return;
    }
    m_textColor = color;
    update();
}

QSize Button::sizeHint() const
{
    const QFont f = Theme::font(m_fontSize, (m_variant == Primary || m_variant == Ai)
                                                 ? QFont::DemiBold
                                                 : QFont::Normal);
    const QFontMetrics metrics(f);
    int width = metrics.horizontalAdvance(text()) + m_padding * 2 + 2;
    if (m_hasGlyph) {
        width += 13 + 6;
    }
    return QSize(width, m_height);
}

QSize Button::minimumSizeHint() const
{
    return sizeHint();
}

void Button::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QColor fill;
    QColor border;
    QColor textColor;
    int weight = QFont::Normal;

    switch (m_variant) {
    case Primary:
        fill = m_hovered ? Theme::PrimaryHover : Theme::Primary;
        border = fill;
        textColor = Theme::OnAccent;
        weight = 650;
        break;
    case Ai:
        fill = m_hovered ? Theme::mix(Theme::Ai, Qt::white, 0.08) : Theme::Ai;
        border = Theme::Ai;
        textColor = QColor("#1A1204");
        weight = 650;
        break;
    case Ghost:
        fill = m_hovered ? Theme::Surface2 : QColor(Qt::transparent);
        border = Theme::BorderStrong;
        textColor = Theme::Text1;
        break;
    case DangerSoft:
        fill = m_hovered ? Theme::alpha(Theme::Danger, 0.20) : Theme::alpha(Theme::Danger, 0.13);
        border = Theme::alpha(Theme::Danger, 0.40);
        textColor = Theme::Danger;
        break;
    case Danger:
        fill = m_hovered ? Theme::mix(Theme::Danger, Qt::white, 0.06) : Theme::Danger;
        border = Theme::Danger;
        textColor = Qt::white;
        weight = 600;
        break;
    case Default:
    default:
        fill = m_hovered ? Theme::Surface3 : Theme::Surface2;
        border = Theme::BorderStrong;
        textColor = Theme::Text1;
        break;
    }

    if (m_textColor.isValid()) {
        textColor = m_textColor;
    }

    if (isDown()) {
        fill = Theme::mix(fill.isValid() ? fill : Qt::transparent, Qt::black, 0.08);
    }
    if (!isEnabled()) {
        fill = Theme::alpha(fill, 0.55);
        border = Theme::alpha(border, 0.45);
        textColor = Theme::alpha(textColor, 0.55);
    }

    drawPill(&painter, QRectF(rect()), fill, border, m_radius);

    // 下载进度底色：从左向右覆盖按钮，文字仍保持可读。
    if (m_progressPercent > 0 && width() > 0) {
        painter.save();
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()), m_radius, m_radius);
        painter.setClipPath(clip);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(11, 12, 16, 52));
        painter.drawRect(
            QRectF(0, 0, width() * (m_progressPercent / 100.0), height()));
        painter.restore();
    }

    if (hasFocus()) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::alpha(Theme::Text1, 0.28), 1.0));
        painter.drawRoundedRect(QRectF(rect()).adjusted(2.5, 2.5, -2.5, -2.5), 5.5, 5.5);
    }

    const QFont f = Theme::font(m_fontSize, weight);
    painter.setFont(f);
    painter.setPen(textColor);
    const QFontMetrics metrics(f);
    const int iconPart = m_hasGlyph ? 13 + 6 : 0;
    const int contentWidth = metrics.horizontalAdvance(text()) + iconPart;
    int x = (width() - contentWidth) / 2;
    const QRect textRect(x + iconPart, 0, metrics.horizontalAdvance(text()) + 2, height());

    if (m_hasGlyph) {
        Icons::paint(&painter, QRectF(x, (height() - 13) / 2.0, 13, 13), m_glyph,
                     textColor, 2.0);
    }
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, text());
}

void Button::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void Button::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void Button::mousePressEvent(QMouseEvent *event)
{
    update();
    QAbstractButton::mousePressEvent(event);
}

void Button::mouseReleaseEvent(QMouseEvent *event)
{
    update();
    QAbstractButton::mouseReleaseEvent(event);
}

// -----------------------------------------------------------------------------
// GlyphButton
// -----------------------------------------------------------------------------

GlyphButton::GlyphButton(Icons::Glyph glyph, int side, QWidget *parent)
    : QAbstractButton(parent)
    , m_glyph(glyph)
    , m_side(side)
    , m_glyphSize(side - 2)
    , m_normal(Theme::Text3)
    , m_hoverColor(Theme::Primary)
    , m_background(Qt::transparent)
    , m_hoverBackground(Qt::transparent)
{
    setFixedSize(side, side);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::NoFocus);
}

void GlyphButton::setGlyph(Icons::Glyph glyph)
{
    m_glyph = glyph;
    update();
}

void GlyphButton::setColors(const QColor &normal, const QColor &hover)
{
    m_normal = normal;
    m_hoverColor = hover;
    update();
}

void GlyphButton::setBackgroundColors(const QColor &normal, const QColor &hover)
{
    m_background = normal;
    m_hoverBackground = hover;
    update();
}

void GlyphButton::setGlyphSize(qreal size)
{
    m_glyphSize = size;
    update();
}

void GlyphButton::setCornerRadius(int radius)
{
    m_radius = radius;
    update();
}

void GlyphButton::setToolTipText(const QString &text)
{
    setToolTip(text);
}

QSize GlyphButton::sizeHint() const
{
    return QSize(m_side, m_side);
}

void GlyphButton::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor background = m_hovered ? m_hoverBackground : m_background;
    if (background.alpha() > 0) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(background);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), m_radius,
                                m_radius);
    }

    const QColor color = m_hovered ? m_hoverColor : m_normal;
    const QRectF glyphRect((width() - m_glyphSize) / 2.0,
                           (height() - m_glyphSize) / 2.0, m_glyphSize, m_glyphSize);
    Icons::paint(&painter, glyphRect, m_glyph, isEnabled() ? color : Theme::alpha(color, 0.45),
                 2.0);
}

void GlyphButton::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void GlyphButton::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

// -----------------------------------------------------------------------------
// LinkLabel
// -----------------------------------------------------------------------------

LinkLabel::LinkLabel(const QString &text, QWidget *parent)
    : QAbstractButton(parent)
{
    setText(text);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_Hover, true);
    setFont(Theme::font(m_pixelSize));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setFixedHeight(QFontMetrics(Theme::font(m_pixelSize)).height() + 3);
    setAccessibleName(text);
}

void LinkLabel::setTextColor(const QColor &color)
{
    m_color = color;
    update();
}

void LinkLabel::setPixelSize(int pixelSize)
{
    m_pixelSize = pixelSize;
    setFont(m_mono ? Theme::monoFont(m_pixelSize) : Theme::font(m_pixelSize));
    setFixedHeight(QFontMetrics(m_mono ? Theme::monoFont(m_pixelSize)
                                       : Theme::font(m_pixelSize))
                           .height()
                   + 3);
    updateGeometry();
    update();
}

void LinkLabel::setMonoFont(bool mono)
{
    if (m_mono == mono) {
        return;
    }
    m_mono = mono;
    setFont(m_mono ? Theme::monoFont(m_pixelSize) : Theme::font(m_pixelSize));
    setFixedHeight(QFontMetrics(m_mono ? Theme::monoFont(m_pixelSize)
                                       : Theme::font(m_pixelSize))
                           .height()
                   + 3);
    updateGeometry();
    update();
}

void LinkLabel::setHoverColor(const QColor &color)
{
    m_hoverColor = color;
    update();
}

void LinkLabel::setDisabledVisual(bool disabled)
{
    m_disabled = disabled;
    setCursor(disabled ? Qt::ArrowCursor : Qt::PointingHandCursor);
    update();
}

void LinkLabel::setLeadingGlyph(Icons::Glyph glyph, int size)
{
    m_hasGlyph = true;
    m_glyph = glyph;
    m_glyphSize = qMax(1, size);
    updateGeometry();
    update();
}

void LinkLabel::setTrailingGlyph(Icons::Glyph glyph, int size)
{
    m_hasTrailingGlyph = true;
    m_trailingGlyph = glyph;
    m_trailingGlyphSize = qMax(1, size);
    updateGeometry();
    update();
}

void LinkLabel::setUnderlineOnHover(bool underline)
{
    m_underlineOnHover = underline;
    update();
}

QSize LinkLabel::sizeHint() const
{
    const QFontMetrics metrics(m_mono ? Theme::monoFont(m_pixelSize)
                                      : Theme::font(m_pixelSize));
    const int glyphPart = m_hasGlyph ? m_glyphSize + 4 : 0;
    const int trailingPart = m_hasTrailingGlyph ? m_trailingGlyphSize + 4 : 2;
    return QSize(metrics.horizontalAdvance(text()) + glyphPart + trailingPart,
                 qMax(metrics.height(),
                      qMax(m_hasGlyph ? m_glyphSize : 0,
                           m_hasTrailingGlyph ? m_trailingGlyphSize : 0))
                     + 3);
}

void LinkLabel::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QFont f = m_mono ? Theme::monoFont(m_pixelSize) : Theme::font(m_pixelSize);
    f.setUnderline(m_hovered && !m_disabled && m_underlineOnHover);
    const QColor color =
        m_disabled ? Theme::Text3 : (m_hovered ? m_hoverColor : m_color);
    const int glyphPart = m_hasGlyph ? m_glyphSize + 4 : 0;
    if (m_hasGlyph) {
        Icons::paint(&painter,
                     QRectF(0, (height() - m_glyphSize) / 2.0, m_glyphSize, m_glyphSize),
                     m_glyph, color, 2.0);
    }
    const int trailingPart = m_hasTrailingGlyph ? m_trailingGlyphSize + 4 : 0;
    if (m_hasTrailingGlyph) {
        Icons::paint(&painter,
                     QRectF(width() - m_trailingGlyphSize,
                            (height() - m_trailingGlyphSize) / 2.0,
                            m_trailingGlyphSize, m_trailingGlyphSize),
                     m_trailingGlyph, color, 2.0);
    }
    painter.setFont(f);
    painter.setPen(color);
    painter.drawText(QRect(glyphPart, 0, width() - glyphPart - trailingPart, height()),
                     Qt::AlignLeft | Qt::AlignVCenter, text());
}

void LinkLabel::enterEvent(QEnterEvent *event)
{
    if (!m_disabled) {
        m_hovered = true;
        update();
    }
    QAbstractButton::enterEvent(event);
}

void LinkLabel::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

// -----------------------------------------------------------------------------
// Chip
// -----------------------------------------------------------------------------

Chip::Chip(const QString &text, Tone tone, QWidget *parent)
    : QWidget(parent)
    , m_text(text)
    , m_tone(tone)
{
    setFont(Theme::font(11));
    setFixedHeight(20);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_showDot = (tone == Live);
}

void Chip::setText(const QString &text)
{
    m_text = text;
    updateGeometry();
    update();
}

void Chip::setTone(Tone tone)
{
    m_tone = tone;
    m_showDot = (tone == Live);
    update();
}

void Chip::setShowDot(bool showDot)
{
    m_showDot = showDot;
    updateGeometry();
    update();
}

void Chip::setBlinking(bool blinking)
{
    m_blinking = blinking;
    if (blinking) {
        if (!m_blinkTimer) {
            m_blinkTimer = new QTimer(this);
            m_blinkTimer->setInterval(600);
            connect(m_blinkTimer, &QTimer::timeout, this, [this] {
                m_blinkOn = !m_blinkOn;
                update();
            });
        }
        m_blinkTimer->start();
    } else if (m_blinkTimer) {
        m_blinkTimer->stop();
        m_blinkOn = true;
    }
    update();
}

QSize Chip::sizeHint() const
{
    const QFontMetrics metrics(Theme::font(11));
    int width = metrics.horizontalAdvance(m_text) + 16 + 2;
    if (m_showDot) {
        width += 6 + 5;
    }
    return QSize(width, 20);
}

void Chip::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor tone = chipColor(m_tone);
    QColor fill = Theme::alpha(tone, 0.13);
    QColor border = Theme::alpha(tone, 0.35);
    QColor textColor = tone;
    if (m_tone == Neutral) {
        fill = Qt::transparent;
        border = Theme::Border;
        textColor = Theme::Text2;
    }

    painter.setBrush(fill.alpha() > 0 ? fill : QBrush(Qt::NoBrush));
    painter.setPen(QPen(border, 1.0));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);

    int x = 8;
    if (m_showDot) {
        painter.setPen(Qt::NoPen);
        QColor dot = Theme::alpha(tone, 0.9);
        if (m_blinking && !m_blinkOn) {
            dot = Theme::alpha(tone, 0.25);
        }
        painter.setBrush(dot);
        painter.drawEllipse(QPointF(x + 3, height() / 2.0), 3, 3);
        x += 11;
    }

    painter.setFont(Theme::font(11));
    painter.setPen(textColor);
    painter.drawText(QRect(x, 0, width() - x - 6, height()), Qt::AlignLeft | Qt::AlignVCenter,
                     m_text);
}

// -----------------------------------------------------------------------------
// MediaThumbnail
// -----------------------------------------------------------------------------

namespace {

QPainterPath topRoundedPath(const QRectF &rect, qreal radius)
{
    QPainterPath path;
    path.moveTo(rect.left(), rect.top() + radius);
    path.quadTo(rect.topLeft(), QPointF(rect.left() + radius, rect.top()));
    path.lineTo(rect.right() - radius, rect.top());
    path.quadTo(rect.topRight(), QPointF(rect.right(), rect.top() + radius));
    path.lineTo(rect.bottomRight());
    path.lineTo(rect.bottomLeft());
    path.closeSubpath();
    return path;
}

} // namespace

MediaThumbnail::MediaThumbnail(Mode mode, QWidget *parent)
    : QWidget(parent)
    , m_mode(mode)
{
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    setMinimumHeight(80);
    if (m_mode == Recording) {
        m_blinkTimer = new QTimer(this);
        m_blinkTimer->setInterval(600);
        connect(m_blinkTimer, &QTimer::timeout, this, [this] {
            m_blinkOn = !m_blinkOn;
            update();
        });
        m_blinkTimer->start();
    }
}

void MediaThumbnail::setDuration(const QString &duration)
{
    if (m_duration == duration) {
        return;
    }
    m_duration = duration;
    update();
}

void MediaThumbnail::setReadyBadge(const QString &text)
{
    if (m_readyBadge == text) {
        return;
    }
    m_readyBadge = text;
    update();
}

void MediaThumbnail::setReadyBadgeTone(BadgeTone tone)
{
    if (m_readyBadgeTone == tone) {
        return;
    }
    m_readyBadgeTone = tone;
    update();
}

void MediaThumbnail::setRecordingLabel(const QString &text)
{
    m_recordingLabel = text;
    update();
}

void MediaThumbnail::setPreviewImage(const QImage &image)
{
    m_previewImage = image;
    update();
}

void MediaThumbnail::setTopRadius(int radius)
{
    m_topRadius = radius;
    update();
}

void MediaThumbnail::setAction(Action action)
{
    if (m_action == action) {
        return;
    }
    m_action = action;
    if (m_action == Action::None) {
        m_hovered = false;
        m_pressed = false;
        unsetCursor();
    } else {
        setCursor(Qt::PointingHandCursor);
    }
    update();
}

void MediaThumbnail::setProgressPercent(int percent)
{
    const int next = percent < 0 ? -1 : qBound(0, percent, 100);
    if (m_progressPercent == next) {
        return;
    }
    m_progressPercent = next;
    update();
}

bool MediaThumbnail::hasHeightForWidth() const
{
    return true;
}

int MediaThumbnail::heightForWidth(int width) const
{
    return qMax(72, qRound(width * 9.0 / 16.0));
}

QSize MediaThumbnail::sizeHint() const
{
    return QSize(280, 158);
}

QSize MediaThumbnail::minimumSizeHint() const
{
    return QSize(120, 68);
}

void MediaThumbnail::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF area(rect());
    const QPainterPath clip = topRoundedPath(area, m_topRadius);
    const bool hasImage = !m_previewImage.isNull() && area.width() > 0
        && area.height() > 0;
    painter.save();
    painter.setClipPath(clip);

    if (hasImage) {
        // 已有封面帧：等比铺满并居中裁剪，上下压暗保证徽标、时长与交互提示可读。
        const QImage scaled = m_previewImage.scaled(
            area.size().toSize(), Qt::KeepAspectRatioByExpanding,
            Qt::SmoothTransformation);
        painter.drawImage(
            QPointF((area.width() - scaled.width()) / 2.0,
                    (area.height() - scaled.height()) / 2.0),
            scaled);
        QLinearGradient topShade(
            area.topLeft(),
            QPointF(area.left(), area.top() + area.height() * 0.34));
        topShade.setColorAt(0.0, QColor(0, 0, 0, 96));
        topShade.setColorAt(1.0, QColor(0, 0, 0, 0));
        painter.fillRect(area, topShade);
        QLinearGradient shade(area.topLeft(), area.bottomLeft());
        shade.setColorAt(0.55, QColor(0, 0, 0, 0));
        shade.setColorAt(1.0, QColor(0, 0, 0, 95));
        painter.fillRect(area, shade);
    } else {
        if (m_mode == Recording) {
            QRadialGradient radial(
                QPointF(area.center().x(), area.top() + area.height() * 0.2),
                area.width() * 0.72);
            radial.setColorAt(0.0, QColor("#3A2030"));
            radial.setColorAt(0.7, QColor("#211826"));
            radial.setColorAt(1.0, QColor("#151824"));
            painter.fillRect(area, radial);
        } else {
            QLinearGradient linear(area.topLeft(), area.bottomRight());
            linear.setColorAt(0.0, QColor("#262D4A"));
            linear.setColorAt(0.58, QColor("#1B2033"));
            linear.setColorAt(1.0, QColor("#151824"));
            painter.fillRect(area, linear);

            QRadialGradient glow(QPointF(area.left() + area.width() * 0.22,
                                         area.top() + area.height() * 0.16),
                                 area.width() * 0.7);
            glow.setColorAt(0.0, QColor(75, 96, 158, 34));
            glow.setColorAt(1.0, QColor(75, 96, 158, 0));
            painter.fillRect(area, glow);
        }

        // A faint diagonal light sweep, matching the placeholder artwork in the spec.
        QLinearGradient sweep(QPointF(area.left() - area.width() * 0.25, area.top()),
                              QPointF(area.left() + area.width() * 0.75, area.bottom()));
        sweep.setColorAt(0.25, QColor(255, 255, 255, 0));
        sweep.setColorAt(0.5, QColor(255, 255, 255, 9));
        sweep.setColorAt(0.75, QColor(255, 255, 255, 0));
        painter.fillRect(area, sweep);
    }

    // 悬停蒙层：仅可交互封面显示，轻微压暗以突出操作提示。
    const bool interactive = m_action != Action::None && area.width() >= 120
        && area.height() >= 64;
    if (interactive && m_hovered) {
        painter.fillRect(area, QColor(4, 6, 12, m_pressed ? 105 : 72));
    }
    painter.restore();

    // 中心操作视觉：已导出显示常驻播放按钮，其余动作悬停时显示行动提示。
    if (interactive) {
        const QPointF center(area.center().x(), area.center().y());
        if (m_action == Action::PreviewVideo) {
            const qreal radius = 20.0;
            const QRectF circle(center.x() - radius, center.y() - radius,
                                radius * 2.0, radius * 2.0);
            painter.setPen(QPen(m_hovered ? Theme::PrimaryHover
                                          : QColor(255, 255, 255, 165), 1.0));
            painter.setBrush(m_hovered ? Theme::Primary : QColor(8, 10, 16, 155));
            painter.drawEllipse(circle);
            const qreal glyphSide = 16.0;
            const QRectF glyphRect(center.x() - glyphSide / 2.0 + 1.0,
                                   center.y() - glyphSide / 2.0, glyphSide,
                                   glyphSide);
            Icons::paint(&painter, glyphRect, Icons::Glyph::Play, Qt::white, 2.0);
        } else if (m_hovered) {
            QString text;
            Icons::Glyph glyph = Icons::Glyph::Film;
            switch (m_action) {
            case Action::ExportVideo:
                text = QStringLiteral("点击导出成片");
                break;
            case Action::ViewProgress:
                text = QStringLiteral("查看导出进度");
                glyph = Icons::Glyph::Clock;
                break;
            case Action::RetryExport:
                text = QStringLiteral("点击重新导出");
                glyph = Icons::Glyph::Reset;
                break;
            default:
                break;
            }
            if (!text.isEmpty()) {
                const QFont pillFont = Theme::font(11, QFont::Medium);
                const QFontMetrics metrics(pillFont);
                const qreal glyphSide = 13.0;
                const qreal gap = 6.0;
                const qreal textWidth = metrics.horizontalAdvance(text);
                const qreal pillWidth = 12.0 + glyphSide + gap + textWidth + 12.0;
                const qreal pillHeight = 30.0;
                const QRectF pill(center.x() - pillWidth / 2.0,
                                  center.y() - pillHeight / 2.0, pillWidth,
                                  pillHeight);
                painter.setPen(QPen(Theme::alpha(Theme::Primary, 0.62), 1.0));
                painter.setBrush(QColor(8, 10, 16, 205));
                painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
                const QRectF glyphRect(pill.left() + 12.0,
                                       center.y() - glyphSide / 2.0, glyphSide,
                                       glyphSide);
                Icons::paint(&painter, glyphRect, glyph, Theme::Primary, 2.0);
                painter.setFont(pillFont);
                painter.setPen(QColor(255, 255, 255, 240));
                painter.drawText(QRectF(glyphRect.right() + gap, pill.top(),
                                        textWidth + 2.0, pillHeight),
                                 Qt::AlignLeft | Qt::AlignVCenter, text);
            }
        }
    }

    // 已导出封面的悬停提示：底部左侧显示操作文案。
    if (interactive && m_hovered && m_action == Action::PreviewVideo
        && area.width() >= 220) {
        const QString text = QStringLiteral("点击预览成片");
        const QFont hintFont = Theme::font(10, QFont::Medium);
        const QFontMetrics metrics(hintFont);
        const qreal glyphSide = 11.0;
        const qreal gap = 5.0;
        const qreal textWidth = metrics.horizontalAdvance(text);
        const QRectF pill(8.0, area.bottom() - 6.0 - 22.0,
                          10.0 + glyphSide + gap + textWidth + 10.0, 22.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 172));
        painter.drawRoundedRect(pill, 5, 5);
        Icons::paint(&painter,
                     QRectF(pill.left() + 9.0,
                            pill.center().y() - glyphSide / 2.0, glyphSide,
                            glyphSide),
                     Icons::Glyph::Play, Qt::white, 2.0);
        painter.setFont(hintFont);
        painter.setPen(QColor(255, 255, 255, 238));
        painter.drawText(QRectF(pill.left() + 9.0 + glyphSide + gap, pill.top(),
                                textWidth + 2.0, pill.height()),
                         Qt::AlignLeft | Qt::AlignVCenter, text);
    }

    // 导出进行中：封面底部显示进度条。
    if (interactive && m_progressPercent >= 0
        && m_action == Action::ViewProgress) {
        const qreal barHeight = 3.0;
        const QRectF track(area.left(), area.bottom() - barHeight, area.width(),
                           barHeight);
        painter.fillRect(track, QColor(255, 255, 255, 46));
        painter.fillRect(QRectF(track.left(), track.top(),
                                track.width()
                                    * qBound(0, m_progressPercent, 100) / 100.0,
                                barHeight),
                         Theme::Primary);
    }

    painter.setFont(Theme::monoFont(10));
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    if (!m_duration.isEmpty()) {
        const QFontMetrics metrics(Theme::monoFont(10));
        const int textWidth = metrics.horizontalAdvance(m_duration);
        const QRectF pill(area.right() - 8 - textWidth - 12, area.bottom() - 6 - 18,
                          textWidth + 12, 18);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 166));
        painter.drawRoundedRect(pill, 4, 4);
        painter.setPen(QColor(255, 255, 255, 235));
        painter.drawText(pill, Qt::AlignCenter, m_duration);
    }

    if (!m_readyBadge.isEmpty()) {
        const QColor tone = m_readyBadgeTone == BadgeRun
            ? Theme::Primary
            : (m_readyBadgeTone == BadgeError
                   ? Theme::Danger
                   : (m_readyBadgeTone == BadgeNeutral ? Theme::Text2 : Theme::Success));
        const QFontMetrics metrics(Theme::font(10));
        const int textWidth = metrics.horizontalAdvance(m_readyBadge);
        const QRectF pill(8, 8, textWidth + 16, 19);
        if (hasImage) {
            // 真实封面亮度不可控：加深底色保证状态徽标始终清晰可读。
            painter.setPen(QPen(Theme::alpha(tone, 0.55), 1.0));
            painter.setBrush(QColor(8, 10, 16, 188));
        } else {
            painter.setPen(QPen(Theme::alpha(tone, 0.35), 1.0));
            painter.setBrush(Theme::alpha(tone, 0.15));
        }
        painter.drawRoundedRect(pill, 5, 5);
        painter.setFont(Theme::font(10));
        painter.setPen(tone);
        painter.drawText(pill, Qt::AlignCenter, m_readyBadge);
    }

    if (!m_recordingLabel.isEmpty()) {
        const QFontMetrics metrics(Theme::monoFont(10));
        const int textWidth = metrics.horizontalAdvance(m_recordingLabel);
        const QRectF pill(8, 8, textWidth + 23, 20);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Theme::alpha(Theme::Danger, 0.92));
        painter.drawRoundedRect(pill, 5, 5);
        painter.setBrush(QColor(255, 255, 255, m_blinkOn ? 255 : 70));
        painter.drawEllipse(QPointF(pill.left() + 8, pill.center().y()), 3, 3);
        painter.setFont(Theme::monoFont(10));
        painter.setPen(Qt::white);
        painter.drawText(pill.adjusted(16, 0, -2, 0), Qt::AlignLeft | Qt::AlignVCenter,
                         m_recordingLabel);
    }
}

void MediaThumbnail::showEvent(QShowEvent *event)
{
    if (m_blinkTimer) {
        m_blinkTimer->start();
    }
    QWidget::showEvent(event);
}

void MediaThumbnail::hideEvent(QHideEvent *event)
{
    if (m_blinkTimer) {
        m_blinkTimer->stop();
    }
    QWidget::hideEvent(event);
}

void MediaThumbnail::enterEvent(QEnterEvent *event)
{
    if (m_action != Action::None) {
        m_hovered = true;
        update();
    }
    QWidget::enterEvent(event);
}

void MediaThumbnail::leaveEvent(QEvent *event)
{
    if (m_hovered || m_pressed) {
        m_hovered = false;
        m_pressed = false;
        update();
    }
    QWidget::leaveEvent(event);
}

void MediaThumbnail::mousePressEvent(QMouseEvent *event)
{
    if (m_action != Action::None && event->button() == Qt::LeftButton) {
        m_pressed = true;
        update();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void MediaThumbnail::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_action != Action::None && event->button() == Qt::LeftButton) {
        const bool fire = m_pressed && rect().contains(event->position().toPoint());
        m_pressed = false;
        update();
        if (fire) {
            emit clicked();
        }
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

// -----------------------------------------------------------------------------
// ElidedLabel
// -----------------------------------------------------------------------------

ElidedLabel::ElidedLabel(const QString &text, QWidget *parent)
    : QWidget(parent)
    , m_text(text)
{
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setMinimumWidth(0);
    setFixedHeight(QFontMetrics(Theme::font(m_pixelSize)).height() + 2);
    setToolTip(text);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

void ElidedLabel::setText(const QString &text)
{
    m_text = text;
    setToolTip(text);
    update();
}

void ElidedLabel::setTextColor(const QColor &color)
{
    m_color = color;
    update();
}

void ElidedLabel::setPixelSize(int pixelSize)
{
    m_pixelSize = pixelSize;
    setFixedHeight(QFontMetrics(Theme::font(m_pixelSize, m_weight)).height() + 2);
    updateGeometry();
    update();
}

void ElidedLabel::setFontWeight(int weight)
{
    m_weight = weight;
    setFixedHeight(QFontMetrics(Theme::font(m_pixelSize, m_weight)).height() + 2);
    updateGeometry();
    update();
}

void ElidedLabel::setMonoFont(bool mono)
{
    if (m_mono == mono) {
        return;
    }
    m_mono = mono;
    setFixedHeight(QFontMetrics(labelFont()).height() + 2);
    updateGeometry();
    update();
}

QFont ElidedLabel::labelFont() const
{
    return m_mono ? Theme::monoFont(m_pixelSize, m_weight)
                  : Theme::font(m_pixelSize, m_weight);
}

QSize ElidedLabel::sizeHint() const
{
    const QFontMetrics metrics(labelFont());
    return QSize(metrics.horizontalAdvance(m_text), metrics.height() + 2);
}

QSize ElidedLabel::minimumSizeHint() const
{
    return QSize(0, QFontMetrics(labelFont()).height() + 2);
}

void ElidedLabel::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    const QFont font = labelFont();
    painter.setFont(font);
    painter.setPen(m_color);
    const QString shown =
        QFontMetrics(font).elidedText(m_text, Qt::ElideRight, width());
    painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, shown);
}

// -----------------------------------------------------------------------------
// ProgressBar
// -----------------------------------------------------------------------------

ProgressBar::ProgressBar(QWidget *parent)
    : QWidget(parent)
{
    setFixedHeight(4);
    setMinimumWidth(40);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void ProgressBar::setValue(int percent)
{
    m_value = qBound(0, percent, 100);
    update();
}

void ProgressBar::setBarColor(const QColor &color)
{
    m_barColor = color;
    update();
}

void ProgressBar::setTrackColor(const QColor &color)
{
    m_trackColor = color;
    update();
}

QSize ProgressBar::sizeHint() const
{
    return QSize(100, 4);
}

void ProgressBar::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF track(0, 0, width(), 4);
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_trackColor);
    painter.drawRoundedRect(track, 2, 2);
    if (m_value > 0) {
        const qreal filledWidth = std::max(4.0, width() * m_value / 100.0);
        painter.setBrush(m_barColor);
        painter.drawRoundedRect(QRectF(0, 0, qMin<qreal>(filledWidth, width()), 4), 2, 2);
    }
}

// -----------------------------------------------------------------------------
// SeekBar
// -----------------------------------------------------------------------------

SeekBar::SeekBar(QWidget *parent)
    : QWidget(parent)
{
    // 轨道只画 4px，但控件留 12px 高度作为点击/拖动热区。
    setFixedHeight(12);
    setMinimumWidth(40);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::NoFocus);
}

void SeekBar::setPosition(int permille)
{
    m_position = qBound(0, permille, 1000);
    update();
}

void SeekBar::setBarColor(const QColor &color)
{
    m_barColor = color;
    update();
}

void SeekBar::setTrackColor(const QColor &color)
{
    m_trackColor = color;
    update();
}

QSize SeekBar::sizeHint() const
{
    return QSize(100, 12);
}

int SeekBar::permilleFromX(qreal x) const
{
    if (width() <= 0) {
        return 0;
    }
    return qRound(qBound<qreal>(0.0, x / width(), 1.0) * 1000.0);
}

void SeekBar::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    constexpr qreal trackHeight = 4.0;
    const QRectF track(0, (height() - trackHeight) / 2.0, width(), trackHeight);
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_trackColor);
    painter.drawRoundedRect(track, 2, 2);

    const qreal fraction = m_position / 1000.0;
    const qreal filledWidth =
        m_position > 0 ? std::max(4.0, width() * fraction) : 0.0;
    if (filledWidth > 0) {
        painter.setBrush(m_barColor);
        painter.drawRoundedRect(
            QRectF(0, track.top(), qMin<qreal>(filledWidth, width()), trackHeight),
            2, 2);
    }

    // 设计稿没有常驻滑块；只在悬停或拖动时显示，避免静止时干扰画面。
    if (isEnabled() && (m_hovered || m_dragging)) {
        constexpr qreal knobRadius = 5.0;
        const qreal knobX =
            qBound(knobRadius, width() * fraction, width() - knobRadius);
        painter.setBrush(Theme::Text1);
        painter.drawEllipse(QPointF(knobX, height() / 2.0), knobRadius,
                            knobRadius);
    }
}

void SeekBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !isEnabled()) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_dragging = true;
    setPosition(permilleFromX(event->position().x()));
    emit scrubStarted(m_position);
    event->accept();
}

void SeekBar::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragging) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    setPosition(permilleFromX(event->position().x()));
    emit scrubbed(m_position);
    event->accept();
}

void SeekBar::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_dragging || event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    m_dragging = false;
    setPosition(permilleFromX(event->position().x()));
    update();
    emit scrubFinished(m_position);
    event->accept();
}

void SeekBar::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QWidget::enterEvent(event);
}

void SeekBar::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QWidget::leaveEvent(event);
}

// -----------------------------------------------------------------------------
// NavItem
// -----------------------------------------------------------------------------

NavItem::NavItem(Icons::Glyph glyph, const QString &text, const QString &badge, QWidget *parent)
    : QAbstractButton(parent)
    , m_glyph(glyph)
    , m_badge(badge)
{
    setText(text);
    setFixedHeight(34);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::NoFocus);
    setAccessibleName(text);
}

void NavItem::setActive(bool active)
{
    m_active = active;
    update();
}

void NavItem::setBadge(const QString &badge)
{
    if (m_badge == badge) {
        return;
    }
    m_badge = badge;
    update();
}

void NavItem::setAiBadge(bool ai)
{
    if (m_badgeAi == ai) {
        return;
    }
    m_badgeAi = ai;
    update();
}

QSize NavItem::sizeHint() const
{
    return QSize(180, 34);
}

void NavItem::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (m_active) {
        painter.setBrush(Theme::alpha(Theme::Primary, 0.14));
        painter.setPen(QPen(Theme::alpha(Theme::Primary, 0.25), 1.0));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
    } else if (m_hovered) {
        painter.setBrush(Theme::Surface2);
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
    }

    const QColor contentColor = m_active ? Theme::Primary
                                         : (m_hovered ? Theme::Text1 : Theme::Text2);
    Icons::paint(&painter, QRectF(10, (height() - 16) / 2.0, 16, 16), m_glyph,
                 contentColor, 2.0);

    const QFont f = Theme::font(13);
    painter.setFont(f);
    painter.setPen(contentColor);
    painter.drawText(QRect(36, 0, width() - 36 - (m_badge.isEmpty() ? 12 : 46), height()),
                     Qt::AlignLeft | Qt::AlignVCenter, text());

    if (!m_badge.isEmpty()) {
        const QFont bf = Theme::monoFont(10);
        const QFontMetrics metrics(bf);
        const int badgeWidth = metrics.horizontalAdvance(m_badge) + 12;
        const QRectF badgeRect(width() - 10 - badgeWidth, (height() - 17) / 2.0, badgeWidth, 17);
        if (m_badgeAi) {
            painter.setBrush(Theme::alpha(Theme::Ai, 0.13));
            painter.setPen(Qt::NoPen);
            painter.drawRoundedRect(badgeRect, 8.5, 8.5);
            painter.setFont(bf);
            painter.setPen(Theme::Ai);
        } else {
            painter.setBrush(m_active ? Theme::alpha(Theme::Primary, 0.20)
                                      : Theme::Surface3);
            painter.setPen(Qt::NoPen);
            painter.drawRoundedRect(badgeRect, 8.5, 8.5);
            painter.setFont(bf);
            painter.setPen(m_active ? Theme::Primary : Theme::Text2);
        }
        painter.drawText(badgeRect, Qt::AlignCenter, m_badge);
    }
}

void NavItem::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void NavItem::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

// -----------------------------------------------------------------------------
// CheckBox
// -----------------------------------------------------------------------------

CheckBox::CheckBox(const QString &text, QWidget *parent)
    : QAbstractButton(parent)
{
    setText(text);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover, true);
    setFont(Theme::font(13));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setFixedHeight(20);
    setAccessibleName(text);
}

QSize CheckBox::sizeHint() const
{
    const QFontMetrics metrics(Theme::font(13));
    return QSize(22 + metrics.horizontalAdvance(text()) + 4, 20);
}

void CheckBox::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF box(0.5, (height() - 14) / 2.0 + 0.5, 13, 13);
    if (isChecked()) {
        painter.setBrush(Theme::Primary);
        painter.setPen(QPen(Theme::Primary, 1.0));
    } else {
        painter.setBrush(Theme::Surface2);
        painter.setPen(QPen(m_hovered ? Theme::BorderStrong : Theme::Border, 1.0));
    }
    painter.drawRoundedRect(box, 3, 3);

    if (isChecked()) {
        Icons::paint(&painter, QRectF(3.5, (height() - 9) / 2.0, 9, 9), Icons::Glyph::Check,
                     Theme::OnAccent, 3.0);
    }

    painter.setFont(Theme::font(13));
    painter.setPen(m_hovered ? Theme::Text1 : Theme::Text2);
    painter.drawText(QRect(22, 0, width() - 22, height()), Qt::AlignLeft | Qt::AlignVCenter,
                     text());
}

void CheckBox::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void CheckBox::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

// -----------------------------------------------------------------------------
// SegmentTabs
// -----------------------------------------------------------------------------

SegmentTabs::SegmentTabs(const QStringList &labels, Style style, QWidget *parent)
    : QWidget(parent)
    , m_labels(labels)
    , m_style(style)
{
    setAttribute(Qt::WA_Hover, true);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFixedHeight(style == Segmented ? 33 : 31);
}

void SegmentTabs::setCurrentIndex(int index)
{
    if (index < 0 || index >= m_labels.size() || index == m_current) {
        return;
    }
    m_current = index;
    update();
    emit currentChanged(index);
}

void SegmentTabs::setPixelSize(int pixelSize)
{
    m_pixelSize = pixelSize;
    updateGeometry();
    update();
}

QSize SegmentTabs::sizeHint() const
{
    const QFontMetrics metrics(Theme::font(m_pixelSize));
    int width = 0;
    if (m_style == SoftTabs) {
        for (int i = 0; i < m_labels.size(); ++i) {
            width += metrics.horizontalAdvance(m_labels[i]) + 28;
            if (i < m_labels.size() - 1) {
                width += 4;
            }
        }
    } else {
        for (int i = 0; i < m_labels.size(); ++i) {
            width += metrics.horizontalAdvance(m_labels[i]) + 32;
        }
        width += 6;
    }
    return QSize(width, m_style == Segmented ? 33 : 31);
}

QRect SegmentTabs::tabRect(int index) const
{
    const QFontMetrics metrics(Theme::font(m_pixelSize));
    int x = 0;
    if (m_style == SoftTabs) {
        for (int i = 0; i < index; ++i) {
            x += metrics.horizontalAdvance(m_labels[i]) + 28 + 4;
        }
        return QRect(x, 0, metrics.horizontalAdvance(m_labels[index]) + 28, 31);
    }

    x = 3;
    for (int i = 0; i < index; ++i) {
        x += metrics.horizontalAdvance(m_labels[i]) + 32;
    }
    return QRect(x, 3, metrics.horizontalAdvance(m_labels[index]) + 32, 27);
}

int SegmentTabs::tabAt(const QPoint &point) const
{
    for (int i = 0; i < m_labels.size(); ++i) {
        if (tabRect(i).contains(point)) {
            return i;
        }
    }
    return -1;
}

void SegmentTabs::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setFont(Theme::font(m_pixelSize));

    if (m_style == Segmented) {
        painter.setBrush(Theme::Surface2);
        painter.setPen(QPen(Theme::Border, 1.0));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
    }

    for (int i = 0; i < m_labels.size(); ++i) {
        const QRect rect = tabRect(i);
        const bool active = i == m_current;
        if (m_style == SoftTabs) {
            if (active) {
                painter.setBrush(Theme::alpha(Theme::Primary, 0.14));
                painter.setPen(Qt::NoPen);
                painter.drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
            } else if (m_hovered == i) {
                painter.setBrush(Theme::Surface2);
                painter.setPen(Qt::NoPen);
                painter.drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
            }
        } else if (active) {
            painter.setBrush(Theme::Primary);
            painter.setPen(Qt::NoPen);
            painter.drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        }

        QFont f = Theme::font(m_pixelSize, active ? 600 : 400);
        painter.setFont(f);
        painter.setPen(m_style == Segmented && active ? Theme::OnAccent
                                                     : (active ? Theme::Primary : Theme::Text2));
        painter.drawText(rect, Qt::AlignCenter, m_labels[i]);
    }
}

void SegmentTabs::mouseMoveEvent(QMouseEvent *event)
{
    const int hovered = tabAt(event->position().toPoint());
    if (hovered != m_hovered) {
        m_hovered = hovered;
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void SegmentTabs::leaveEvent(QEvent *event)
{
    m_hovered = -1;
    update();
    QWidget::leaveEvent(event);
}

void SegmentTabs::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const int index = tabAt(event->position().toPoint());
        if (index >= 0) {
            setCurrentIndex(index);
        }
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

// -----------------------------------------------------------------------------
// ChoiceButton
// -----------------------------------------------------------------------------

ChoiceButton::ChoiceButton(const QString &text, QWidget *parent)
    : QAbstractButton(parent)
{
    setText(text);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setFixedHeight(27);
}

void ChoiceButton::setSelected(bool selected)
{
    if (m_selected == selected) {
        return;
    }
    m_selected = selected;
    setChecked(selected);
    update();
}

QSize ChoiceButton::sizeHint() const
{
    const QFontMetrics metrics(Theme::font(12, m_selected ? 500 : 400));
    return QSize(metrics.horizontalAdvance(text()) + 21, 27);
}

void ChoiceButton::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void ChoiceButton::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void ChoiceButton::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (m_selected) {
        painter.setBrush(Theme::alpha(Theme::Primary, 0.14));
        painter.setPen(QPen(Theme::alpha(Theme::Primary, 0.60), 1.0));
    } else {
        painter.setBrush(m_hovered ? Theme::Surface3 : Theme::Surface2);
        painter.setPen(QPen(m_hovered ? Theme::BorderStrong : Theme::Border, 1.0));
    }
    painter.drawRoundedRect(box, 6, 6);

    painter.setFont(Theme::font(12, m_selected ? 500 : 400));
    painter.setPen(m_selected ? Theme::Primary : (m_hovered ? Theme::Text1 : Theme::Text2));
    painter.drawText(rect(), Qt::AlignCenter, text());
}

// -----------------------------------------------------------------------------
// Switch
// -----------------------------------------------------------------------------

Switch::Switch(QWidget *parent)
    : QAbstractButton(parent)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_animation = new QVariantAnimation(this);
    m_animation->setDuration(180);
    m_animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_animation, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) {
                m_knob = value.toReal();
                update();
            });
    connect(this, &QAbstractButton::toggled, this, [this](bool checked) {
        m_animation->stop();
        m_animation->setStartValue(m_knob);
        m_animation->setEndValue(checked ? 1.0 : 0.0);
        m_animation->start();
    });
}

QSize Switch::sizeHint() const
{
    return QSize(34, 20);
}

QSize Switch::minimumSizeHint() const
{
    return QSize(34, 20);
}

void Switch::setKnob(qreal knob)
{
    m_knob = knob;
    update();
}

void Switch::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool checked = isChecked();
    painter.setPen(QPen(checked ? Theme::Primary : Theme::BorderStrong, 1.0));
    painter.setBrush(checked ? Theme::Primary : Theme::Surface3);
    painter.drawRoundedRect(track, track.height() / 2.0, track.height() / 2.0);

    const qreal knobSide = 14.0;
    const qreal travel = track.width() - knobSide - 4.0;
    const qreal x = track.left() + 2.0 + travel * qBound<qreal>(0.0, m_knob, 1.0);
    const QRectF knob(x, track.top() + (track.height() - knobSide) / 2.0, knobSide,
                      knobSide);
    painter.setPen(Qt::NoPen);
    painter.setBrush(checked ? Theme::OnAccent : Theme::Text2);
    painter.drawEllipse(knob);
}

// -----------------------------------------------------------------------------
// SliderControl
// -----------------------------------------------------------------------------

SliderControl::SliderControl(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(20);
    setAccessibleName(QStringLiteral("固定倍速"));
}

void SliderControl::setRange(double minimum, double maximum, double step)
{
    m_minimum = minimum;
    m_maximum = qMax(minimum, maximum);
    m_step = qMax(0.001, step);
    setValue(m_value);
}

void SliderControl::setValue(double value)
{
    const double snapped = m_minimum
        + qRound((value - m_minimum) / m_step) * m_step;
    const double next = qBound(m_minimum, snapped, m_maximum);
    if (qAbs(next - m_value) < 0.0001) {
        return;
    }
    m_value = next;
    update();
    emit valueChanged(m_value);
}

qreal SliderControl::ratio() const
{
    if (m_maximum <= m_minimum) {
        return 0.0;
    }
    return (m_value - m_minimum) / (m_maximum - m_minimum);
}

QSize SliderControl::sizeHint() const
{
    return QSize(320, 20);
}

QRectF SliderControl::trackRect() const
{
    return QRectF(8, (height() - 4) / 2.0, qMax(1, width() - 16), 4);
}

void SliderControl::setValueFromX(qreal x)
{
    const QRectF track = trackRect();
    const qreal ratio = qBound<qreal>(0.0, (x - track.left()) / track.width(), 1.0);
    setValue(m_minimum + ratio * (m_maximum - m_minimum));
}

void SliderControl::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF track = trackRect();
    painter.setPen(Qt::NoPen);
    painter.setBrush(Theme::Surface3);
    painter.drawRoundedRect(track, 2, 2);

    const qreal r = qBound<qreal>(0.0, ratio(), 1.0);
    QRectF fill = track;
    fill.setWidth(track.width() * r);
    painter.setBrush(Theme::Primary);
    painter.drawRoundedRect(fill, 2, 2);

    const qreal knobX = track.left() + track.width() * r;
    const QRectF knob(knobX - 7.0, height() / 2.0 - 7.0, 14.0, 14.0);
    if (hasFocus()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(Theme::alpha(Theme::Primary, 0.22));
        painter.drawEllipse(knob.adjusted(-3, -3, 3, 3));
    }
    painter.setPen(QPen(Theme::Primary, 1.5));
    painter.setBrush(Theme::Surface1);
    painter.drawEllipse(knob.adjusted(0.75, 0.75, -0.75, -0.75));
}

void SliderControl::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_dragging = true;
        setFocus(Qt::MouseFocusReason);
        setValueFromX(event->position().x());
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void SliderControl::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragging) {
        setValueFromX(event->position().x());
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void SliderControl::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_dragging) {
        m_dragging = false;
        setValueFromX(event->position().x());
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void SliderControl::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Down:
        setValue(m_value - m_step);
        event->accept();
        return;
    case Qt::Key_Right:
    case Qt::Key_Up:
        setValue(m_value + m_step);
        event->accept();
        return;
    case Qt::Key_Home:
        setValue(m_minimum);
        event->accept();
        return;
    case Qt::Key_End:
        setValue(m_maximum);
        event->accept();
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void SliderControl::wheelEvent(QWheelEvent *event)
{
    if (event->angleDelta().y() > 0) {
        setValue(m_value + m_step);
    } else if (event->angleDelta().y() < 0) {
        setValue(m_value - m_step);
    }
    event->accept();
}

// -----------------------------------------------------------------------------
// StageStepper
// -----------------------------------------------------------------------------

StageStepper::StageStepper(const QStringList &labels, QWidget *parent)
    : QWidget(parent)
    , m_labels(labels)
{
    m_states = QVector<int>(labels.size(), Waiting);
    setFixedHeight(24);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void StageStepper::setStates(const QVector<int> &states)
{
    if (m_states == states) {
        return;
    }
    m_states = states;
    update();
}

QSize StageStepper::sizeHint() const
{
    return QSize(420, 24);
}

void StageStepper::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const int count = m_labels.size();
    if (count <= 0) {
        return;
    }
    const int size = 18;
    const int gap = 6;
    const QFont labelFont = Theme::font(11);
    const QFontMetrics metrics(labelFont);
    QVector<int> labelWidths;
    labelWidths.reserve(count);
    int used = 0;
    for (int i = 0; i < count; ++i) {
        const int width = metrics.horizontalAdvance(m_labels.at(i));
        labelWidths.append(width);
        used += size + gap + width;
    }
    const int lineSpace = count > 1
        ? qMax(14, (width() - used) / (count - 1))
        : 0;

    int x = 0;
    for (int i = 0; i < count; ++i) {
        const int state = m_states.value(i, Waiting);
        QColor fill;
        QColor border;
        QColor textColor;
        int weight = QFont::Normal;
        switch (state) {
        case Done:
            fill = Theme::Success;
            border = Theme::Success;
            textColor = Theme::Text2;
            break;
        case Active:
            fill = Theme::Primary;
            border = Theme::Primary;
            textColor = Theme::Text1;
            weight = 650;
            break;
        case Error:
            fill = Theme::alpha(Theme::Danger, 0.16);
            border = Theme::Danger;
            textColor = Theme::Danger;
            break;
        case Waiting:
        default:
            fill = Theme::Surface2;
            border = Theme::BorderStrong;
            textColor = Theme::Text3;
            break;
        }

        const QRectF circle(x, (height() - size) / 2.0, size, size);
        painter.setPen(QPen(border, 1.0));
        painter.setBrush(fill);
        painter.drawEllipse(circle.adjusted(0.5, 0.5, -0.5, -0.5));

        if (state == Done) {
            Icons::paint(&painter, circle.adjusted(5, 5, -5, -5), Icons::Glyph::Check,
                         Theme::OnAccent, 2.0);
        } else {
            painter.setFont(Theme::monoFont(10));
            painter.setPen(state == Error ? Theme::Danger : Theme::OnAccent);
            painter.drawText(circle, Qt::AlignCenter,
                             state == Error ? QStringLiteral("!")
                                            : QString::number(i + 1));
        }

        painter.setFont(Theme::font(11, weight));
        painter.setPen(textColor);
        painter.drawText(QRectF(x + size + gap, 0, labelWidths.at(i), height()),
                         Qt::AlignLeft | Qt::AlignVCenter, m_labels.at(i));

        x += size + gap + labelWidths.at(i);
        if (i < count - 1) {
            const QColor lineColor =
                state == Done ? Theme::alpha(Theme::Success, 0.6) : Theme::Border;
            painter.setPen(QPen(lineColor, 1.0));
            painter.drawLine(QPointF(x + 6, height() / 2.0),
                             QPointF(x + lineSpace - 6, height() / 2.0));
            x += lineSpace;
        }
    }
}

// -----------------------------------------------------------------------------
// FormField
// -----------------------------------------------------------------------------

FormField::FormField(const QString &labelText, QWidget *content, const QString &hint,
                     bool required, QWidget *parent)
    : QWidget(parent)
    , m_content(content)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *labelRow = new QWidget(this);
    m_labelLayout = new QHBoxLayout(labelRow);
    m_labelLayout->setContentsMargins(0, 0, 0, 6);
    m_labelLayout->setSpacing(3);
    m_labelLayout->addWidget(Ui::label(labelText, 12, 400, Theme::Text2, labelRow));
    if (required) {
        m_labelLayout->addWidget(
            Ui::label(QStringLiteral("*"), 12, 400, Theme::Danger, labelRow), 0,
            Qt::AlignTop);
    }
    m_labelLayout->addStretch(1);
    root->addWidget(labelRow);

    if (content) {
        content->setParent(this);
        root->addWidget(content);
    }

    if (!hint.isEmpty()) {
        // 富文本用于复刻设计稿 1.55 倍行高；普通 QLabel 的行距偏紧。
        m_hint = Ui::richLabel(
            QStringLiteral("<div style=\"line-height:155%%;\">%1</div>")
                .arg(hint.toHtmlEscaped()),
            11, Theme::Text3, this);
        m_hint->setWordWrap(true);
        m_hint->setContentsMargins(0, 2, 0, 0);
        m_hint->installEventFilter(this);
        root->addWidget(m_hint);
    }
}

bool FormField::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_hint && event->type() == QEvent::Resize) {
        adjustHintHeight();
    }
    return QWidget::eventFilter(watched, event);
}

void FormField::adjustHintHeight()
{
    if (!m_hint || m_hint->width() <= 0) {
        return;
    }
    QTextDocument doc;
    doc.setDefaultFont(m_hint->font());
    doc.setHtml(m_hint->text());
    doc.setTextWidth(m_hint->width());
    // 去掉文档底部留白，只保留设计稿的 5px 提示间距。
    const int target = qCeil(doc.size().height() - doc.documentMargin())
        + m_hint->contentsMargins().top() + m_hint->contentsMargins().bottom();
    if (target > 0 && m_hint->height() != target) {
        m_hint->setFixedHeight(target);
        m_hint->updateGeometry();
        updateGeometry();
    }
}

void FormField::setHintRichText(bool enabled)
{
    if (!m_hint) {
        return;
    }
    // Ui::richLabel 默认让标签对鼠标透明，富文本链接需要重新接收鼠标事件。
    m_hint->setAttribute(Qt::WA_TransparentForMouseEvents, !enabled);
    m_hint->setTextInteractionFlags(enabled ? Qt::TextBrowserInteraction
                                            : Qt::NoTextInteraction);
    m_hint->setOpenExternalLinks(enabled);
    // 富文本换行后高度会变化，需要让父级布局重新计算尺寸。
    m_hint->updateGeometry();
    updateGeometry();
}

void FormField::setLabelExtra(QWidget *widget)
{
    if (!widget || !m_labelLayout) {
        return;
    }
    // 放在末尾的 stretch 之后，与设计稿的 ml-auto 一致：靠右对齐。
    m_labelLayout->addWidget(widget, 0, Qt::AlignVCenter);
    updateGeometry();
}

// -----------------------------------------------------------------------------
// SelectBox
// -----------------------------------------------------------------------------

SelectBox::SelectBox(QWidget *parent)
    : QComboBox(parent)
{
    setFont(Theme::font(12));
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(35);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMaxVisibleItems(9);
    setStyleSheet(QStringLiteral(
        "QComboBox { background: transparent; border: none; padding: 0; }"
        "QComboBox::drop-down { border: none; width: 0px; }"
        "QComboBox QAbstractItemView { background: #1A1E28; color: #E9ECF4;"
        " border: 1px solid #343B4E; padding: 5px; outline: 0;"
        " selection-background-color: rgba(110,139,255,51); }"));
    polishPopup();
}

void SelectBox::polishPopup()
{
    if (!view()) {
        return;
    }
    view()->setFont(Theme::font(12));
    view()->setCursor(Qt::PointingHandCursor);
    if (view()->window()) {
        view()->window()->setStyleSheet(QStringLiteral(
            "QAbstractItemView { background:#1A1E28; color:#E9ECF4; border:1px solid #343B4E;"
            " border-radius:7px; padding:5px; outline:0;"
            " selection-background-color:rgba(110,139,255,51); selection-color:#E9ECF4; }"
            "QAbstractItemView::item { min-height:26px; padding:2px 8px; border-radius:5px; }"));
    }
}

QSize SelectBox::sizeHint() const
{
    return QSize(220, 35);
}

void SelectBox::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const bool focused = hasFocus();
    painter.setBrush(Theme::Surface2);
    painter.setPen(QPen(focused ? Theme::Primary : Theme::Border, 1.0));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);

    painter.setFont(Theme::font(12));
    painter.setPen(isEnabled() ? Theme::Text1 : Theme::Text3);
    painter.drawText(QRect(11, 0, width() - 38, height()), Qt::AlignLeft | Qt::AlignVCenter,
                     currentText());
    Icons::paint(&painter, QRectF(width() - 25, (height() - 12) / 2.0, 12, 12),
                 Icons::Glyph::ChevronDown, Theme::Text3, 2.0);
}

void SelectBox::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        if (view() && view()->isVisible()) {
            hidePopup();
        } else {
            showPopup();
        }
        event->accept();
        return;
    }
    QComboBox::mousePressEvent(event);
}

// -----------------------------------------------------------------------------
// InputField
// -----------------------------------------------------------------------------

InputField::InputField(QWidget *parent)
    : QWidget(parent)
{
    setFixedHeight(31);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFont(Theme::font(12));
    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(11, 1, 11, 1);
    m_layout->setSpacing(8);
    m_edit = new QLineEdit(this);
    m_edit->setFont(Theme::monoFont(12));
    m_edit->setStyleSheet(QStringLiteral(
        "QLineEdit { background: transparent; border: none; padding: 0; color: #E9ECF4;"
        " selection-background-color: #4A63BC; selection-color: #FFFFFF; }"));
    m_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
    m_layout->addWidget(m_edit, 1);
}

void InputField::setText(const QString &text)
{
    m_edit->setText(text);
}

QString InputField::text() const
{
    return m_edit->text();
}

void InputField::setPlaceholder(const QString &text)
{
    m_edit->setPlaceholderText(text);
}

void InputField::setPassword(bool password)
{
    m_edit->setEchoMode(password ? QLineEdit::Password : QLineEdit::Normal);
}

void InputField::setReadOnly(bool readOnly)
{
    m_edit->setReadOnly(readOnly);
    m_edit->setCursorPosition(0);
    if (readOnly) {
        m_edit->setStyleSheet(QStringLiteral(
            "QLineEdit { background: transparent; border: none; padding: 0; color: #9BA2B5; }"));
    }
    update();
}

void InputField::setMonoFont(bool mono)
{
    m_edit->setFont(mono ? Theme::monoFont(12) : Theme::font(12));
}

void InputField::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Theme::Surface2);
    painter.setPen(QPen(Theme::Border, 1.0));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
}

// -----------------------------------------------------------------------------
// Toast
// -----------------------------------------------------------------------------

Toast::Toast(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setFont(Theme::font(13));
    m_effect = new QGraphicsOpacityEffect(this);
    m_effect->setOpacity(1.0);
    setGraphicsEffect(m_effect);
    m_fadeAnimation = new QPropertyAnimation(m_effect, "opacity", this);
    m_fadeAnimation->setDuration(180);
    m_fadeAnimation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_fadeAnimation, &QPropertyAnimation::finished, this, [this] {
        if (m_effect->opacity() <= 0.01) {
            hide();
        }
    });
    m_slideAnimation = new QPropertyAnimation(this, "pos", this);
    m_slideAnimation->setDuration(200);
    m_slideAnimation->setEasingCurve(QEasingCurve::OutCubic);
    m_hideTimer = new QTimer(this);
    m_hideTimer->setSingleShot(true);
    connect(m_hideTimer, &QTimer::timeout, this, [this] {
        m_fadeAnimation->stop();
        m_fadeAnimation->setStartValue(m_effect->opacity());
        m_fadeAnimation->setEndValue(0.0);
        m_fadeAnimation->start();
    });
    hide();
}

void Toast::showMessage(const QString &text, int durationMs)
{
    m_text = text;
    m_durationMs = durationMs;
    const QFontMetrics metrics(Theme::font(13));
    const int w = qMin(parentWidget() ? parentWidget()->width() - 40 : 600,
                       metrics.horizontalAdvance(text) + 40);
    setFixedSize(qMax(120, w), 37);

    QPoint finalPosition;
    if (parentWidget()) {
        const int x = (parentWidget()->width() - width()) / 2;
        const int y = parentWidget()->height() - 34 - height();
        finalPosition = QPoint(x, y);
        move(x, y + 10);
    }

    raise();
    show();
    m_fadeAnimation->stop();
    m_fadeAnimation->setStartValue(0.0);
    m_fadeAnimation->setEndValue(1.0);
    m_fadeAnimation->start();
    if (parentWidget()) {
        m_slideAnimation->stop();
        m_slideAnimation->setStartValue(pos());
        m_slideAnimation->setEndValue(finalPosition);
        m_slideAnimation->start();
    }
    m_hideTimer->start(m_durationMs);
    update();
}

void Toast::reposition()
{
    if (!parentWidget() || !isVisible()) {
        return;
    }
    move((parentWidget()->width() - width()) / 2,
         parentWidget()->height() - 34 - height());
}

void Toast::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Theme::Surface3);
    painter.setPen(QPen(Theme::BorderStrong, 1.0));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
    painter.setFont(Theme::font(13));
    painter.setPen(Theme::Text1);
    painter.drawText(rect(), Qt::AlignCenter, m_text);
}
