// 文件作用：合并素材确认弹窗与「原素材列表」弹窗实现。
#include "MergeDialog.h"

#include "../core/MediaUtils.h"
#include "../media/FfmpegUtils.h"
#include "Controls.h"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWidget>

namespace {

constexpr int kSegmentCardWidth = 190;
constexpr int kSegmentThumbWidth = 174;
constexpr int kSegmentThumbHeight = 98;
constexpr int kSegmentSpacing = 10;
constexpr int kStripHeight = 206;

QString specSignature(const QString &probeJson)
{
    if (probeJson.trimmed().isEmpty()) {
        return QString();
    }
    QJsonParseError parseError;
    const QJsonDocument document =
        QJsonDocument::fromJson(probeJson.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return QString();
    }
    const QJsonArray streams =
        document.object().value(QStringLiteral("streams")).toArray();
    int width = 0;
    int height = 0;
    QString codec;
    QString fps;
    bool hasAudio = false;
    QString audioDesc;
    for (const QJsonValue &value : streams) {
        const QJsonObject stream = value.toObject();
        const QString type = stream.value(QStringLiteral("codec_type")).toString();
        if (type == QLatin1String("video") && width == 0) {
            const QJsonObject disposition =
                stream.value(QStringLiteral("disposition")).toObject();
            if (disposition.value(QStringLiteral("attached_pic")).toInt() == 1) {
                continue;
            }
            width = stream.value(QStringLiteral("width")).toInt();
            height = stream.value(QStringLiteral("height")).toInt();
            codec = stream.value(QStringLiteral("codec_name")).toString();
            QString rate = stream.value(QStringLiteral("avg_frame_rate")).toString();
            if (rate == QLatin1String("0/0")) {
                rate = stream.value(QStringLiteral("r_frame_rate")).toString();
            }
            fps = rate;
        } else if (type == QLatin1String("audio") && !hasAudio) {
            hasAudio = true;
            audioDesc = QStringLiteral("%1:%2:%3")
                            .arg(stream.value(QStringLiteral("codec_name")).toString())
                            .arg(stream.value(QStringLiteral("sample_rate")).toVariant().toString())
                            .arg(stream.value(QStringLiteral("channels")).toInt());
        }
    }
    if (width <= 0 || height <= 0) {
        return QString();
    }
    return QStringLiteral("%1x%2|%3|%4|%5|%6")
        .arg(width)
        .arg(height)
        .arg(codec, fps, hasAudio ? audioDesc : QStringLiteral("noaudio"));
}

} // namespace

