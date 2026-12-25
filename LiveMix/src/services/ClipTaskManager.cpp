#include "ClipTaskManager.h"

#include "ClipTaskRunner.h"
#include "../core/AppConfig.h"
#include "../core/MediaUtils.h"
#include "../data/MediaRepository.h"
#include "TelemetryService.h"

#include <QDebug>
#include <QMetaType>
#include <QTimer>

#include <atomic>

namespace {

QString taskFailureMessage(const QString &message)
{
    return message.trimmed().isEmpty()
               ? QStringLiteral("一键成片失败（未返回错误原因）")
               : message;
}

} // namespace

ClipTaskManager::ClipTaskManager(MediaRepository *repository, ConfigStore *configStore,
                                 RunnerFactory factory, QObject *parent)
    : QObject(parent)
    , m_repository(repository)
    , m_configStore(configStore)
    , m_factory(std::move(factory))
{
    qRegisterMetaType<PipelineUi::Event>("PipelineUi::Event");
}

ClipTaskManager::~ClipTaskManager()
{
    shutdown();
}

int ClipTaskManager::maxConcurrentTasks() const
{
    const int configured =
        m_configStore ? m_configStore->config().finish.maxConcurrentTasks : 1;
    return qBound(1, configured, 3);
}

int ClipTaskManager::queuedCount() const
{
    if (!m_repository || !m_repository->isOpen()) {
        return 0;
    }
    return m_repository->queuedClipTasks().size();
}

bool ClipTaskManager::hasQueuedTask(qint64 taskId) const
{
    if (!m_repository || !m_repository->isOpen() || taskId < 0) {
        return false;
    }
    const QVector<ClipTask> queued = m_repository->queuedClipTasks();
    for (const ClipTask &task : queued) {
        if (task.id == taskId) {
            return true;
        }
    }
    return false;
}

int ClipTaskManager::queuedPosition(qint64 taskId) const
{
    if (!m_repository || !m_repository->isOpen() || taskId < 0) {
        return -1;
    }
    const QVector<ClipTask> queued = m_repository->queuedClipTasks();
    for (int i = 0; i < queued.size(); ++i) {
        if (queued.at(i).id == taskId) {
            return i;
        }
    }
    return -1;
}

QVector<PipelineUi::Event> ClipTaskManager::cachedEvents(qint64 taskId) const
{
    const Worker *worker = m_running.value(taskId, nullptr);
    return worker ? worker->events : QVector<PipelineUi::Event>();
}

ClipTaskEnqueueResult ClipTaskManager::enqueue(qint64 sourceId, const QString &title,
                                               const ClipTaskOptions &options)
{
    ClipTaskEnqueueResult result;
    if (m_shuttingDown) {
        result.error = QStringLiteral("应用正在退出，无法创建任务。");
        return result;
    }
    if (!m_repository || !m_repository->isOpen()) {
        result.error = QStringLiteral("本地数据库不可用，无法开始任务。");
        return result;
    }

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    if (m_configStore && config.service.apiKey.trimmed().isEmpty()) {
        result.error = QStringLiteral("尚未配置 API 密钥，请到「设置 → 服务连接」填写。");
        return result;
    }
    if (options.promptText.trimmed().isEmpty()) {
        result.error = QStringLiteral("未选择选片提示词，请重试。");
        return result;
    }

    QString sourceError;
    const MediaSource source = m_repository->source(sourceId, &sourceError);
    if (source.id < 0) {
        result.error = sourceError.isEmpty() ? QStringLiteral("读取源视频失败。")
                                             : sourceError;
        return result;
    }
    if (!source.isReady()) {
        result.error = QStringLiteral("源视频不可用，请重新录制或导入。");
        return result;
    }
    if (options.targetClipCount > 0 && source.durationMs > 0) {
        const int minAllowed = minClipCountForDuration(source.durationMs);
        const int maxAllowed = maxClipCountForDuration(source.durationMs);
        if (options.targetClipCount < minAllowed
            || options.targetClipCount > maxAllowed) {
            result.error =
                QStringLiteral("素材时长 %1，成片数量需在 %2–%3 条之间。")
                    .arg(MediaUtils::formatDuration(source.durationMs))
                    .arg(minAllowed)
                    .arg(maxAllowed);
            return result;
        }
    }

    const QString optionsJson = clipTaskOptionsToString(options);
    const QString taskTitle = title.trimmed().isEmpty() ? source.title : title;
    QString createError;
    const qint64 taskId = m_repository->createClipTaskWithOptions(
        sourceId, taskTitle, optionsJson, ClipTaskStatus::Queued, &createError);
    if (taskId < 0) {
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("创建一键成片任务记录失败"),
            createError, QString::number(sourceId), QStringLiteral("create_clip_task"));
        result.error = QStringLiteral("无法创建任务记录：%1").arg(createError);
        return result;
    }

    pump();

    const ClipTask created = m_repository->clipTask(taskId);
    result.taskId = taskId;
    result.started = created.status == ClipTaskStatus::Running
        && m_running.contains(taskId);
    result.queuedAhead = result.started ? 0 : qMax(0, queuedPosition(taskId));
    emit tasksChanged();
    return result;
}

