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
/* 形象缩略图                                                           */
/* ------------------------------------------------------------------ */

AvatarPresetTile::AvatarPresetTile(const DigitalData::DigitalAvatar &avatar,
                                   bool selected, QWidget *parent)
    : QAbstractButton(parent)
    , m_avatar(avatar)
    , m_selected(selected)
{
    setCursor(Qt::PointingHandCursor);
    setMinimumHeight(58);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover, true);
    setText(avatar.name);
    setToolTip(QStringLiteral("使用预置数字人「%1」%2")
                   .arg(avatar.name,
                        avatar.gender.isEmpty()
                            ? QString()
                            : QStringLiteral("（%1）").arg(avatar.gender)));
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
    return QSize(100, 58);
}

void AvatarPresetTile::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(rect, 7, 7);
    painter.setClipPath(clip);

    painter.fillRect(rect, m_selected ? Theme::alpha(Theme::Primary, 0.12)
                                      : Theme::alpha(Theme::Surface2, 0.45));
    const QRectF imageRect = rect.adjusted(1, 1, -1, -1);
    QImage thumbnail;
    if (!m_avatar.thumbnailPath.isEmpty()) {
        thumbnail = QImage(m_avatar.thumbnailPath);
    }
    if (!thumbnail.isNull()) {
        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        Studio::paintImageCover(painter, imageRect, thumbnail);
        painter.restore();
    } else {
        Studio::paintDigitalAvatar(painter, imageRect, m_avatar.look);
    }

    QLinearGradient shade(rect.topLeft(), rect.bottomLeft());
    shade.setColorAt(0.45, QColor(4, 5, 9, 0));
    shade.setColorAt(1.0, QColor(4, 5, 9, 179));
    painter.fillRect(rect, shade);

    // 时长角标：已知时长时显示（预置数字人下载后才有）。
    if (!m_avatar.duration.isEmpty()) {
        const QFont smallFont = Theme::font(7);
        const QFontMetrics smallMetrics(smallFont);
        const QRectF durationBadge(
            rect.left() + 4, rect.top() + 4,
            smallMetrics.horizontalAdvance(m_avatar.duration) + 18, 13);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 140));
        painter.drawRoundedRect(durationBadge, 3, 3);
        Icons::paint(&painter,
                     QRectF(durationBadge.left() + 4,
                            durationBadge.center().y() - 4, 8, 8),
                     Icons::Glyph::Film, QColor(255, 255, 255, 217), 1.8);
        painter.setFont(smallFont);
        painter.setPen(QColor(255, 255, 255, 217));
        painter.drawText(durationBadge.adjusted(14, 0, -2, 0),
                         Qt::AlignLeft | Qt::AlignVCenter, m_avatar.duration);
    }

    if (m_selected) {
        const QRectF check(rect.right() - 18, rect.top() + 4, 14, 14);
        painter.setPen(QPen(Theme::Primary, 1.0));
        painter.setBrush(Theme::Primary);
        painter.drawEllipse(check);
        Icons::paint(&painter, check.adjusted(4, 4, -4, -4),
                     Icons::Glyph::Check, Theme::OnAccent, 2.4);
    }

    // 名称与「预置」标签。
    const QFont nameFont = Theme::font(9, QFont::Medium);
    const QFontMetrics nameMetrics(nameFont);
    const QString tag = QStringLiteral("预置");
    const QFont tagFont = Theme::font(7, QFont::Medium);
    const QFontMetrics tagMetrics(tagFont);
    const qreal tagWidth = m_avatar.preset
        ? tagMetrics.horizontalAdvance(tag) + 6
        : 0;
    const qreal nameWidth =
        qMax<qreal>(10, rect.width() - 12 - tagWidth - 4);
    painter.setFont(nameFont);
    painter.setPen(Qt::white);
    painter.drawText(
        QRectF(rect.left() + 6, rect.bottom() - 16, nameWidth, 13),
        Qt::AlignLeft | Qt::AlignVCenter,
        nameMetrics.elidedText(m_avatar.name, Qt::ElideRight,
                               static_cast<int>(nameWidth)));
    if (m_avatar.preset) {
        const QRectF tagRect(rect.left() + 6 + nameWidth + 2,
                             rect.bottom() - 15, tagWidth, 11);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Theme::alpha(Theme::Ai, 0.85));
        painter.drawRoundedRect(tagRect, 2, 2);
        painter.setFont(tagFont);
        painter.setPen(QColor(QStringLiteral("#1b1509")));
        painter.drawText(tagRect, Qt::AlignCenter, tag);
    }

    painter.setClipping(false);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(m_selected ? Theme::alpha(Theme::Primary, 0.6)
                                   : (m_hovered ? Theme::BorderStrong
                                                : Theme::Border),
                        1.0));
    painter.drawRoundedRect(rect, 7, 7);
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
        ? QStringLiteral("我的克隆 · 中文 · 自动识别")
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
