#include "DigitalPageWidgets.h"

#include "DigitalPageHelpers.h"

#include "../app/ApplicationStyle.h"
#include "../ui/Controls.h"
#include "../ui/DigitalPosters.h"
#include "../ui/Icons.h"
#include "../ui/StudioPosters.h"
#include "../ui/StudioWidgets.h"

#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

namespace DigitalUi {

/* ------------------------------------------------------------------ */
/* 播放角标与选中对勾                                                   */
/* ------------------------------------------------------------------ */

PlayBadgeWidget::PlayBadgeWidget(QWidget *parent)
    : QWidget(parent)
{
    setFixedSize(28, 28);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_timer = new QTimer(this);
    m_timer->setInterval(120);
    connect(m_timer, &QTimer::timeout, this, [this] {
        m_phase = (m_phase + 1) % 24;
        update();
    });
}

void PlayBadgeWidget::setPlaying(bool playing)
{
    if (m_playing == playing) {
        return;
    }
    m_playing = playing;
    if (playing) {
        m_timer->start();
    } else {
        m_timer->stop();
        m_phase = 0;
    }
    update();
}

void PlayBadgeWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect());
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, m_playing ? 158 : 71));
    painter.drawEllipse(rect);
    if (m_playing) {
        const qreal barWidth = 2;
        const qreal gap = 1.5;
        const qreal total = 3 * barWidth + 2 * gap;
        const qreal left = rect.center().x() - total / 2.0;
        for (int index = 0; index < 3; ++index) {
            const int height = 4 + ((index + m_phase / 4) % 3) * 3;
            const QRectF bar(left + index * (barWidth + gap),
                             rect.center().y() - height / 2.0, barWidth,
                             height);
            painter.setBrush(Qt::white);
            painter.drawRoundedRect(bar, 1, 1);
        }
    } else {
        Icons::paint(&painter,
                     QRectF(rect.center().x() - 3.5,
                            rect.center().y() - 4.5, 8, 9),
                     Icons::Glyph::Play, QColor(255, 255, 255, 235), 1.6);
    }
}

CheckDotWidget::CheckDotWidget(QWidget *parent)
    : QWidget(parent)
{
    setFixedSize(13, 13);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

void CheckDotWidget::setSelected(bool selected)
{
    if (m_selected == selected) {
        return;
    }
    m_selected = selected;
    update();
}

void CheckDotWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (m_selected) {
        painter.setPen(QPen(Theme::Primary, 1.0));
        painter.setBrush(Theme::Primary);
        painter.drawEllipse(rect);
        Icons::paint(&painter, rect.adjusted(4, 4, -4, -4), Icons::Glyph::Check,
                     Theme::OnAccent, 2.4);
    } else {
        painter.setPen(QPen(Theme::BorderStrong, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(rect);
    }
}

/* ------------------------------------------------------------------ */
/* 性别标识与选中勾                                                     */
/* ------------------------------------------------------------------ */

namespace {

constexpr int kPresetTileHeight = 34;
constexpr int kAvatarOptionHeight = 33;
constexpr qreal kBadgeHeight = 13;

// 彩色人形标识：预置形象、我的形象与形象库共用同一个 22px 图标。
void paintAvatarMark(QPainter &painter, const QRectF &rect,
                     const QColor &accent)
{
    painter.setPen(QPen(QColor(accent.red(), accent.green(), accent.blue(), 77),
                        1.0));
    painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 31));
    painter.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);

    const qreal scale = rect.width() / 24.0;
    const QPointF origin = rect.topLeft();
    painter.setPen(Qt::NoPen);
    painter.setBrush(accent);
    painter.drawEllipse(origin + QPointF(12 * scale, 7.6 * scale),
                        3.6 * scale, 3.6 * scale);
    QPainterPath body;
    body.moveTo(origin + QPointF(4.9 * scale, 20 * scale));
    body.cubicTo(origin + QPointF(5.4 * scale, 16.1 * scale),
                 origin + QPointF(8.3 * scale, 13.9 * scale),
                 origin + QPointF(12 * scale, 13.9 * scale));
    body.cubicTo(origin + QPointF(15.7 * scale, 13.9 * scale),
                 origin + QPointF(18.6 * scale, 16.1 * scale),
                 origin + QPointF(19.1 * scale, 20 * scale));
    body.cubicTo(origin + QPointF(19.13 * scale, 20.3 * scale),
                 origin + QPointF(18.9 * scale, 20.55 * scale),
                 origin + QPointF(18.6 * scale, 20.55 * scale));
    body.lineTo(origin + QPointF(5.4 * scale, 20.55 * scale));
    body.cubicTo(origin + QPointF(5.1 * scale, 20.55 * scale),
                 origin + QPointF(4.87 * scale, 20.3 * scale),
                 origin + QPointF(4.9 * scale, 20 * scale));
    body.closeSubpath();
    painter.drawPath(body);
}