ClipTaskEnqueueResult ClipTaskManager::retry(qint64 taskId)
{
    ClipTaskEnqueueResult result;
    if (!m_repository || !m_repository->isOpen()) {
        result.error = QStringLiteral("本地数据库不可用，无法重试任务。");
        return result;
    }
    QString error;
    const ClipTask task = m_repository->clipTask(taskId, &error);
    if (task.id < 0) {
        result.error = error.isEmpty() ? QStringLiteral("未找到任务记录。") : error;
        return result;
    }
    bool optionsOk = false;
    const ClipTaskOptions options =
        clipTaskOptionsFromString(task.optionsJson, &optionsOk);
    if (!optionsOk) {
        result.error = QStringLiteral("该任务缺少参数快照，请重新发起任务。");
        return result;
    }
    return enqueue(task.sourceId, task.title, options);
}

bool ClipTaskManager::cancelQueued(qint64 taskId, QString *error)
{
    if (!m_repository || !m_repository->isOpen()) {
        if (error) {
            *error = QStringLiteral("本地数据库不可用，无法取消任务。");
        }
        return false;
    }
    QString removeError;
    if (!m_repository->removeQueuedClipTask(taskId, &removeError)) {
        if (error) {
            *error = removeError;
        }
        return false;
    }
    emit tasksChanged();
    return true;
}

bool ClipTaskManager::cancelRunning(qint64 taskId, QString *error)
{
    Worker *worker = m_running.value(taskId, nullptr);
    if (!worker) {
        if (error) {
            *error = QStringLiteral("任务不在运行中。");
        }
        return false;
    }
    if (worker->abort && worker->abort->load()) {
        if (error) {
            *error = QStringLiteral("任务正在取消中。");
        }
        return false;
    }
    if (worker->abort) {
        worker->abort->store(true);
    }
    if (m_repository && m_repository->isOpen()) {
        m_repository->updateClipTask(taskId, qMax(0, worker->step),
                                     qMax(0, worker->percent),
                                     QStringLiteral("正在取消…"));
    }
    if (worker->runner) {
        worker->runner->cancel();
    }
    emit tasksChanged();
    return true;
}

void ClipTaskManager::pump()
{
    if (m_shuttingDown || !m_repository || !m_repository->isOpen()) {
        return;
    }
    const int limit = maxConcurrentTasks();
    if (m_running.size() >= limit) {
        return;
    }
    QString queuedError;
    const QVector<ClipTask> queued = m_repository->queuedClipTasks(&queuedError);
    if (!queuedError.isEmpty()) {
        qWarning() << "Failed to load queued clip tasks:" << queuedError;
        return;
    }
    for (const ClipTask &task : queued) {
        if (m_running.size() >= limit) {
            break;
        }
        bool sameSourceRunning = false;
        for (const Worker *worker : m_running) {
            if (worker->sourceId == task.sourceId) {
                sameSourceRunning = true;
                break;
            }
        }
        if (sameSourceRunning) {
            continue;
        }

        bool optionsOk = false;
        const ClipTaskOptions options =
            clipTaskOptionsFromString(task.optionsJson, &optionsOk);
        QString startError;
        if (!m_repository->markClipTaskRunning(task.id, &startError)) {
            qWarning() << "Failed to start queued clip task" << task.id << ":"
                       << startError;
            continue;
        }
        if (!optionsOk) {
            m_repository->finishClipTask(task.id, ClipTaskStatus::Failed,
                                         QStringLiteral("任务参数快照损坏，请重新发起任务。"));
            emit taskFinished(task.id, false,
                              QStringLiteral("任务参数快照损坏，请重新发起任务。"));
            emit tasksChanged();
            continue;
        }
        startTask(task, options);
    }
}

