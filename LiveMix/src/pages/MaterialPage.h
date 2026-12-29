#pragma once

#include "../data/ClipTypes.h"
#include "../data/MediaTypes.h"
#include "../ui/WindowChrome.h"

#include <QHash>
#include <QPair>
#include <QSet>
#include <QVector>

class Button;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QGridLayout;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QMouseEvent;
class QResizeEvent;
class QWidget;

class MaterialPage : public Page
{
    Q_OBJECT

public:
    explicit MaterialPage(QWidget *parent = nullptr);

    // preserveScroll：更新卡片后按锚定卡片恢复浏览位置；需要回到顶部时传 false。
    void setSources(const QVector<MediaSource> &sources, bool preserveScroll = true);
    // 每个源视频的活跃任务摘要：原地更新已有卡片的状态区与主操作，
    // 不重建卡片以避免封面重新加载和滚动位置跳动。
    void setActiveTasks(const QVector<SourceActiveTask> &tasks);
    // 链接探测/直播间解析期间的占位卡片：先给出即时反馈，素材落库后由
    // removePendingSource 移除并换成真实卡片。
    void addPendingSource(qint64 pendingId, const QString &title);
    void removePendingSource(qint64 pendingId);
    void updateRecordingProgress(qint64 sourceId, qint64 durationMs);
    void updateDownloadProgress(qint64 sourceId, qint64 receivedBytes, qint64 totalBytes);
    void updateDownloadStatus(qint64 sourceId, const QString &text);
    // 合并任务进度：原地更新「合并中」卡片的百分比与进度条。
    void updateMergeProgress(qint64 sourceId, int percent);
    // 退出合并多选态（打开确认弹窗并开始合并后调用）。
    void exitSelectionMode();
    // 把视频库定位到指定素材卡片并短暂高亮，便于查看刚开始的录制/下载，
    // 或从成片结果页返回时直接找到来源视频。
    void revealSource(qint64 sourceId, bool highlight = true);
    // 放弃待执行的定位并回到顶部（侧栏重复点击当前页时使用）。
    void resetView();
    // 批量导入进度：total <= 0 表示隐藏；导入期间页面暂不接受新的拖放。
    void setImportProgress(int finished, int total);
    bool importInProgress() const { return m_importInProgress; }

signals:
    void addSourceRequested(const QString &initialTab);
    void openResultsRequested(qint64 sourceId);
    void startPipelineRequested(qint64 sourceId);
    // 卡片主操作/整卡点击查看进行中或排队中的任务。
    void openTaskRequested(qint64 taskId);
    void previewVideoRequested(qint64 sourceId);
    void stopRecordingRequested(qint64 sourceId);
    void deleteSourceRequested(qint64 sourceId);
    // 进入合并选择态后点击「合并为 1 条视频」，按录制时间正序传入选中的素材。
    void mergeRequested(const QVector<qint64> &sourceIds);
    void mergeCancelRequested(qint64 sourceId);
    void mergeRetryRequested(qint64 sourceId);
    // 合并素材卡片上的「由 N 段素材组成」：查看并播放原素材。
    void showMergeSourcesRequested(qint64 sourceId);
    void toastRequested(const QString &message);
    // 页面级拖放：一次拖入多个本地文件时批量导入。
    void localVideosDropped(const QStringList &paths);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct PendingSource
    {
        qint64 pendingId = -1;
        QString title;
    };

    struct ViewAnchor
    {
        qint64 sourceId = -1;
        int offset = 0;
        int scrollValue = 0;
    };

    // 按 diff 增量同步卡片：保留未变化的卡片实例，只重建结构变化的卡片，
    // 避免整页重建造成的封面重新加载、焦点丢失和滚动跳动。
    void syncCards(bool preserveScroll);
    // 记录视口顶部第一张可见卡片及其相对偏移，列表上方增删条目后仍能定位到同一张卡片。
    ViewAnchor captureViewAnchor() const;
    // 布局生效后再恢复浏览位置，并把显式定位的目标卡片滚入视口并高亮。
    void schedulePositionRestore();
    void applyPendingPosition();
    // 设置当前选中的源视频卡片（-1 表示取消选中）；选中高亮会持续保留。
    void setSelectedSource(qint64 sourceId);
    void applyFilter();
    void updateDropPrompt(const QStringList &paths);

    // 合并多选：页头按钮进入选择态，卡片勾选框 / Cmd(Ctrl)+点击 / 选择态整卡点击切换。
    void enterSelectionMode();
    void toggleSourceChecked(qint64 sourceId);
    void updateSelectionUi();
    int readySourceCount() const;
    QVector<qint64> orderedCheckedSourceIds() const;

    QGridLayout *m_grid = nullptr;
    PageHeader *m_header = nullptr;
    QWidget *m_gridHost = nullptr;
    QWidget *m_emptyState = nullptr;
    QWidget *m_searchWidget = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QWidget *m_dropOverlay = nullptr;
    Button *m_mergeEntryButton = nullptr;
    QLabel *m_selectionLabel = nullptr;
    Button *m_mergeConfirmButton = nullptr;
    Button *m_mergeCancelButton = nullptr;
    QWidget *m_recordButton = nullptr;
    QWidget *m_importButton = nullptr;
    QVector<MediaSource> m_sources;
    QVector<PendingSource> m_pendingSources;
    QHash<qint64, SourceActiveTask> m_activeTasks;
    QHash<qint64, QWidget *> m_cards;
    QHash<qint64, QWidget *> m_pendingCards;
    // 卡片结构签名：决定卡片构造参数；草稿数与任务状态可原地更新，不参与签名。
    QHash<qint64, QString> m_cardSignatures;
    QHash<qint64, QString> m_pendingSignatures;
    QVector<QPair<bool, qint64>> m_cardOrder;
    QString m_filter;
    int m_scrollRestoreGeneration = 0;
    int m_restoreScrollValue = 0;
    qint64 m_restoreSourceId = -1;
    int m_restoreOffset = 0;
    qint64 m_pendingRevealSourceId = -1;
    bool m_pendingRevealHighlight = false;
    qint64 m_selectedSourceId = -1;
    bool m_importInProgress = false;
    bool m_selectionMode = false;
    QSet<qint64> m_checkedSources;
};