QString genderBadgeText(const QString &gender)
{
    const QString trimmed = gender.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("未知") : trimmed;
}

QColor genderBadgeTextColor(const QString &gender)
{
    if (gender == QStringLiteral("男")) {
        return QColor(QStringLiteral("#9DB2FF"));
    }
    if (gender == QStringLiteral("女")) {
        return QColor(QStringLiteral("#FF9FB8"));
    }
    return Theme::Text3;
}

QColor genderBadgeBackground(const QString &gender)
{
    if (gender == QStringLiteral("男")) {
        return QColor(0x6E, 0x8B, 0xFF, 36);
    }
    if (gender == QStringLiteral("女")) {
        return QColor(0xFF, 0x8A, 0xA8, 36);
    }
    return Theme::Surface3;
}

QFont badgeFont(int pixelSize)
{
    return Theme::font(pixelSize, QFont::Medium);
}

qreal badgeWidth(const QString &text, int pixelSize)
{
    return QFontMetrics(badgeFont(pixelSize)).horizontalAdvance(text) + 8;
}

void paintBadge(QPainter &painter, const QRectF &rect, const QString &text,
                const QColor &color, const QColor &background, int pixelSize,
                qreal radius)
{
    painter.setPen(Qt::NoPen);
    painter.setBrush(background);
    painter.drawRoundedRect(rect, radius, radius);
    painter.setFont(badgeFont(pixelSize));
    painter.setPen(color);
    painter.drawText(rect, Qt::AlignCenter, text);
}

void paintGenderBadge(QPainter &painter, const QRectF &rect,
                      const QString &gender)
{
    paintBadge(painter, rect, genderBadgeText(gender),
               genderBadgeTextColor(gender), genderBadgeBackground(gender), 8,
               3);
}

} // namespace

QLabel *avatarMarkWidget(const DigitalData::DigitalAvatar &avatar, int size,
                         QWidget *parent)
{
    constexpr qreal kPixelRatio = 2.0;
    QPixmap pixmap(qRound(size * kPixelRatio), qRound(size * kPixelRatio));
    pixmap.setDevicePixelRatio(kPixelRatio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    paintAvatarMark(painter, QRectF(0, 0, size, size), avatar.accent);
    painter.end();
    auto *label = new QLabel(parent);
    label->setPixmap(pixmap);
    label->setFixedSize(size, size);
    label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    return label;
}

/* ------------------------------------------------------------------ */
/* 卡片页签                                                             */
/* ------------------------------------------------------------------ */

TabBar::TabBar(const QStringList &labels, const QVector<int> &counts,
               QWidget *parent)
    : QWidget(parent)
    , m_labels(labels)
    , m_counts(counts)
{
    setFixedHeight(26);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover, true);
}

void TabBar::setCurrentIndex(int index)
{
    const int next = qBound(0, index, m_labels.size() - 1);
    if (m_current == next) {
        return;
    }
    m_current = next;
    update();
    emit currentChanged(next);
}

void TabBar::setCounts(const QVector<int> &counts)
{
    m_counts = counts;
    update();
}

QSize TabBar::sizeHint() const
{
    return QSize(180, 26);
}