MergeDialog::MergeDialog(const QVector<MediaSource> &sources, qint64 requiredBytes,
                         qint64 availableBytes, QWidget *parent)
    : ModalCard(QStringLiteral("合并素材"), 620, parent)
    , m_requiredBytes(qMax<qint64>(0, requiredBytes))
    , m_availableBytes(availableBytes)
{
    contentLayout()->setSpacing(12);

    const bool multi = sources.size() == 2;
    auto *hint = Ui::label(
        multi ? QStringLiteral("将按以下顺序合并为 1 条视频，可通过箭头调整顺序")
              : QStringLiteral("将按以下顺序合并为 1 条视频，可左右滚动查看，通过箭头调整顺序"),
        12, 400, Theme::Text3, this);
    hint->setWordWrap(true);
    contentLayout()->addWidget(hint);

    m_stripScroll = new QScrollArea(this);
    m_stripScroll->setWidgetResizable(true);
    m_stripScroll->setFrameShape(QFrame::NoFrame);
    m_stripScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_stripScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_stripScroll->setFixedHeight(kStripHeight);
    m_stripScroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }"));
    m_stripHost = new QWidget(m_stripScroll);
    m_stripHost->setAttribute(Qt::WA_TranslucentBackground, true);
    m_stripLayout = new QHBoxLayout(m_stripHost);
    m_stripLayout->setContentsMargins(0, 0, 0, 0);
    m_stripLayout->setSpacing(kSegmentSpacing);
    m_stripScroll->setWidget(m_stripHost);
    contentLayout()->addWidget(m_stripScroll);

    m_segments.reserve(sources.size());
    for (const MediaSource &source : sources) {
        SegmentCard item;
        item.source = source;
        m_segments.append(item);
    }
    buildStrip();

    qint64 totalMs = 0;
    for (const MediaSource &source : sources) {
        totalMs += source.durationMs;
    }
    m_totalLabel = Ui::label(
        QStringLiteral("共 %1 段 · 合计 %2")
            .arg(sources.size())
            .arg(MediaUtils::formatDuration(totalMs)),
        12, 500, Theme::Text1, this);
    contentLayout()->addWidget(m_totalLabel);

    m_mismatchLabel = Ui::label(
        QStringLiteral("素材规格不一致，将自动统一为第 1 段的画面规格，处理时间可能更长。"),
        11, 400, Theme::Warn, this);
    m_mismatchLabel->setWordWrap(true);
    m_mismatchLabel->setVisible(hasSpecMismatch());
    contentLayout()->addWidget(m_mismatchLabel);

    auto *nameLabel = Ui::label(QStringLiteral("合并后名称"), 12, 500, Theme::Text2, this);
    contentLayout()->addWidget(nameLabel);
    m_nameInput = new InputField(this);
    m_nameInput->setPlaceholder(QStringLiteral("填写合并后的视频名称"));
    if (m_nameInput->lineEdit()) {
        m_nameInput->lineEdit()->setMaxLength(80);
    }
    m_nameInput->setText(defaultTitle(sources));
    contentLayout()->addWidget(m_nameInput);

    m_diskWarningLabel = Ui::label(QString(), 11, 400, Theme::Warn, this);
    m_diskWarningLabel->setWordWrap(true);
    m_diskWarningLabel->setVisible(false);
    contentLayout()->addWidget(m_diskWarningLabel);

    auto *keepHint = Ui::label(
        QStringLiteral("原素材会保留在视频库中，合并后可对合并视频一键成片。"),
        11, 400, Theme::Text3, this);
    keepHint->setWordWrap(true);
    contentLayout()->addWidget(keepHint);

    auto *cancel = new Button(QStringLiteral("取消"), Button::Default, this);
    m_startButton = new Button(QStringLiteral("开始合并"), Button::Primary, this);
    connect(cancel, &QAbstractButton::clicked, this, [this] { emit closeRequested(); });
    connect(m_startButton, &QAbstractButton::clicked, this, [this] {
        if (!m_startButton->isEnabled()) {
            return;
        }
        emit mergeConfirmed(orderedSourceIds(), mergeTitle());
    });
    addFooterButton(cancel);
    addFooterButton(m_startButton);

    if (m_nameInput->lineEdit()) {
        connect(m_nameInput->lineEdit(), &QLineEdit::textChanged, this,
                [this] { refreshState(); });
    }
    refreshState();
}

QString MergeDialog::defaultTitle(const QVector<MediaSource> &sources)
{
    if (sources.isEmpty()) {
        return QStringLiteral("合并视频");
    }
    if (sources.size() == 2) {
        return QStringLiteral("%1 + %2")
            .arg(sources.at(0).title.trimmed(), sources.at(1).title.trimmed());
    }
    return QStringLiteral("%1 等 %2 段")
        .arg(sources.first().title.trimmed())
        .arg(sources.size());
}

QVector<qint64> MergeDialog::orderedSourceIds() const
{
    QVector<qint64> ids;
    ids.reserve(m_segments.size());
    for (const SegmentCard &segment : m_segments) {
        ids.append(segment.source.id);
    }
    return ids;
}

QString MergeDialog::mergeTitle() const
{
    return m_nameInput ? m_nameInput->text().trimmed() : QString();
}

