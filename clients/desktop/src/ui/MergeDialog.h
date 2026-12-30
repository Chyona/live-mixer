#pragma once

// 文件作用：合并素材确认弹窗与「原素材列表」弹窗。
// 确认弹窗展示按顺序排列的素材卡片，支持前移/后移调整顺序、编辑合并后名称，
// 并在规格不一致或磁盘空间不足时给出提示；确认后发出有序素材 ID 列表。

#include "../data/MediaTypes.h"
#include "Overlays.h"

#include <QVector>

class Button;
class ElidedLabel;
class GlyphButton;
class InputField;
class QHBoxLayout;
class QLabel;
class QScrollArea;
class QWidget;

class MergeDialog : public ModalCard
{
    Q_OBJECT

public:
    // requiredBytes > 0 且 availableBytes >= 0 时进行磁盘空间校验。
    MergeDialog(const QVector<MediaSource> &sources, qint64 requiredBytes,
                qint64 availableBytes, QWidget *parent = nullptr);

    static QString defaultTitle(const QVector<MediaSource> &sources);
    QVector<qint64> orderedSourceIds() const;
    QString mergeTitle() const;

signals:
    void mergeConfirmed(const QVector<qint64> &orderedSourceIds, const QString &title);

private:
    struct SegmentCard
    {
        MediaSource source;
        QWidget *root = nullptr;
        QLabel *indexLabel = nullptr;
        GlyphButton *leftButton = nullptr;
        GlyphButton *rightButton = nullptr;
    };

    void buildStrip();
    void rebuildStrip();
    void moveSegment(int index, int delta);
    int indexOfRoot(QWidget *root) const;
    void refreshState();
    bool hasSpecMismatch() const;

    QVector<SegmentCard> m_segments;
    QScrollArea *m_stripScroll = nullptr;
    QWidget *m_stripHost = nullptr;
    QHBoxLayout *m_stripLayout = nullptr;
    QLabel *m_totalLabel = nullptr;
    QLabel *m_mismatchLabel = nullptr;
    QLabel *m_diskWarningLabel = nullptr;
    InputField *m_nameInput = nullptr;
    Button *m_startButton = nullptr;
    qint64 m_requiredBytes = 0;
    qint64 m_availableBytes = -1;
};

// 合并素材的原素材列表：查看组成并逐个播放原素材。
class MergeSourcesDialog : public ModalCard
{
    Q_OBJECT

public:
    explicit MergeSourcesDialog(const QVector<MediaSource> &children,
                                QWidget *parent = nullptr);

signals:
    void previewRequested(qint64 sourceId);
};