void TabBar::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const qreal baseline = height() - 1.0;
    painter.setPen(QPen(Theme::Border, 1.0));
    painter.drawLine(QPointF(0, baseline), QPointF(width(), baseline));

    m_hitAreas.clear();
    const QFont labelFont = Theme::font(10, QFont::Medium);
    const QFont countFont = Theme::monoFont(8);
    const QFontMetrics labelMetrics(labelFont);
    const QFontMetrics countMetrics(countFont);
    qreal x = 0;
    for (int index = 0; index < m_labels.size(); ++index) {
        const int count = m_counts.value(index, 0);
        const QString countText = QString::number(count);
        const qreal countWidth = countMetrics.horizontalAdvance(countText) + 8;
        const qreal tabWidth =
            labelMetrics.horizontalAdvance(m_labels.at(index)) + 6 + countWidth;
        const QRectF tabRect(x, 0, tabWidth, height() - 2);
        m_hitAreas.append(tabRect.toRect());

        const bool active = index == m_current;
        const bool hovered = index == m_hovered;
        painter.setFont(labelFont);
        painter.setPen(active ? Theme::Text1
                              : (hovered ? Theme::Text2 : Theme::Text3));
        painter.drawText(QRectF(x, 0, labelMetrics.horizontalAdvance(
                                             m_labels.at(index)),
                                height() - 2),
                         Qt::AlignLeft | Qt::AlignVCenter, m_labels.at(index));

        const QRectF badgeRect(x + labelMetrics.horizontalAdvance(
                                       m_labels.at(index)) + 6,
                               (height() - 2 - 13) / 2.0, countWidth, 13);
        painter.setPen(Qt::NoPen);
        painter.setBrush(active ? Theme::alpha(Theme::Primary, 0.14)
                                : Theme::Surface3);
        painter.drawRoundedRect(badgeRect, 3, 3);
        painter.setFont(countFont);
        painter.setPen(active ? Theme::Primary : Theme::Text3);
        painter.drawText(badgeRect, Qt::AlignCenter, countText);

        if (active) {
            painter.setPen(QPen(Theme::Primary, 2.0));
            painter.drawLine(QPointF(x, baseline - 0.5),
                             QPointF(x + tabWidth, baseline - 0.5));
        }
        x += tabWidth + 18;
    }
}