LiveClipRequest ClipTaskManager::buildRequest(const Worker &worker) const
{
    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    LiveClipRequest request;
    request.taskId = worker.taskId;
    request.sourceId = worker.sourceId;
    request.abort = std::make_shared<std::atomic<bool>>(false);
    request.budget = m_budget;
    request.databasePath = m_repository ? m_repository->databasePath() : QString();
    request.apiKey = config.service.apiKey.trimmed();
    request.gatewayBaseUrl = config.service.apiUrl.trimmed();
    request.cacheDir = config.storage.cacheDir;
    request.promptText = worker.options.promptText;
    request.promptLabel = worker.options.promptLabel;
    request.llmModel = worker.options.llmModel;
    request.targetClipCount = worker.options.targetClipCount;
    request.speedAuto = worker.options.speedAuto;
    request.fixedSpeed = worker.options.fixedSpeed;
    request.bilingualSubtitles = worker.options.bilingualSubtitles;
    request.transitions = worker.options.transitions;
    request.effects = worker.options.effects;
    request.filters = worker.options.filters;
    request.stickers = worker.options.stickers;
    request.bgm = worker.options.bgm;
    request.sfx = worker.options.sfx;
    request.dedup = worker.options.dedup;
    return request;
}

void ClipTaskManager::startTask(const ClipTask &task, const ClipTaskOptions &options)
{
    auto *worker = new Worker;
    worker->taskId = task.id;
    worker->sourceId = task.sourceId;
    worker->title = task.title;
    worker->options = options;
    worker->optionsJson = task.optionsJson;

    const LiveClipRequest request = buildRequest(*worker);
    worker->abort = request.abort;

    ClipTaskRunner *runner = m_factory ? m_factory(request, nullptr) : nullptr;
    if (!runner) {
        m_repository->finishClipTask(task.id, ClipTaskStatus::Failed,
                                     QStringLiteral("无法创建任务执行器。"));
        emit taskFinished(task.id, false, QStringLiteral("无法创建任务执行器。"));
        emit tasksChanged();
        delete worker;
        return;
    }
    worker->runner = runner;
    m_running.insert(task.id, worker);
    m_runners.insert(runner);

    const qint64 taskId = task.id;
    connect(runner, &ClipTaskRunner::progress, this,
            [this, taskId](int step, const QString &message, int percent) {
                handleProgress(taskId, step, message, percent);
            });
    connect(runner, &ClipTaskRunner::pipelineEvent, this,
            [this, taskId](const PipelineUi::Event &event) {
                handlePipelineEvent(taskId, event);
            });
    connect(runner, &ClipTaskRunner::draftCreated, this,
            [this, taskId](qint64 draftRowId) {
                handleDraftCreated(taskId, draftRowId);
            });
    connect(runner, &ClipTaskRunner::finished, this,
            [this, taskId](bool success, const QString &message) {
                handleFinished(taskId, success, message);
            });
    connect(runner, &ClipTaskRunner::stopped, this, [this, runner] {
        m_runners.remove(runner);
        runner->deleteLater();
    });

    emit taskStarted(taskId);
    runner->start();
    emit tasksChanged();
}

void ClipTaskManager::handleProgress(qint64 taskId, int step, const QString &message,
                                     int percent)
{
    Worker *worker = m_running.value(taskId, nullptr);
    if (!worker) {
        return;
    }
    worker->step = step;
    worker->stepText = message;
    worker->percent = percent;
    if (m_repository && m_repository->isOpen()) {
        QString updateError;
        if (!m_repository->updateClipTask(taskId, step, percent, message, &updateError)) {
            Telemetry::reportRuntimeError(
                QStringLiteral("persistence"), QStringLiteral("更新一键成片任务进度失败"),
                updateError, QString::number(taskId), QStringLiteral("update_clip_task"));
        }
    }
    emit taskProgress(taskId, step, percent, message);
    emit tasksChanged();
}

