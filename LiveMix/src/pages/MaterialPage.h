#pragma once

#include "../data/ClipTypes.h"
#include "../data/MediaTypes.h"
#include "../ui/WindowChrome.h"

#include <QHash>
#include <QVector>

class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QGridLayout;
class QLineEdit;
class QResizeEvent;
class QWidget;

class MaterialPage : public Page
{
    Q_OBJECT

public:
    explicit MaterialPage(QWidget *parent = nullptr);

    // preserveScroll：重建卡片后恢复滚动位置；进入页面等需要回到顶部时传 false。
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
    // 把视频库滚动到指定素材卡片，便于用户查看刚开始的录制/下载。
    void revealSource(qint64 sourceId);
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
    void toastRequested(const QString &message);
    // 页面级拖放：一次拖入多个本地文件时批量导入。
    void localVideosDropped(const QStringList &paths);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct PendingSource
    {
        qint64 pendingId = -1;
        QString title;
    };

    void rebuildCards(bool preserveScroll = true);
    // 重建后布局尚未生效，延迟到下一轮事件循环再恢复滚动条数值。
    void scheduleScrollRestore(int scrollValue);
    void applyFilter();
    void updateDropPrompt(const QStringList &paths);

    QGridLayout *m_grid = nullptr;
    QWidget *m_gridHost = nullptr;
    QWidget *m_emptyState = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QWidget *m_dropOverlay = nullptr;
    QVector<MediaSource> m_sources;
    QVector<PendingSource> m_pendingSources;
    QHash<qint64, SourceActiveTask> m_activeTasks;
    QHash<qint64, QWidget *> m_cards;
    QString m_filter;
    int m_scrollRestoreGeneration = 0;
    bool m_importInProgress = false;
};