void TabBar::mouseMoveEvent(QMouseEvent *event)
{
    const int index = indexAt(event->pos());
    if (index != m_hovered) {
        m_hovered = index;
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void TabBar::mousePressEvent(QMouseEvent *event)
{
    const int index = indexAt(event->pos());
    if (index >= 0) {
        setCurrentIndex(index);
    }
    QWidget::mousePressEvent(event);
}

void TabBar::leaveEvent(QEvent *event)
{
    m_hovered = -1;
    update();
    QWidget::leaveEvent(event);
}

int TabBar::indexAt(const QPoint &point) const
{
    for (int index = 0; index < m_hitAreas.size(); ++index) {
        if (m_hitAreas.at(index).contains(point)) {
            return index;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* 预置形象快捷位                                                       */
/* ------------------------------------------------------------------ */

AvatarPresetTile::AvatarPresetTile(const DigitalData::DigitalAvatar &avatar,
                                   bool selected, QWidget *parent)
    : QAbstractButton(parent)
    , m_avatar(avatar)
    , m_selected(selected)
{
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(kPresetTileHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover, true);
    setText(avatar.name);
    const QString genderLabel =
        avatar.gender.trimmed().isEmpty() ? QStringLiteral("未标注性别")
                                          : avatar.gender.trimmed();
    setToolTip(QStringLiteral("%1 · %2").arg(avatar.name, genderLabel));
    setAccessibleName(
        QStringLiteral("%1，%2").arg(avatar.name, genderLabel));
}

void AvatarPresetTile::setSelected(bool selected)
{
    if (m_selected == selected) {
        return;
    }
    m_selected = selected;
    update();
}

QSize AvatarPresetTile::sizeHint() const
{
    return QSize(100, kPresetTileHeight);
}

void AvatarPresetTile::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);

    QColor background = Theme::alpha(Theme::Surface2, 0.45);
    QColor border = Theme::Border;
    if (m_selected) {
        background = Theme::alpha(Theme::Primary, 0.12);
        border = Theme::alpha(Theme::Primary, 0.60);
    } else if (m_hovered) {
        background = Theme::alpha(Theme::Surface3, 0.35);
        border = Theme::BorderStrong;
    }
    painter.setPen(QPen(border, 1.0));
    painter.setBrush(background);
    painter.drawRoundedRect(rect, 7, 7);

    const qreal centerY = rect.center().y();
    const QRectF markRect(rect.left() + 6, centerY - 11, 22, 22);
    paintAvatarMark(painter, markRect, m_avatar.accent);

    const qreal checkSide = 10;
    const QRectF checkRect(rect.right() - 8 - checkSide,
                           centerY - checkSide / 2.0, checkSide, checkSide);
    const QString gender = m_avatar.gender.trimmed();
    const qreal genderWidth = badgeWidth(genderBadgeText(gender), 8);
    const QRectF genderRect(checkRect.left() - 6 - genderWidth,
                            centerY - kBadgeHeight / 2.0, genderWidth,
                            kBadgeHeight);
    paintGenderBadge(painter, genderRect, gender);

    const qreal nameLeft = markRect.right() + 6;
    const qreal nameRight = genderRect.left() - 6;
    const QFont nameFont = Theme::font(10, QFont::Medium);
    const QFontMetrics nameMetrics(nameFont);
    const int nameWidth = qMax(0, int(nameRight - nameLeft));
    painter.setFont(nameFont);
    painter.setPen(Theme::Text1);
    painter.drawText(
        QRectF(nameLeft, rect.top(), nameWidth, rect.height()),
        Qt::AlignLeft | Qt::AlignVCenter,
        nameMetrics.elidedText(m_avatar.name, Qt::ElideRight, nameWidth));

    if (m_selected) {
        Icons::paint(&painter, checkRect, Icons::Glyph::Check, Theme::Primary,
                     2.2);
    }
}

void AvatarPresetTile::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void AvatarPresetTile::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

/* ------------------------------------------------------------------ */
/* 我的形象条目                                                         */
/* ------------------------------------------------------------------ */

MyAvatarTile::MyAvatarTile(const DigitalData::DigitalAvatar &avatar,
                           bool selected, QWidget *parent)
    : QWidget(parent)
    , m_avatar(avatar)
    , m_selected(selected)
{
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(kPresetTileHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover, true);
    setToolTip(QStringLiteral("%1 · 我的形象").arg(avatar.name));
    setAccessibleName(QStringLiteral("%1，我的形象").arg(avatar.name));

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 4, 4, 4);
    layout->setSpacing(6);
    layout->addWidget(avatarMarkWidget(avatar, 22, this), 0, Qt::AlignVCenter);
    auto *name = new ElidedLabel(avatar.name, this);
    name->setPixelSize(10);
    name->setFontWeight(QFont::Medium);
    name->setTextColor(Theme::Text1);
    name->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    layout->addWidget(name, 1, Qt::AlignVCenter);
    auto *check = new QLabel(this);
    check->setFixedSize(10, 10);
    check->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    check->setVisible(m_selected);
    if (m_selected) {
        QPixmap pixmap(20, 20);
        pixmap.setDevicePixelRatio(2.0);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        Icons::paint(&painter, QRectF(0, 0, 10, 10), Icons::Glyph::Check,
                     Theme::Primary, 2.2);
        painter.end();
        check->setPixmap(pixmap);
    }
    layout->addWidget(check, 0, Qt::AlignVCenter);

    auto *rename = new GlyphButton(Icons::Glyph::Pencil, 20, this);
    rename->setGlyphSize(9);
    rename->setColors(Theme::alpha(Theme::Text3, 0.7), Theme::Primary);
    rename->setBackgroundColors(Qt::transparent, Theme::Surface3);
    rename->setToolTipText(QStringLiteral("重命名"));
    rename->setAccessibleName(QStringLiteral("重命名我的形象%1").arg(avatar.name));
    connect(rename, &QAbstractButton::clicked, this,
            &MyAvatarTile::renameRequested);
    layout->addWidget(rename, 0, Qt::AlignVCenter);

    auto *remove = new GlyphButton(Icons::Glyph::Trash, 20, this);
    remove->setGlyphSize(9);
    remove->setColors(Theme::alpha(Theme::Text3, 0.7), Theme::Danger);
    remove->setBackgroundColors(Qt::transparent, Theme::Surface3);
    remove->setToolTipText(QStringLiteral("删除我的形象"));
    remove->setAccessibleName(QStringLiteral("删除我的形象%1").arg(avatar.name));
    connect(remove, &QAbstractButton::clicked, this,
            &MyAvatarTile::removeRequested);
    layout->addWidget(remove, 0, Qt::AlignVCenter);
}

void MyAvatarTile::setSelected(bool selected)
{
    if (m_selected == selected) {
        return;
    }
    m_selected = selected;
    update();
}

void MyAvatarTile::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(m_selected ? Theme::alpha(Theme::Primary, 0.55)
                                   : (m_hovered ? Theme::BorderStrong
                                                : Theme::Border),
                        1.0));
    painter.setBrush(m_selected ? Theme::alpha(Theme::Primary, 0.12)
                                : Theme::alpha(Theme::Surface2, 0.40));
    painter.drawRoundedRect(rect, 7, 7);
}