void MergeDialog::buildStrip()
{
    for (int i = 0; i < m_segments.size(); ++i) {
        SegmentCard &segment = m_segments[i];
        auto *card = new Card(Theme::Surface2, Theme::Border, 8, m_stripHost);
        card->setFixedWidth(kSegmentCardWidth);
        QVBoxLayout *layout = card->contentLayout();
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(4);

        auto *topRow = new QWidget(card);
        auto *topLayout = new QHBoxLayout(topRow);
        topLayout->setContentsMargins(0, 0, 0, 0);
        topLayout->setSpacing(4);
        auto *indexLabel = Ui::label(QStringLiteral("第 %1 段").arg(i + 1), 11, 500,
                                     Theme::Text2, topRow);
        topLayout->addWidget(indexLabel);
        topLayout->addStretch(1);
        auto *durationLabel = Ui::label(
            MediaUtils::formatDuration(segment.source.durationMs), 11, 400, Theme::Text3,
            topRow);
        topLayout->addWidget(durationLabel);
        layout->addWidget(topRow);

        auto *thumb = new MediaThumbnail(MediaThumbnail::Cool, card);
        thumb->setFixedSize(kSegmentThumbWidth, kSegmentThumbHeight);
        thumb->setTopRadius(6);
        thumb->setDuration(MediaUtils::formatDuration(segment.source.durationMs));
        const QString cachePath =
            FfmpegUtils::thumbnailCachePath(segment.source.localPath);
        if (QFileInfo::exists(cachePath)) {
            const QImage image(cachePath);
            if (!image.isNull()) {
                thumb->setPreviewImage(image);
            }
        }
        layout->addWidget(thumb);

        auto *title = new ElidedLabel(segment.source.title, card);
        title->setPixelSize(12);
        title->setFontWeight(600);
        title->setTextColor(Theme::Text1);
        layout->addWidget(title);

        auto *bottomRow = new QWidget(card);
        auto *bottomLayout = new QHBoxLayout(bottomRow);
        bottomLayout->setContentsMargins(0, 0, 0, 0);
        bottomLayout->setSpacing(4);
        auto *left = new GlyphButton(Icons::Glyph::ChevronLeft, 24, bottomRow);
        left->setGlyphSize(11);
        left->setColors(Theme::Text2, Theme::Primary);
        left->setToolTipText(QStringLiteral("前移"));
        left->setText(QStringLiteral("前移"));
        auto *right = new GlyphButton(Icons::Glyph::ChevronRight, 24, bottomRow);
        right->setGlyphSize(11);
        right->setColors(Theme::Text2, Theme::Primary);
        right->setToolTipText(QStringLiteral("后移"));
        right->setText(QStringLiteral("后移"));
        bottomLayout->addWidget(left);
        bottomLayout->addStretch(1);
        bottomLayout->addWidget(right);
        layout->addWidget(bottomRow);

        QWidget *root = card;
        connect(left, &QAbstractButton::clicked, this, [this, root] {
            const int index = indexOfRoot(root);
            if (index > 0) {
                moveSegment(index, -1);
            }
        });
        connect(right, &QAbstractButton::clicked, this, [this, root] {
            const int index = indexOfRoot(root);
            if (index >= 0 && index + 1 < m_segments.size()) {
                moveSegment(index, 1);
            }
        });

        segment.root = card;
        segment.indexLabel = indexLabel;
        segment.leftButton = left;
        segment.rightButton = right;
    }
    rebuildStrip();
}

void MergeDialog::rebuildStrip()
{
    if (!m_stripLayout) {
        return;
    }
    while (QLayoutItem *item = m_stripLayout->takeAt(0)) {
        delete item;
    }
    for (int i = 0; i < m_segments.size(); ++i) {
        SegmentCard &segment = m_segments[i];
        m_stripLayout->addWidget(segment.root);
        if (segment.indexLabel) {
            segment.indexLabel->setText(QStringLiteral("第 %1 段").arg(i + 1));
        }
        if (segment.leftButton) {
            segment.leftButton->setEnabled(i > 0);
        }
        if (segment.rightButton) {
            segment.rightButton->setEnabled(i + 1 < m_segments.size());
        }
    }
    m_stripLayout->addStretch(1);
    const int count = m_segments.size();
    const int contentWidth = count * kSegmentCardWidth
        + qMax(0, count - 1) * kSegmentSpacing;
    if (m_stripHost) {
        m_stripHost->setMinimumWidth(contentWidth);
    }
    if (m_stripScroll) {
        m_stripScroll->updateGeometry();
    }
}