void ClipTaskManager::handlePipelineEvent(qint64 taskId, const PipelineUi::Event &event)
{
    Worker *worker = m_running.value(taskId, nullptr);
    if (!worker) {
        return;
    }
    worker->events.append(event);
    emit taskEvent(taskId, event);
}

void ClipTaskManager::handleDraftCreated(qint64 taskId, qint64 draftRowId)
{
    if (!m_running.contains(taskId)) {
        return;
    }
    if (m_repository && m_repository->isOpen()) {
        QString incrementError;
        if (!m_repository->incrementClipTaskDrafts(taskId, &incrementError)) {
            Telemetry::reportRuntimeError(
                QStringLiteral("persistence"), QStringLiteral("更新一键成片草稿数量失败"),
                incrementError, QString::number(taskId),
                QStringLiteral("update_clip_task"));
        }
    }
    emit taskDraftCreated(taskId, draftRowId);
    emit tasksChanged();
}

void ClipTaskManager::handleFinished(qint64 taskId, bool success,
                                     const QString &message)
{
    Worker *worker = m_running.take(taskId);
    if (!worker) {
        return;
    }

    if (!success) {
        const QString failureMessage = taskFailureMessage(message);
        const QString stepName = worker->step >= 0
            ? QStringLiteral("step_%1").arg(worker->step)
            : QStringLiteral("unknown");
        const QString detail = QStringLiteral(
            "taskId=%1; sourceId=%2; promptLabel=%3; targetClipCount=%4; "
            "model=%5; step=%6; stepText=%7; percent=%8")
            .arg(taskId)
            .arg(worker->sourceId)
            .arg(worker->options.promptLabel)
            .arg(worker->options.targetClipCount)
            .arg(worker->options.llmModel.isEmpty()
                     ? QStringLiteral("auto")
                     : worker->options.llmModel)
            .arg(worker->step)
            .arg(worker->stepText)
            .arg(worker->percent);
        Telemetry::reportTaskFailure(
            QStringLiteral("liveclip"), failureMessage, QString::number(taskId),
            stepName, detail,
            failureMessage.contains(QStringLiteral("已取消")));
    }

    if (m_repository && m_repository->isOpen()) {
        QString finishError;
        if (!m_repository->finishClipTask(
                taskId,
                success ? ClipTaskStatus::Completed : ClipTaskStatus::Failed,
                message, &finishError)) {
            Telemetry::reportRuntimeError(
                QStringLiteral("persistence"), QStringLiteral("结束一键成片任务记录失败"),
                finishError, QString::number(taskId),
                QStringLiteral("finish_clip_task"));
        }
    }

    PipelineUi::Event runFinished;
    runFinished.type = PipelineUi::EventType::RunFinished;
    runFinished.flag = success;
    runFinished.text = message;
    worker->events.append(runFinished);
    emit taskEvent(taskId, runFinished);
    worker->events.clear();

    emit taskFinished(taskId, success, message);
    emit tasksChanged();

    delete worker;
    if (!m_shuttingDown) {
        pump();
    }
}

void ClipTaskManager::shutdown()
{
    if (m_shuttingDown) {
        return;
    }
    m_shuttingDown = true;

    if (m_repository && m_repository->isOpen()) {
        QString recoveryError;
        if (!m_repository->recoverInterruptedClipTasks(&recoveryError)) {
            qWarning() << "Failed to mark interrupted clip tasks on shutdown:"
                       << recoveryError;
        }
    }

    const QSet<ClipTaskRunner *> runners = m_runners;
    m_runners.clear();
    for (ClipTaskRunner *runner : runners) {
        if (!runner) {
            continue;
        }
        disconnect(runner, nullptr, this, nullptr);
        runner->cancel();
    }
    for (ClipTaskRunner *runner : runners) {
        delete runner;
    }
    for (Worker *worker : m_running) {
        delete worker;
    }
    m_running.clear();
}
