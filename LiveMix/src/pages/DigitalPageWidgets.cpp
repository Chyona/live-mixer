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
/* 性别标识与选中勾                                                     */
/* ------------------------------------------------------------------ */

namespace {

constexpr int kPresetTileHeight = 28;
constexpr int kAvatarOptionHeight = 33;
constexpr qreal kBadgeHeight = 13;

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
    const qreal checkSide = 10;
    const QRectF checkRect(rect.right() - 8 - checkSide,
                           centerY - checkSide / 2.0, checkSide, checkSide);
    const QString gender = m_avatar.gender.trimmed();
    const qreal genderWidth = badgeWidth(genderBadgeText(gender), 8);
    const QRectF genderRect(checkRect.left() - 6 - genderWidth,
                            centerY - kBadgeHeight / 2.0, genderWidth,
                            kBadgeHeight);
    paintGenderBadge(painter, genderRect, gender);

    const qreal nameLeft = rect.left() + 8;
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
