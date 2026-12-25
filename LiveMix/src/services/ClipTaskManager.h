#pragma once

// 文件作用：一键成片任务队列与调度器。
// - 每次发起任务先落库（queued），有空闲槽位时立即启动，否则按 FIFO 排队；
// - 并发上限读取 AppConfig.finish.maxConcurrentTasks（默认 1），同源视频互斥；
// - 统一管理任务状态流转、进度落库、草稿计数、事件缓存与运行中取消。

#include "../data/ClipTypes.h"
#include "../data/PipelineTypes.h"
#include "ClipConcurrencyBudget.h"
#include "LiveClipService.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

class ClipTaskRunner;
class ConfigStore;
class MediaRepository;

struct ClipTaskEnqueueResult
{
    qint64 taskId = -1;
    bool started = false;
    // 排队时前面还有多少个任务；立即开始时为 0。
    int queuedAhead = 0;
    QString error;

    bool ok() const { return taskId > 0; }
};

class ClipTaskManager : public QObject
{
    Q_OBJECT

public:
    using RunnerFactory =
        std::function<ClipTaskRunner *(const LiveClipRequest &, QObject *parent)>;

    ClipTaskManager(MediaRepository *repository, ConfigStore *configStore,
                    RunnerFactory factory, QObject *parent = nullptr);
    ~ClipTaskManager() override;

    // 校验配置/源视频/成片数量后创建任务并入队；返回任务 ID、是否立即开始与排队位置。
    ClipTaskEnqueueResult enqueue(qint64 sourceId, const QString &title,
                                  const ClipTaskOptions &options);
    // 使用失败任务的参数快照重新创建任务并入队。
    ClipTaskEnqueueResult retry(qint64 taskId);
    bool cancelQueued(qint64 taskId, QString *error = nullptr);
    bool cancelRunning(qint64 taskId, QString *error = nullptr);
    // 应用退出时调用：把运行中/排队任务标记为中断并停止执行器。
    void shutdown();

    int runningCount() const { return m_running.size(); }
    int queuedCount() const;
    bool hasRunningTask(qint64 taskId) const { return m_running.contains(taskId); }
    bool hasQueuedTask(qint64 taskId) const;
    // 排队位置：前面还有多少个任务；不在排队中返回 -1。
    int queuedPosition(qint64 taskId) const;
    // 运行中任务的细粒度过程事件缓存，用于切换查看运行中任务时回放。
    QVector<PipelineUi::Event> cachedEvents(qint64 taskId) const;

    // 调度：在并发槽位与同源互斥约束下启动下一个排队任务。
    void pump();

signals:
    void tasksChanged();
    void taskStarted(qint64 taskId);
    void taskProgress(qint64 taskId, int step, int progress, const QString &message);
    void taskEvent(qint64 taskId, const PipelineUi::Event &event);
    void taskDraftCreated(qint64 taskId, qint64 draftRowId);
    void taskFinished(qint64 taskId, bool success, const QString &message);

private:
    struct Worker
    {
        qint64 taskId = -1;
        qint64 sourceId = -1;
        QString title;
        ClipTaskOptions options;
        QString optionsJson;
        int step = -1;
        QString stepText;
        int percent = -1;
        std::shared_ptr<std::atomic<bool>> abort;
        ClipTaskRunner *runner = nullptr;
        QVector<PipelineUi::Event> events;
    };

    void startTask(const ClipTask &task, const ClipTaskOptions &options);
    void handleProgress(qint64 taskId, int step, const QString &message, int percent);
    void handlePipelineEvent(qint64 taskId, const PipelineUi::Event &event);
    void handleDraftCreated(qint64 taskId, qint64 draftRowId);
    void handleFinished(qint64 taskId, bool success, const QString &message);
    LiveClipRequest buildRequest(const Worker &worker) const;
    int maxConcurrentTasks() const;

    MediaRepository *m_repository = nullptr;
    ConfigStore *m_configStore = nullptr;
    RunnerFactory m_factory;
    QHash<qint64, Worker *> m_running;
    QSet<ClipTaskRunner *> m_runners;
    std::shared_ptr<ClipConcurrencyBudget> m_budget =
        std::make_shared<ClipConcurrencyBudget>();
    bool m_shuttingDown = false;
};