void MyAvatarTile::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QWidget::enterEvent(event);
}

void MyAvatarTile::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QWidget::leaveEvent(event);
}

void MyAvatarTile::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && rect().contains(event->pos())) {
        emit selectRequested();
    }
    QWidget::mouseReleaseEvent(event);
}

/* ------------------------------------------------------------------ */
/* 形象库候选项                                                         */
/* ------------------------------------------------------------------ */

AvatarOptionTile::AvatarOptionTile(const DigitalData::DigitalAvatar &avatar,
                                   bool selected, bool current,
                                   QWidget *parent)
    : QAbstractButton(parent)
    , m_avatar(avatar)
    , m_selected(selected)
    , m_current(current)
{
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(kAvatarOptionHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover, true);
    setText(avatar.name);
    const QString genderLabel =
        avatar.gender.trimmed().isEmpty() ? QStringLiteral("未标注性别")
                                          : avatar.gender.trimmed();
    setToolTip(QStringLiteral("%1 · %2").arg(avatar.name, genderLabel));
    setAccessibleName(QStringLiteral("%1，%2%3")
                          .arg(avatar.name, genderLabel,
                               current ? QStringLiteral("，当前使用")
                                       : QString()));
}

void AvatarOptionTile::setSelected(bool selected)
{
    if (m_selected == selected) {
        return;
    }
    m_selected = selected;
    update();
}

QSize AvatarOptionTile::sizeHint() const
{
    return QSize(160, kAvatarOptionHeight);
}