void MergeDialog::moveSegment(int index, int delta)
{
    const int target = index + delta;
    if (index < 0 || index >= m_segments.size() || target < 0
        || target >= m_segments.size()) {
        return;
    }
    m_segments.swapItemsAt(index, target);
    rebuildStrip();
}

int MergeDialog::indexOfRoot(QWidget *root) const
{
    for (int i = 0; i < m_segments.size(); ++i) {
        if (m_segments.at(i).root == root) {
            return i;
        }
    }
    return -1;
}

void MergeDialog::refreshState()
{
    bool diskOk = true;
    if (m_availableBytes >= 0 && m_requiredBytes > 0
        && m_availableBytes < m_requiredBytes) {
        diskOk = false;
    }
    if (m_diskWarningLabel) {
        if (!diskOk) {
            m_diskWarningLabel->setText(
                QStringLiteral("磁盘剩余空间不足，至少需要 %1 可用空间。")
                    .arg(MediaUtils::formatByteSize(m_requiredBytes)));
            m_diskWarningLabel->setVisible(true);
        } else {
            m_diskWarningLabel->setVisible(false);
        }
    }
    if (m_startButton) {
        m_startButton->setEnabled(diskOk && !mergeTitle().isEmpty());
    }
}

bool MergeDialog::hasSpecMismatch() const
{
    QString first;
    for (const SegmentCard &segment : m_segments) {
        const QString signature = specSignature(segment.source.probeJson);
        if (signature.isEmpty()) {
            // 探测信息缺失时不做误报。
            return false;
        }
        if (first.isEmpty()) {
            first = signature;
        } else if (signature != first) {
            return true;
        }
    }
    return false;
}

MergeSourcesDialog::MergeSourcesDialog(const QVector<MediaSource> &children,
                                       QWidget *parent)
    : ModalCard(QStringLiteral("原素材"), 480, parent)
{
    contentLayout()->setSpacing(12);
    auto *hint = Ui::label(
        QStringLiteral("该视频由以下 %1 段素材按顺序合并而成：").arg(children.size()), 12, 400,
        Theme::Text3, this);
    hint->setWordWrap(true);
    contentLayout()->addWidget(hint);

    for (int i = 0; i < children.size(); ++i) {
        const MediaSource &child = children.at(i);
        auto *row = new Card(Theme::Surface2, Theme::Border, 8, this);
        row->contentLayout()->setContentsMargins(10, 8, 10, 8);
        row->contentLayout()->setSpacing(0);
        auto *rowLayout = new QHBoxLayout;
        row->contentLayout()->addLayout(rowLayout);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);
        auto *indexLabel = Ui::label(QStringLiteral("%1").arg(i + 1), 12, 600,
                                     Theme::Text3, row);
        indexLabel->setFixedWidth(16);
        rowLayout->addWidget(indexLabel);
        auto *title = new ElidedLabel(child.title, row);
        title->setPixelSize(12);
        title->setFontWeight(500);
        title->setTextColor(Theme::Text1);
        rowLayout->addWidget(title, 1);
        auto *duration = Ui::label(MediaUtils::formatDuration(child.durationMs), 11, 400,
                                   Theme::Text3, row);
        rowLayout->addWidget(duration);
        auto *play = new Button(QStringLiteral("播放"), Button::Default, row);
        play->setLeadingGlyph(Icons::Glyph::Play);
        play->setCompact(true);
        const bool playable =
            !child.localPath.trimmed().isEmpty() && QFileInfo::exists(child.localPath);
        play->setEnabled(playable);
        if (!playable) {
            play->setToolTip(QStringLiteral("原素材文件不存在，无法播放"));
        }
        connect(play, &QAbstractButton::clicked, this,
                [this, id = child.id] { emit previewRequested(id); });
        rowLayout->addWidget(play);
        contentLayout()->addWidget(row);
    }

    auto *close = new Button(QStringLiteral("关闭"), Button::Default, this);
    connect(close, &QAbstractButton::clicked, this, [this] { emit closeRequested(); });
    addFooterButton(close);
}