void AvatarOptionTile::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);

    QColor background = Theme::alpha(Theme::Surface2, 0.40);
    QColor border = Theme::Border;
    if (m_selected) {
        background = Theme::alpha(Theme::Primary, 0.16);
        border = Theme::alpha(Theme::Primary, 0.55);
    } else if (m_hovered) {
        background = Theme::alpha(Theme::Surface3, 0.35);
        border = Theme::BorderStrong;
    }
    painter.setPen(QPen(border, 1.0));
    painter.setBrush(background);
    painter.drawRoundedRect(rect, 8, 8);

    const qreal centerY = rect.center().y();
    const QRectF radioRect(rect.left() + 10, centerY - 6.5, 13, 13);
    if (m_selected) {
        painter.setPen(QPen(Theme::Primary, 1.0));
        painter.setBrush(Theme::Primary);
        painter.drawEllipse(radioRect);
        Icons::paint(&painter, radioRect.adjusted(4, 4, -4, -4),
                     Icons::Glyph::Check, Theme::OnAccent, 2.4);
    } else {
        painter.setPen(QPen(m_hovered ? Theme::alpha(Theme::Primary, 0.50)
                                      : Theme::BorderStrong,
                            1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(radioRect);
    }

    const QString gender = m_avatar.gender.trimmed();
    const qreal genderWidth = badgeWidth(genderBadgeText(gender), 8);
    const QRectF genderRect(rect.right() - 10 - genderWidth,
                            centerY - kBadgeHeight / 2.0, genderWidth,
                            kBadgeHeight);
    paintGenderBadge(painter, genderRect, gender);

    qreal rightEdge = genderRect.left() - 8;
    if (m_current) {
        const QString currentText = QStringLiteral("当前");
        const qreal currentWidth = badgeWidth(currentText, 7);
        const QRectF currentRect(rightEdge - currentWidth,
                                 centerY - kBadgeHeight / 2.0, currentWidth,
                                 kBadgeHeight);
        paintBadge(painter, currentRect, currentText, Theme::Primary,
                   Theme::alpha(Theme::Primary, 0.14), 7, 2);
        rightEdge = currentRect.left() - 8;
    }

    const qreal nameLeft = radioRect.right() + 8;
    const QFont nameFont = Theme::font(10, QFont::Medium);
    const QFontMetrics nameMetrics(nameFont);
    const int nameWidth = qMax(0, int(rightEdge - nameLeft));
    painter.setFont(nameFont);
    painter.setPen(Theme::Text1);
    painter.drawText(
        QRectF(nameLeft, rect.top(), nameWidth, rect.height()),
        Qt::AlignLeft | Qt::AlignVCenter,
        nameMetrics.elidedText(m_avatar.name, Qt::ElideRight, nameWidth));
}

void AvatarOptionTile::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void AvatarOptionTile::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

/* ------------------------------------------------------------------ */
/* 「全部 N 个」入口                                                    */
/* ------------------------------------------------------------------ */

PresetLibraryButton::PresetLibraryButton(int count, QWidget *parent)
    : QAbstractButton(parent)
    , m_text(QStringLiteral("全部 %1 个").arg(count))
{
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFixedHeight(20);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setText(m_text);
    setAccessibleName(m_text);
}

QSize PresetLibraryButton::sizeHint() const
{
    const QFontMetrics metrics(Theme::font(9, QFont::Medium));
    return QSize(metrics.horizontalAdvance(m_text) + 2 + 10 + 12, 20);
}

void PresetLibraryButton::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (m_hovered) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(Theme::Surface3);
        painter.drawRoundedRect(rect, 4, 4);
    }
    const QColor color = m_hovered ? Theme::Primary : Theme::Text3;
    const QFont font = Theme::font(9, QFont::Medium);
    const QFontMetrics metrics(font);
    painter.setFont(font);
    painter.setPen(color);
    painter.drawText(QRectF(rect.left() + 6, rect.top(),
                            metrics.horizontalAdvance(m_text), rect.height()),
                     Qt::AlignLeft | Qt::AlignVCenter, m_text);
    Icons::paint(&painter,
                 QRectF(rect.right() - 6 - 10, rect.center().y() - 5, 10, 10),
                 Icons::Glyph::ChevronRight, color, 2.0);
}

void PresetLibraryButton::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void PresetLibraryButton::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

/* ------------------------------------------------------------------ */
/* 虚线拖放区                                                           */
/* ------------------------------------------------------------------ */

DashedDropArea::DashedDropArea(QWidget *parent)
    : QWidget(parent)
{
    setAcceptDrops(true);
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(20, 18, 20, 18);
    m_layout->setSpacing(8);
    m_layout->setAlignment(Qt::AlignCenter);
}

void DashedDropArea::setDragging(bool dragging)
{
    if (m_dragging == dragging) {
        return;
    }
    m_dragging = dragging;
    update();
}

void DashedDropArea::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(rect, 9, 9);
    painter.setClipPath(clip);
    if (m_dragging) {
        painter.fillRect(rect, Theme::alpha(Theme::Primary, 0.14));
    } else {
        painter.fillRect(rect, Theme::alpha(Theme::Surface2, 0.25));
        QRadialGradient glow(rect.center().x(), rect.top(),
                             rect.height() * 1.2);
        glow.setColorAt(0, QColor(255, 178, 36, 20));
        glow.setColorAt(0.62, QColor(255, 178, 36, 0));
        painter.fillRect(rect, glow);
    }
    painter.setClipping(false);
    QPen pen(m_dragging ? Theme::alpha(Theme::Primary, 0.7)
                        : Theme::alpha(Theme::BorderStrong, 0.7),
             1.0, Qt::DashLine);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(rect, 9, 9);
}

void DashedDropArea::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        setDragging(true);
        event->acceptProposedAction();
    }
}

void DashedDropArea::dragLeaveEvent(QDragLeaveEvent *event)
{
    setDragging(false);
    QWidget::dragLeaveEvent(event);
}

void DashedDropArea::dropEvent(QDropEvent *event)
{
    setDragging(false);
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        }
    }
    if (!paths.isEmpty()) {
        event->acceptProposedAction();
        emit filesDropped(paths);
    }
}

/* ------------------------------------------------------------------ */
/* 模板卡                                                               */
/* ------------------------------------------------------------------ */

TemplateTileButton::TemplateTileButton(const QString &templateId,
                                       DigitalData::AvatarLook look,
                                       bool selected, QWidget *parent)
    : QAbstractButton(parent)
    , m_templateId(templateId)
    , m_selected(selected)
{
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    const DigitalData::DigitalTemplate tmpl =
        DigitalData::getTemplate(templateId);
    setText(tmpl.name);
    setToolTip(QStringLiteral("%1，%2").arg(tmpl.name, tmpl.tagline));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 5);
    layout->setSpacing(0);
    auto *posterHost = new QWidget(this);
    posterHost->setFixedHeight(78);
    auto *grid = new QGridLayout(posterHost);
    grid->setContentsMargins(0, 0, 0, 0);
    auto *poster = new Studio::DigitalPosterWidget(posterHost);
    Studio::DigitalPosterSpec spec;
    spec.templateId = templateId;
    spec.look = look;
    spec.title = tmpl.headline;
    spec.caption = tmpl.caption;
    spec.badge = tmpl.name;
    spec.size = 0;
    poster->setSpec(spec);
    grid->addWidget(poster, 0, 0);
    m_check = checkBadge(14, Theme::Primary, posterHost);
    m_check->setObjectName(QStringLiteral("digitalTemplateCheck"));
    m_check->setVisible(selected);
    grid->addWidget(m_check, 0, 0, Qt::AlignTop | Qt::AlignRight);
    layout->addWidget(posterHost);

    auto *nameRow = new QWidget(this);
    auto *nameLayout = new QHBoxLayout(nameRow);
    nameLayout->setContentsMargins(5, 5, 5, 3);
    nameLayout->setSpacing(4);
    auto *dot = new QWidget(nameRow);
    dot->setFixedSize(6, 6);
    dot->setStyleSheet(QStringLiteral("background:%1;border-radius:3px;")
                           .arg(tmpl.accent.name()));
    nameLayout->addWidget(dot, 0, Qt::AlignVCenter);
    nameLayout->addWidget(Ui::label(tmpl.name, 10, QFont::Medium, Theme::Text1,
                                    nameRow));
    auto *tagline = new ElidedLabel(tmpl.tagline, nameRow);
    tagline->setPixelSize(8);
    tagline->setTextColor(Theme::Text3);
    nameLayout->addWidget(tagline, 1);
    layout->addWidget(nameRow);
}

void TemplateTileButton::setSelected(bool selected)
{
    if (m_selected == selected) {
        return;
    }
    m_selected = selected;
    if (m_check) {
        m_check->setVisible(selected);
        m_check->raise();
    }
    update();
}

void TemplateTileButton::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(m_selected ? Theme::alpha(Theme::Primary, 0.55)
                                   : (m_hovered ? Theme::BorderStrong
                                                : Theme::Border),
                        1.0));
    painter.setBrush(m_selected ? Theme::alpha(Theme::Primary, 0.12)
                                : Theme::alpha(Theme::Surface2, 0.40));
    painter.drawRoundedRect(rect, 8, 8);
}

void TemplateTileButton::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void TemplateTileButton::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

/* ------------------------------------------------------------------ */
/* 音色选项                                                             */
/* ------------------------------------------------------------------ */

VoiceOptionTile::VoiceOptionTile(const DigitalData::DigitalVoice &voice,
                                 bool selected, bool current, QWidget *parent)
    : QAbstractButton(parent)
    , m_voice(voice)
    , m_selected(selected)
{
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setMinimumHeight(42);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setText(voice.name);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(7);

    auto *orbHost = new QWidget(this);
    orbHost->setFixedSize(28, 28);
    auto *orb = voiceOrb(voice, 28, orbHost);
    orb->move(0, 0);
    m_badge = new PlayBadgeWidget(orbHost);
    m_badge->move(0, 0);
    m_badge->raise();
    layout->addWidget(orbHost, 0, Qt::AlignVCenter);

    auto *texts = new QWidget(this);
    auto *textsLayout = new QVBoxLayout(texts);
    textsLayout->setContentsMargins(0, 0, 0, 0);
    textsLayout->setSpacing(1);
    auto *nameRow = new QHBoxLayout;
    nameRow->setContentsMargins(0, 0, 0, 0);
    nameRow->setSpacing(4);
    auto *name = new ElidedLabel(voice.name, texts);
    name->setPixelSize(10);
    name->setFontWeight(QFont::Medium);
    name->setTextColor(Theme::Text1);
    nameRow->addWidget(name, 1);
    if (voice.cloned) {
        nameRow->addWidget(Studio::tagLabel(QStringLiteral("克隆"), Theme::Ai,
                                            Studio::aiSoft(), 7, texts));
    } else if (voice.recommended) {
        nameRow->addWidget(Studio::tagLabel(QStringLiteral("荐"), Theme::Ai,
                                            Studio::aiSoft(), 7, texts));
    }
    if (current) {
        nameRow->addWidget(Studio::tagLabel(
            QStringLiteral("当前"), Theme::Primary,
            Theme::alpha(Theme::Primary, 0.14), 7, texts));
    }
    textsLayout->addLayout(nameRow);
    const QString meta = voice.cloned
        ? QStringLiteral("我的声音 · 中文 · 自动识别")
        : QStringList{voice.language, voice.gender, voice.scene}
              .join(QStringLiteral(" · "));
    auto *metaLabel = new ElidedLabel(meta, texts);
    metaLabel->setPixelSize(8);
    metaLabel->setTextColor(Theme::Text3);
    textsLayout->addWidget(metaLabel);
    layout->addWidget(texts, 1);

    m_check = new CheckDotWidget(this);
    m_check->setSelected(selected);
    layout->addWidget(m_check, 0, Qt::AlignVCenter);
}

void VoiceOptionTile::setSelected(bool selected)
{
    if (m_selected == selected) {
        return;
    }
    m_selected = selected;
    if (m_check) {
        m_check->setSelected(selected);
    }
    update();
}

void VoiceOptionTile::setPlaying(bool playing)
{
    if (m_badge) {
        m_badge->setPlaying(playing);
    }
}

void VoiceOptionTile::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(m_selected ? Theme::alpha(Theme::Primary, 0.55)
                                   : (m_hovered ? Theme::BorderStrong
                                                : Theme::Border),
                        1.0));
    painter.setBrush(m_selected ? Theme::alpha(Theme::Primary, 0.16)
                                : Theme::alpha(Theme::Surface2, 0.40));
    painter.drawRoundedRect(rect, 8, 8);
}

void VoiceOptionTile::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void VoiceOptionTile::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

/* ------------------------------------------------------------------ */
/* 声音授权确认                                                         */
/* ------------------------------------------------------------------ */

ConsentRow::ConsentRow(const QString &text, QWidget *parent)
    : QAbstractButton(parent)
    , m_text(text)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setText(QStringLiteral("声音授权确认"));
    setAccessibleDescription(text);
    setMinimumHeight(44);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(this, &QAbstractButton::toggled, this,
            [this](bool) { update(); });
}

void ConsentRow::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(m_hovered ? Theme::BorderStrong : Theme::Border, 1.0));
    painter.setBrush(Theme::alpha(Theme::Surface2, 0.40));
    painter.drawRoundedRect(rect, 7, 7);

    const QRectF box(rect.left() + 10, rect.top() + 10, 14, 14);
    if (isChecked()) {
        painter.setPen(QPen(Theme::Primary, 1.0));
        painter.setBrush(Theme::Primary);
        painter.drawRoundedRect(box, 3, 3);
        Icons::paint(&painter, box.adjusted(3, 3, -3, -3), Icons::Glyph::Check,
                     Theme::OnAccent, 2.4);
    } else {
        painter.setPen(QPen(Theme::BorderStrong, 1.0));
        painter.setBrush(Theme::Surface1);
        painter.drawRoundedRect(box, 3, 3);
    }

    painter.setFont(Theme::font(9));
    painter.setPen(Theme::Text2);
    const QRectF textRect = rect.adjusted(30, 7, -10, -7);
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter
                                   | Qt::TextWordWrap,
                     m_text);
}

void ConsentRow::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void ConsentRow::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

} // namespace DigitalUi
