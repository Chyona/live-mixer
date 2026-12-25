// LiveMix 一键成片任务队列单元测试（Qt Test，离线、零积分）。
//
// 覆盖：任务 FIFO 排队与自动续跑、并发上限与同源互斥、参数快照与运行时配置、
// 进度/事件/草稿归属、失败与重试、取消排队与取消运行、事件缓存与任务隔离、
// 退出中断恢复、参数校验错误。

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVector>

#include <atomic>
#include <memory>

#include "core/AppConfig.h"
#include "data/ClipTypes.h"
#include "data/MediaRepository.h"
#include "services/ClipTaskManager.h"
#include "services/ClipTaskRunner.h"

#include "TestIdentity.h"

namespace {

void cleanTestPaths()
{
    for (QStandardPaths::StandardLocation location :
         {QStandardPaths::AppConfigLocation, QStandardPaths::CacheLocation,
          QStandardPaths::AppDataLocation}) {
        const QString path = QStandardPaths::writableLocation(location);
        if (!path.isEmpty() && path.contains(livemixTestOrg())) {
            QDir(path).removeRecursively();
        }
    }
}

ClipTaskOptions makeOptions(const QString &prompt = QStringLiteral("选片提示词"))
{
    ClipTaskOptions options;
    options.promptText = prompt;
    options.promptLabel = QStringLiteral("默认提示词");
    options.targetClipCount = -1;
    options.llmModel = QString();
    return options;
}

class FakeClipTaskRunner : public ClipTaskRunner
{
    Q_OBJECT

public:
    explicit FakeClipTaskRunner(const LiveClipRequest &request,
                                QObject *parent = nullptr)
        : ClipTaskRunner(parent)
        , m_request(request)
    {
    }

    const LiveClipRequest &request() const { return m_request; }
    bool abortRequested() const
    {
        return m_request.abort && m_request.abort->load();
    }

    void start() override
    {
        ++startCount;
        started = true;
    }
    void cancel() override
    {
        ++cancelCount;
        if (cancelCounter) {
            cancelCounter->fetch_add(1);
        }
    }

    std::shared_ptr<std::atomic<int>> cancelCounter =
        std::make_shared<std::atomic<int>>(0);

    void emitProgress(int step, const QString &message, int percent)
    {
        emit progress(step, message, percent);
    }
    void emitPipelineEvent(const PipelineUi::Event &event)
    {
        emit pipelineEvent(event);
    }
    void emitDraftCreated(qint64 draftRowId) { emit draftCreated(draftRowId); }
    void finish(bool success, const QString &message)
    {
        emit finished(success, message);
        emit stopped();
    }

    int startCount = 0;
    int cancelCount = 0;
    bool started = false;

private:
    LiveClipRequest m_request;
};

struct Harness
{
    QTemporaryDir dir;
    std::unique_ptr<ConfigStore> store;
    std::unique_ptr<MediaRepository> repo;
    std::unique_ptr<ClipTaskManager> manager;
    QVector<QPointer<FakeClipTaskRunner>> runners;

    bool init()
    {
        if (!dir.isValid()) {
            return false;
        }
        store = std::make_unique<ConfigStore>(dir.filePath(QStringLiteral("config.json")));
        AppConfig config = store->config();
        config.service.apiKey = QStringLiteral("test-key");
        config.service.apiUrl = QStringLiteral("http://127.0.0.1:9/v1");
        config.storage.cacheDir = dir.filePath(QStringLiteral("cache"));
        store->setConfig(config);

        repo = std::make_unique<MediaRepository>(dir.filePath(QStringLiteral("livemix.db")));
        QString error;
        if (!repo->open(&error)) {
            qWarning() << "open repository failed:" << error;
            return false;
        }
        manager = std::make_unique<ClipTaskManager>(
            repo.get(), store.get(),
            [this](const LiveClipRequest &request, QObject *parent) -> ClipTaskRunner * {
                auto *runner = new FakeClipTaskRunner(request, parent);
                runners.append(runner);
                return runner;
            });
        return true;
    }

    qint64 addSource(const QString &title, qint64 durationMs = 30LL * 60 * 1000)
    {
        ProbeInfo probe;
        probe.ok = true;
        probe.durationMs = durationMs;
        QString error;
        return repo->importLocalSource(title, dir.filePath(title + QStringLiteral(".mp4")),
                                       QString(), probe, &error);
    }

    void setMaxConcurrent(int value)
    {
        AppConfig config = store->config();
        config.finish.maxConcurrentTasks = value;
        store->setConfig(config);
    }

    FakeClipTaskRunner *runnerForTask(qint64 taskId) const
    {
        for (const QPointer<FakeClipTaskRunner> &runner : runners) {
            if (runner && runner->request().taskId == taskId) {
                return runner.data();
            }
        }
        return nullptr;
    }
};

} // namespace

class TestLiveMixClipQueue : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void enqueueStartsImmediatelyAndQueuesFifo();
    void parallelConcurrencyAndSameSourceSerialization();
    void progressEventsDraftsAndFailureAdvance();
    void optionsSnapshotAndRuntimeConfigResolution();
    void retryUsesSnapshotAndRejectsLegacyOrCorruptOptions();
    void cancelQueuedAndRunning();
    void shutdownMarksInterruptedTasks();
    void validationErrorsDoNotCreateTasks();
    void replayCacheIsolatedPerTask();
    void queuePositionsUpdateAsQueueAdvances();
    void concurrencySettingNormalizesToSupportedRange();
    void concurrencyBudgetEnforcesGlobalLimits();
};

void TestLiveMixClipQueue::initTestCase()
{
    QCoreApplication::setOrganizationName(livemixTestOrg());
    QCoreApplication::setApplicationName(livemixTestApp());
    cleanTestPaths();
}

void TestLiveMixClipQueue::cleanupTestCase()
{
    cleanTestPaths();
}

void TestLiveMixClipQueue::enqueueStartsImmediatelyAndQueuesFifo()
{
    Harness h;
    QVERIFY2(h.init(), "初始化测试环境失败");
    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));
    const qint64 sourceC = h.addSource(QStringLiteral("源C"));
    QVERIFY(sourceA > 0 && sourceB > 0 && sourceC > 0);

    QSignalSpy startedSpy(h.manager.get(), &ClipTaskManager::taskStarted);
    QSignalSpy finishedSpy(h.manager.get(), &ClipTaskManager::taskFinished);
    QSignalSpy changedSpy(h.manager.get(), &ClipTaskManager::tasksChanged);

    ClipTaskOptions optionsA = makeOptions(QStringLiteral("提示词A"));
    optionsA.promptLabel = QStringLiteral("提示词A");
    optionsA.llmModel = QStringLiteral("model-a");
    optionsA.speedAuto = false;
    optionsA.fixedSpeed = 1.25;
    optionsA.bilingualSubtitles = true;
    optionsA.transitions = false;
    optionsA.effects = false;
    optionsA.filters = false;
    optionsA.stickers = false;
    optionsA.bgm = false;
    optionsA.sfx = false;
    optionsA.dedup = false;

    const ClipTaskEnqueueResult first =
        h.manager->enqueue(sourceA, QStringLiteral("任务A"), optionsA);
    QVERIFY2(first.ok(), qPrintable(first.error));
    QVERIFY(first.started);
    QCOMPARE(first.queuedAhead, 0);
    QCOMPARE(h.manager->runningCount(), 1);
    QCOMPARE(h.manager->queuedCount(), 0);
    const ClipTask taskA = h.repo->clipTask(first.taskId);
    QCOMPARE(taskA.status, ClipTaskStatus::Running);
    QCOMPARE(taskA.title, QStringLiteral("任务A"));
    QCOMPARE(taskA.sourceId, sourceA);
    QVERIFY(!taskA.optionsJson.isEmpty());

    FakeClipTaskRunner *runnerA = h.runnerForTask(first.taskId);
    QVERIFY(runnerA != nullptr);
    QCOMPARE(runnerA->startCount, 1);
    QVERIFY(runnerA->started);
    const LiveClipRequest requestA = runnerA->request();
    QCOMPARE(requestA.taskId, first.taskId);
    QCOMPARE(requestA.sourceId, sourceA);
    QCOMPARE(requestA.apiKey, QStringLiteral("test-key"));
    QCOMPARE(requestA.gatewayBaseUrl, QStringLiteral("http://127.0.0.1:9/v1"));
    QCOMPARE(requestA.cacheDir, h.dir.filePath(QStringLiteral("cache")));
    QCOMPARE(requestA.databasePath, h.repo->databasePath());
    QCOMPARE(requestA.promptText, QStringLiteral("提示词A"));
    QCOMPARE(requestA.promptLabel, QStringLiteral("提示词A"));
    QCOMPARE(requestA.llmModel, QStringLiteral("model-a"));
    QCOMPARE(requestA.targetClipCount, -1);
    QVERIFY(!requestA.speedAuto);
    QCOMPARE(requestA.fixedSpeed, 1.25);
    QVERIFY(requestA.bilingualSubtitles);
    QVERIFY(!requestA.transitions);
    QVERIFY(!requestA.effects);
    QVERIFY(!requestA.filters);
    QVERIFY(!requestA.stickers);
    QVERIFY(!requestA.bgm);
    QVERIFY(!requestA.sfx);
    QVERIFY(!requestA.dedup);
    QVERIFY(requestA.abort != nullptr);
    QVERIFY(!requestA.abort->load());

    const ClipTaskEnqueueResult second =
        h.manager->enqueue(sourceB, QStringLiteral("任务B"), makeOptions());
    QVERIFY2(second.ok(), qPrintable(second.error));
    QVERIFY(!second.started);
    // 前面没有其他排队任务（运行中的任务不占排队位次）：排队第 1 位。
    QCOMPARE(second.queuedAhead, 0);
    QCOMPARE(h.repo->clipTask(second.taskId).status, ClipTaskStatus::Queued);
    QVERIFY(h.repo->clipTask(second.taskId).message.contains(QStringLiteral("排队")));
    QVERIFY(h.runnerForTask(second.taskId) == nullptr);
    QCOMPARE(startedSpy.count(), 1);

    const ClipTaskEnqueueResult third =
        h.manager->enqueue(sourceC, QStringLiteral("任务C"), makeOptions());
    QVERIFY2(third.ok(), qPrintable(third.error));
    QVERIFY(!third.started);
    // 前面已有 1 个排队任务：排队第 2 位。
    QCOMPARE(third.queuedAhead, 1);
    QCOMPARE(h.manager->queuedPosition(second.taskId), 0);
    QCOMPARE(h.manager->queuedPosition(third.taskId), 1);
    const QVector<ClipTask> queued = h.repo->queuedClipTasks();
    QCOMPARE(queued.size(), 2);
    QCOMPARE(queued.at(0).id, second.taskId);
    QCOMPARE(queued.at(1).id, third.taskId);
    QCOMPARE(h.manager->runningCount(), 1);
    QCOMPARE(h.manager->queuedCount(), 2);

    // 第一个任务成功结束：第二个任务自动开始，第三个继续排队。
    runnerA->finish(true, QStringLiteral("已生成 1 条草稿"));
    QCOMPARE(h.repo->clipTask(first.taskId).status, ClipTaskStatus::Completed);
    QCOMPARE(h.repo->clipTask(first.taskId).message,
             QStringLiteral("已生成 1 条草稿"));
    QCOMPARE(h.repo->clipTask(second.taskId).status, ClipTaskStatus::Running);
    QCOMPARE(h.repo->clipTask(third.taskId).status, ClipTaskStatus::Queued);
    FakeClipTaskRunner *runnerB = h.runnerForTask(second.taskId);
    QVERIFY(runnerB != nullptr);
    QCOMPARE(runnerB->startCount, 1);
    QCOMPARE(h.manager->runningCount(), 1);
    QCOMPARE(h.manager->queuedCount(), 1);
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.at(0).at(0).toLongLong(), first.taskId);
    QCOMPARE(finishedSpy.at(0).at(1).toBool(), true);
    QCOMPARE(startedSpy.count(), 2);

    // 第二个失败：第三个仍会自动开始。
    runnerB->finish(false, QStringLiteral("ASR 失败"));
    QCOMPARE(h.repo->clipTask(second.taskId).status, ClipTaskStatus::Failed);
    QCOMPARE(h.repo->clipTask(second.taskId).message, QStringLiteral("ASR 失败"));
    QCOMPARE(h.repo->clipTask(third.taskId).status, ClipTaskStatus::Running);
    FakeClipTaskRunner *runnerC = h.runnerForTask(third.taskId);
    QVERIFY(runnerC != nullptr);
    QCOMPARE(runnerC->startCount, 1);
    QCOMPARE(finishedSpy.count(), 2);
    QCOMPARE(finishedSpy.at(1).at(1).toBool(), false);

    runnerC->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.repo->clipTask(third.taskId).status, ClipTaskStatus::Completed);
    QCOMPARE(h.manager->runningCount(), 0);
    QCOMPARE(h.manager->queuedCount(), 0);
    QCOMPARE(finishedSpy.count(), 3);
    QVERIFY(changedSpy.count() > 0);
}

void TestLiveMixClipQueue::parallelConcurrencyAndSameSourceSerialization()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));
    const qint64 sourceC = h.addSource(QStringLiteral("源C"));
    h.setMaxConcurrent(2);

    const ClipTaskEnqueueResult a1 =
        h.manager->enqueue(sourceA, QStringLiteral("A1"), makeOptions());
    const ClipTaskEnqueueResult a2 =
        h.manager->enqueue(sourceA, QStringLiteral("A2"), makeOptions());
    const ClipTaskEnqueueResult b1 =
        h.manager->enqueue(sourceB, QStringLiteral("B1"), makeOptions());
    const ClipTaskEnqueueResult c1 =
        h.manager->enqueue(sourceC, QStringLiteral("C1"), makeOptions());

    QVERIFY(a1.started);
    // 同源互斥：A2 不能与 A1 并行，进入排队。
    QVERIFY(!a2.started);
    QCOMPARE(h.repo->clipTask(a2.taskId).status, ClipTaskStatus::Queued);
    // B1 占第二个槽位：调度会跳过同源被占用的 A2。
    QVERIFY(b1.started);
    QCOMPARE(h.manager->runningCount(), 2);
    // C1 需要等槽位释放。
    QVERIFY(!c1.started);
    QCOMPARE(h.repo->clipTask(c1.taskId).status, ClipTaskStatus::Queued);
    QCOMPARE(c1.queuedAhead, 1);
    QVERIFY(h.runnerForTask(a1.taskId) != nullptr);
    QVERIFY(h.runnerForTask(b1.taskId) != nullptr);
    QVERIFY(h.runnerForTask(a2.taskId) == nullptr);
    QVERIFY(h.runnerForTask(c1.taskId) == nullptr);
    // 所有任务共享同一份跨任务并发预算。
    QVERIFY(h.runnerForTask(a1.taskId)->request().budget != nullptr);
    QCOMPARE(h.runnerForTask(a1.taskId)->request().budget.get(),
             h.runnerForTask(b1.taskId)->request().budget.get());

    // A1 结束：按 FIFO 优先启动 A2（而不是排在后面的 C1）。
    h.runnerForTask(a1.taskId)->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.repo->clipTask(a2.taskId).status, ClipTaskStatus::Running);
    QCOMPARE(h.repo->clipTask(c1.taskId).status, ClipTaskStatus::Queued);
    QCOMPARE(h.manager->runningCount(), 2);
    QVERIFY(h.runnerForTask(a2.taskId) != nullptr);
    QVERIFY(h.runnerForTask(c1.taskId) == nullptr);

    // B1 结束：C1 自动启动。
    h.runnerForTask(b1.taskId)->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.repo->clipTask(c1.taskId).status, ClipTaskStatus::Running);
    QCOMPARE(h.manager->runningCount(), 2);
    QVERIFY(h.runnerForTask(c1.taskId) != nullptr);

    // A2 与 C1 都结束后队列清空。
    h.runnerForTask(a2.taskId)->finish(true, QStringLiteral("完成"));
    h.runnerForTask(c1.taskId)->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.manager->runningCount(), 0);
    QCOMPARE(h.manager->queuedCount(), 0);
}

void TestLiveMixClipQueue::progressEventsDraftsAndFailureAdvance()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));

    QSignalSpy progressSpy(h.manager.get(), &ClipTaskManager::taskProgress);
    QSignalSpy eventSpy(h.manager.get(), &ClipTaskManager::taskEvent);
    QSignalSpy draftSpy(h.manager.get(), &ClipTaskManager::taskDraftCreated);
    QSignalSpy finishedSpy(h.manager.get(), &ClipTaskManager::taskFinished);

    const ClipTaskEnqueueResult first =
        h.manager->enqueue(sourceA, QStringLiteral("任务A"), makeOptions());
    const ClipTaskEnqueueResult second =
        h.manager->enqueue(sourceB, QStringLiteral("任务B"), makeOptions());
    QVERIFY(first.started && !second.started);
    FakeClipTaskRunner *runnerA = h.runnerForTask(first.taskId);
    QVERIFY(runnerA != nullptr);

    runnerA->emitProgress(1, QStringLiteral("AI 选片中"), 42);
    const ClipTask progressTask = h.repo->clipTask(first.taskId);
    QCOMPARE(progressTask.step, 1);
    QCOMPARE(progressTask.progress, 42);
    QCOMPARE(progressTask.message, QStringLiteral("AI 选片中"));
    QCOMPARE(progressSpy.count(), 1);
    QCOMPARE(progressSpy.at(0).at(0).toLongLong(), first.taskId);
    QCOMPARE(progressSpy.at(0).at(1).toInt(), 1);
    QCOMPARE(progressSpy.at(0).at(2).toInt(), 42);
    QCOMPARE(progressSpy.at(0).at(3).toString(), QStringLiteral("AI 选片中"));

    PipelineUi::Event runStarted;
    runStarted.type = PipelineUi::EventType::RunStarted;
    runStarted.sourceTitle = QStringLiteral("源A");
    runnerA->emitPipelineEvent(runStarted);
    PipelineUi::Event selectPlanned;
    selectPlanned.type = PipelineUi::EventType::SelectPlanned;
    selectPlanned.count = 2;
    runnerA->emitPipelineEvent(selectPlanned);
    QCOMPARE(eventSpy.count(), 2);
    QCOMPARE(eventSpy.at(0).at(0).toLongLong(), first.taskId);
    const PipelineUi::Event replayed =
        qvariant_cast<PipelineUi::Event>(eventSpy.at(0).at(1));
    QCOMPARE(replayed.type, PipelineUi::EventType::RunStarted);
    QCOMPARE(replayed.sourceTitle, QStringLiteral("源A"));
    QCOMPARE(h.manager->cachedEvents(first.taskId).size(), 2);
    QVERIFY(h.manager->cachedEvents(second.taskId).isEmpty());

    runnerA->emitDraftCreated(9001);
    QCOMPARE(h.repo->clipTask(first.taskId).draftCount, 1);
    runnerA->emitDraftCreated(9002);
    QCOMPARE(h.repo->clipTask(first.taskId).draftCount, 2);
    QCOMPARE(draftSpy.count(), 2);
    QCOMPARE(draftSpy.at(0).at(0).toLongLong(), first.taskId);
    QCOMPARE(draftSpy.at(0).at(1).toLongLong(), qint64(9001));

    // 失败结束：记录失败消息、发送 RunFinished 事件并启动下一个任务。
    runnerA->finish(false, QStringLiteral("LLM 失败"));
    QCOMPARE(h.repo->clipTask(first.taskId).status, ClipTaskStatus::Failed);
    QCOMPARE(h.repo->clipTask(first.taskId).message, QStringLiteral("LLM 失败"));
    QCOMPARE(h.repo->clipTask(first.taskId).draftCount, 2);
    QVERIFY(h.manager->cachedEvents(first.taskId).isEmpty());
    QCOMPARE(eventSpy.count(), 3);
    const PipelineUi::Event finishedEvent =
        qvariant_cast<PipelineUi::Event>(eventSpy.at(2).at(1));
    QCOMPARE(finishedEvent.type, PipelineUi::EventType::RunFinished);
    QCOMPARE(finishedEvent.flag, false);
    QCOMPARE(finishedEvent.text, QStringLiteral("LLM 失败"));
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.at(0).at(0).toLongLong(), first.taskId);
    QCOMPARE(finishedSpy.at(0).at(1).toBool(), false);
    QCOMPARE(finishedSpy.at(0).at(2).toString(), QStringLiteral("LLM 失败"));
    QCOMPARE(h.repo->clipTask(second.taskId).status, ClipTaskStatus::Running);
    QVERIFY(h.runnerForTask(second.taskId) != nullptr);

    // 重复 finish 不应产生重复结束事件或重复启动任务。
    FakeClipTaskRunner *runnerB = h.runnerForTask(second.taskId);
    QVERIFY(runnerB != nullptr);
    runnerA->finish(true, QStringLiteral("重复"));
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(h.repo->clipTask(first.taskId).status, ClipTaskStatus::Failed);

    runnerB->emitProgress(2, QStringLiteral("生成草稿"), 80);
    QCOMPARE(h.repo->clipTask(second.taskId).step, 2);
    QCOMPARE(h.repo->clipTask(second.taskId).progress, 80);
    runnerB->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.repo->clipTask(second.taskId).status, ClipTaskStatus::Completed);
    QCOMPARE(h.repo->clipTask(second.taskId).progress, 100);
    QCOMPARE(finishedSpy.count(), 2);
}

void TestLiveMixClipQueue::optionsSnapshotAndRuntimeConfigResolution()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));

    ClipTaskOptions optionsA = makeOptions(QStringLiteral("快照提示词A"));
    optionsA.promptLabel = QStringLiteral("快照A");
    optionsA.llmModel = QStringLiteral("model-snapshot-a");
    optionsA.targetClipCount = 2;
    optionsA.transitions = false;
    optionsA.speedAuto = false;
    optionsA.fixedSpeed = 1.4;

    ClipTaskOptions optionsB = makeOptions(QStringLiteral("快照提示词B"));
    optionsB.promptLabel = QStringLiteral("快照B");
    optionsB.llmModel = QStringLiteral("model-snapshot-b");
    optionsB.targetClipCount = 3;
    optionsB.effects = false;
    optionsB.dedup = false;

    const ClipTaskEnqueueResult first =
        h.manager->enqueue(sourceA, QStringLiteral("任务A"), optionsA);
    const ClipTaskEnqueueResult second =
        h.manager->enqueue(sourceB, QStringLiteral("任务B"), optionsB);
    QVERIFY(first.started && !second.started);

    // 任务 A 运行期间修改配置：API Key/网关/缓存目录由启动时读取新值，
    // 成片参数必须继续使用各自提交时的参数快照。
    AppConfig changed = h.store->config();
    changed.service.apiKey = QStringLiteral("new-key");
    changed.service.apiUrl = QStringLiteral("http://127.0.0.1:10/v2");
    changed.storage.cacheDir = h.dir.filePath(QStringLiteral("cache-new"));
    changed.finish.transitions = false;
    changed.finish.effects = true;
    changed.finish.filters = false;
    changed.finish.bilingualSubtitles = true;
    h.store->setConfig(changed);

    // 落库快照不包含 API Key 等密钥字段。
    const ClipTask stored = h.repo->clipTask(second.taskId);
    QVERIFY(stored.optionsJson.contains(QStringLiteral("快照提示词B")));
    QVERIFY(!stored.optionsJson.contains(QStringLiteral("test-key")));
    QVERIFY(!stored.optionsJson.contains(QStringLiteral("new-key")));
    const QJsonObject storedJson =
        QJsonDocument::fromJson(stored.optionsJson.toUtf8()).object();
    QVERIFY(!storedJson.contains(QStringLiteral("apiKey")));

    h.runnerForTask(first.taskId)->finish(true, QStringLiteral("完成"));
    FakeClipTaskRunner *runnerB = h.runnerForTask(second.taskId);
    QVERIFY(runnerB != nullptr);
    const LiveClipRequest requestB = runnerB->request();
    // 参数来自 B 的快照，不受 A 或当前配置中的成片设置变化影响。
    QCOMPARE(requestB.promptText, QStringLiteral("快照提示词B"));
    QCOMPARE(requestB.promptLabel, QStringLiteral("快照B"));
    QCOMPARE(requestB.llmModel, QStringLiteral("model-snapshot-b"));
    QCOMPARE(requestB.targetClipCount, 3);
    QVERIFY(!requestB.effects);           // B 快照为 false（当前配置已改回 true）
    QVERIFY(!requestB.dedup);
    QVERIFY(requestB.transitions);        // B 快照默认 true（当前配置已改为 false）
    QVERIFY(requestB.filters);            // B 快照默认 true（当前配置已改为 false）
    QVERIFY(!requestB.bilingualSubtitles); // B 快照默认 false（当前配置已改为 true）
    // 运行时配置取开始执行时的最新值。
    QCOMPARE(requestB.apiKey, QStringLiteral("new-key"));
    QCOMPARE(requestB.gatewayBaseUrl, QStringLiteral("http://127.0.0.1:10/v2"));
    QCOMPARE(requestB.cacheDir, h.dir.filePath(QStringLiteral("cache-new")));

    runnerB->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.repo->clipTask(second.taskId).status, ClipTaskStatus::Completed);
}

void TestLiveMixClipQueue::retryUsesSnapshotAndRejectsLegacyOrCorruptOptions()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceId = h.addSource(QStringLiteral("源A"));

    ClipTaskOptions options = makeOptions(QStringLiteral("重试提示词"));
    options.promptLabel = QStringLiteral("重试提示词");
    options.llmModel = QStringLiteral("model-retry");
    options.targetClipCount = 2;
    options.stickers = false;
    const ClipTaskEnqueueResult original =
        h.manager->enqueue(sourceId, QStringLiteral("原始任务"), options);
    QVERIFY(original.ok() && original.started);
    const QString originalOptionsJson = h.repo->clipTask(original.taskId).optionsJson;
    QSignalSpy finishedSpy(h.manager.get(), &ClipTaskManager::taskFinished);

    h.runnerForTask(original.taskId)->finish(false, QStringLiteral("服务超时"));
    QCOMPARE(h.repo->clipTask(original.taskId).status, ClipTaskStatus::Failed);
    QCOMPARE(finishedSpy.count(), 1);

    const ClipTaskEnqueueResult retried = h.manager->retry(original.taskId);
    QVERIFY2(retried.ok(), qPrintable(retried.error));
    QVERIFY(retried.taskId > 0);
    QVERIFY(retried.taskId != original.taskId);
    QVERIFY(retried.started);
    const ClipTask retriedTask = h.repo->clipTask(retried.taskId);
    QCOMPARE(retriedTask.status, ClipTaskStatus::Running);
    QCOMPARE(retriedTask.sourceId, sourceId);
    QCOMPARE(retriedTask.title, QStringLiteral("原始任务"));
    QCOMPARE(retriedTask.optionsJson, originalOptionsJson);
    // 原失败任务保留为历史记录。
    QCOMPARE(h.repo->clipTask(original.taskId).status, ClipTaskStatus::Failed);

    FakeClipTaskRunner *runner = h.runnerForTask(retried.taskId);
    QVERIFY(runner != nullptr);
    QCOMPARE(runner->request().promptText, QStringLiteral("重试提示词"));
    QCOMPARE(runner->request().llmModel, QStringLiteral("model-retry"));
    QCOMPARE(runner->request().targetClipCount, 2);
    QVERIFY(!runner->request().stickers);
    runner->finish(true, QStringLiteral("完成"));

    // 旧任务（没有参数快照）不能直接重试。
    QString error;
    const qint64 legacyId =
        h.repo->createClipTask(sourceId, QStringLiteral("旧任务"), &error);
    QVERIFY(legacyId > 0);
    QVERIFY(h.repo->finishClipTask(legacyId, ClipTaskStatus::Failed,
                                   QStringLiteral("旧失败"), &error));
    const ClipTaskEnqueueResult legacyRetry = h.manager->retry(legacyId);
    QVERIFY(!legacyRetry.ok());
    QVERIFY(legacyRetry.error.contains(QStringLiteral("参数快照")));
    QCOMPARE(h.repo->clipTask(legacyId).status, ClipTaskStatus::Failed);

    // 不存在的任务重试返回错误。
    const ClipTaskEnqueueResult missingRetry = h.manager->retry(999999);
    QVERIFY(!missingRetry.ok());
    QVERIFY(!missingRetry.error.isEmpty());

    // 损坏的参数快照在调度时标记失败，不启动执行器，后续任务继续。
    const qint64 corruptId = h.repo->createClipTaskWithOptions(
        sourceId, QStringLiteral("损坏任务"), QStringLiteral("not-json"),
        ClipTaskStatus::Queued, &error);
    QVERIFY(corruptId > 0);
    QSignalSpy corruptFinished(h.manager.get(), &ClipTaskManager::taskFinished);
    h.manager->pump();
    QCOMPARE(h.repo->clipTask(corruptId).status, ClipTaskStatus::Failed);
    QVERIFY(h.repo->clipTask(corruptId).message.contains(QStringLiteral("损坏")));
    QCOMPARE(corruptFinished.count(), 1);
    QCOMPARE(corruptFinished.at(0).at(0).toLongLong(), corruptId);
    QVERIFY(h.runnerForTask(corruptId) == nullptr);

    // 损坏任务结束后，正常入队仍可立即启动。
    const ClipTaskEnqueueResult after =
        h.manager->enqueue(sourceId, QStringLiteral("后续任务"), makeOptions());
    QVERIFY(after.ok());
    QVERIFY(after.started);
    h.runnerForTask(after.taskId)->finish(true, QStringLiteral("完成"));
}

void TestLiveMixClipQueue::cancelQueuedAndRunning()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));
    const qint64 sourceC = h.addSource(QStringLiteral("源C"));

    const ClipTaskEnqueueResult first =
        h.manager->enqueue(sourceA, QStringLiteral("任务A"), makeOptions());
    const ClipTaskEnqueueResult second =
        h.manager->enqueue(sourceB, QStringLiteral("任务B"), makeOptions());
    const ClipTaskEnqueueResult third =
        h.manager->enqueue(sourceC, QStringLiteral("任务C"), makeOptions());
    QVERIFY(first.started && !second.started && !third.started);
    QSignalSpy finishedSpy(h.manager.get(), &ClipTaskManager::taskFinished);

    // 取消排队中的任务：记录直接删除，不影响运行中任务。
    QString error;
    QVERIFY2(h.manager->cancelQueued(second.taskId, &error), qPrintable(error));
    QCOMPARE(h.repo->clipTask(second.taskId).id, qint64(-1));
    QCOMPARE(h.manager->queuedCount(), 1);
    QCOMPARE(h.manager->queuedPosition(third.taskId), 0);
    QVERIFY(!h.manager->cancelQueued(second.taskId, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!h.manager->cancelQueued(first.taskId, &error));
    QVERIFY(error.contains(QStringLiteral("只能取消排队")));
    QCOMPARE(h.repo->clipTask(first.taskId).status, ClipTaskStatus::Running);

    // 取消运行中的任务：置取消标志并调用执行器 cancel，再次取消被拒绝。
    QVERIFY2(h.manager->cancelRunning(first.taskId, &error), qPrintable(error));
    FakeClipTaskRunner *runnerA = h.runnerForTask(first.taskId);
    QVERIFY(runnerA != nullptr);
    QCOMPARE(runnerA->cancelCount, 1);
    QVERIFY(runnerA->abortRequested());
    QCOMPARE(h.repo->clipTask(first.taskId).message, QStringLiteral("正在取消…"));
    QVERIFY(!h.manager->cancelRunning(first.taskId, &error));
    QVERIFY(error.contains(QStringLiteral("正在取消")));
    QVERIFY(!h.manager->cancelRunning(999999, &error));
    QVERIFY(error.contains(QStringLiteral("不在运行中")));

    // 执行器以“已取消”结束后，队列中的下一个任务自动开始。
    runnerA->finish(false, QStringLiteral("已取消"));
    QCOMPARE(h.repo->clipTask(first.taskId).status, ClipTaskStatus::Failed);
    QCOMPARE(h.repo->clipTask(first.taskId).message, QStringLiteral("已取消"));
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.at(0).at(0).toLongLong(), first.taskId);
    QCOMPARE(finishedSpy.at(0).at(1).toBool(), false);
    QCOMPARE(finishedSpy.at(0).at(2).toString(), QStringLiteral("已取消"));
    QCOMPARE(h.repo->clipTask(third.taskId).status, ClipTaskStatus::Running);
    FakeClipTaskRunner *runnerC = h.runnerForTask(third.taskId);
    QVERIFY(runnerC != nullptr);
    QCOMPARE(runnerC->startCount, 1);
    runnerC->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.manager->runningCount(), 0);
}

void TestLiveMixClipQueue::shutdownMarksInterruptedTasks()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));

    const ClipTaskEnqueueResult running =
        h.manager->enqueue(sourceA, QStringLiteral("运行中"), makeOptions());
    const ClipTaskEnqueueResult queued =
        h.manager->enqueue(sourceB, QStringLiteral("排队中"), makeOptions());
    QVERIFY(running.started && !queued.started);
    FakeClipTaskRunner *runner = h.runnerForTask(running.taskId);
    QVERIFY(runner != nullptr);
    const std::shared_ptr<std::atomic<int>> cancelCounter = runner->cancelCounter;
    const std::shared_ptr<std::atomic<bool>> abortFlag = runner->request().abort;

    h.manager->shutdown();
    QCOMPARE(h.repo->clipTask(running.taskId).status, ClipTaskStatus::Failed);
    QCOMPARE(h.repo->clipTask(running.taskId).message,
             QStringLiteral("应用退出时任务未完成。"));
    QCOMPARE(h.repo->clipTask(queued.taskId).status, ClipTaskStatus::Failed);
    QCOMPARE(h.repo->clipTask(queued.taskId).message,
             QStringLiteral("应用退出时任务尚未开始，可重试。"));
    QVERIFY(h.repo->clipTask(queued.taskId).finishedAtMs > 0);
    QCOMPARE(cancelCounter->load(), 1);
    QVERIFY(abortFlag != nullptr);
    // 管理器先断开信号再取消；生产执行器 cancel 会置取消标志。
    QCOMPARE(h.manager->runningCount(), 0);

    // 重复 shutdown 幂等；退出过程中不再接受新任务。
    h.manager->shutdown();
    const ClipTaskEnqueueResult rejected =
        h.manager->enqueue(sourceA, QStringLiteral("退出后"), makeOptions());
    QVERIFY(!rejected.ok());
    QVERIFY(rejected.error.contains(QStringLiteral("退出")));
}

void TestLiveMixClipQueue::validationErrorsDoNotCreateTasks()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceId = h.addSource(QStringLiteral("源A"), 30LL * 60 * 1000);

    // 未配置 API Key。
    AppConfig noKey = h.store->config();
    noKey.service.apiKey.clear();
    h.store->setConfig(noKey);
    ClipTaskEnqueueResult result =
        h.manager->enqueue(sourceId, QStringLiteral("任务"), makeOptions());
    QVERIFY(!result.ok());
    QVERIFY(result.error.contains(QStringLiteral("API 密钥")));
    QVERIFY(h.repo->clipTasks().isEmpty());

    AppConfig withKey = h.store->config();
    withKey.service.apiKey = QStringLiteral("test-key");
    h.store->setConfig(withKey);

    // 源视频不存在。
    result = h.manager->enqueue(999999, QStringLiteral("任务"), makeOptions());
    QVERIFY(!result.ok());
    QVERIFY(!result.error.isEmpty());

    // 源视频未就绪（录制中）。
    QString error;
    const RecordingHandle recording = h.repo->createRecordingSource(
        QStringLiteral("录制中"), QStringLiteral("http://example.invalid/live.m3u8"),
        h.dir.filePath(QStringLiteral("rec.m3u8")), 1000, QStringLiteral("hls"), &error);
    QVERIFY2(recording.sourceId > 0, qPrintable(error));
    result = h.manager->enqueue(recording.sourceId, QStringLiteral("任务"), makeOptions());
    QVERIFY(!result.ok());
    QVERIFY(result.error.contains(QStringLiteral("源视频不可用")));

    // 提示词为空。
    result = h.manager->enqueue(sourceId, QStringLiteral("任务"), makeOptions(QString()));
    QVERIFY(!result.ok());
    QVERIFY(result.error.contains(QStringLiteral("提示词")));

    // 指定数量超出 30 分钟素材允许的 1–6 条范围。
    ClipTaskOptions badCount = makeOptions();
    badCount.targetClipCount = 99;
    result = h.manager->enqueue(sourceId, QStringLiteral("任务"), badCount);
    QVERIFY(!result.ok());
    QVERIFY(result.error.contains(QStringLiteral("成片数量需在 1–6 条之间")));
    badCount.targetClipCount = 0;
    // 0 与负数按自动处理，不触发范围校验（但需要合法提示词）。
    result = h.manager->enqueue(sourceId, QStringLiteral("自动任务"), badCount);
    QVERIFY2(result.ok(), qPrintable(result.error));
    QVERIFY(result.started);
    h.runnerForTask(result.taskId)->finish(true, QStringLiteral("完成"));

    // 校验失败不会留下任务记录（此前只有一条成功的自动任务）。
    QCOMPARE(h.repo->clipTasks().size(), 1);
}

void TestLiveMixClipQueue::replayCacheIsolatedPerTask()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));
    h.setMaxConcurrent(2);

    QSignalSpy eventSpy(h.manager.get(), &ClipTaskManager::taskEvent);
    const ClipTaskEnqueueResult first =
        h.manager->enqueue(sourceA, QStringLiteral("A"), makeOptions());
    const ClipTaskEnqueueResult second =
        h.manager->enqueue(sourceB, QStringLiteral("B"), makeOptions());
    QVERIFY(first.started && second.started);
    QCOMPARE(h.manager->runningCount(), 2);

    FakeClipTaskRunner *runnerA = h.runnerForTask(first.taskId);
    FakeClipTaskRunner *runnerB = h.runnerForTask(second.taskId);
    QVERIFY(runnerA != nullptr && runnerB != nullptr);

    PipelineUi::Event eventA;
    eventA.type = PipelineUi::EventType::AsrProgress;
    eventA.text = QStringLiteral("A段");
    eventA.percent = 20;
    PipelineUi::Event eventB;
    eventB.type = PipelineUi::EventType::SelectPlanned;
    eventB.text = QStringLiteral("B选片");
    eventB.count = 3;
    runnerA->emitPipelineEvent(eventA);
    runnerB->emitPipelineEvent(eventB);
    QCOMPARE(h.manager->cachedEvents(first.taskId).size(), 1);
    QCOMPARE(h.manager->cachedEvents(second.taskId).size(), 1);
    QCOMPARE(h.manager->cachedEvents(first.taskId).at(0).text, QStringLiteral("A段"));
    QCOMPARE(h.manager->cachedEvents(second.taskId).at(0).text, QStringLiteral("B选片"));
    QCOMPARE(eventSpy.count(), 2);
    QCOMPARE(eventSpy.at(0).at(0).toLongLong(), first.taskId);
    QCOMPARE(eventSpy.at(1).at(0).toLongLong(), second.taskId);

    // A 结束后其缓存被清空，不影响仍在运行的 B。
    runnerA->finish(true, QStringLiteral("完成"));
    QVERIFY(h.manager->cachedEvents(first.taskId).isEmpty());
    QCOMPARE(h.manager->cachedEvents(second.taskId).size(), 1);
    QCOMPARE(h.manager->runningCount(), 1);

    PipelineUi::Event eventB2;
    eventB2.type = PipelineUi::EventType::DraftPlan;
    eventB2.count = 1;
    runnerB->emitPipelineEvent(eventB2);
    QCOMPARE(h.manager->cachedEvents(second.taskId).size(), 2);
    runnerB->finish(true, QStringLiteral("完成"));
    QVERIFY(h.manager->cachedEvents(second.taskId).isEmpty());
    QCOMPARE(h.manager->runningCount(), 0);
}

void TestLiveMixClipQueue::queuePositionsUpdateAsQueueAdvances()
{
    Harness h;
    QVERIFY(h.init());
    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));
    const qint64 sourceC = h.addSource(QStringLiteral("源C"));

    const ClipTaskEnqueueResult a =
        h.manager->enqueue(sourceA, QStringLiteral("A"), makeOptions());
    const ClipTaskEnqueueResult b =
        h.manager->enqueue(sourceB, QStringLiteral("B"), makeOptions());
    const ClipTaskEnqueueResult c =
        h.manager->enqueue(sourceC, QStringLiteral("C"), makeOptions());
    QVERIFY(a.started && !b.started && !c.started);
    QCOMPARE(h.manager->queuedPosition(b.taskId), 0);
    QCOMPARE(h.manager->queuedPosition(c.taskId), 1);
    QVERIFY(h.manager->hasQueuedTask(b.taskId));
    QVERIFY(h.manager->hasRunningTask(a.taskId));
    QVERIFY(!h.manager->hasQueuedTask(a.taskId));
    QCOMPARE(h.manager->queuedPosition(a.taskId), -1);

    QString error;
    QVERIFY(h.manager->cancelQueued(b.taskId, &error));
    QCOMPARE(h.manager->queuedPosition(c.taskId), 0);
    QCOMPARE(h.manager->queuedCount(), 1);

    h.runnerForTask(a.taskId)->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.repo->clipTask(c.taskId).status, ClipTaskStatus::Running);
    QCOMPARE(h.manager->queuedPosition(c.taskId), -1);
    QVERIFY(!h.manager->hasQueuedTask(c.taskId));
    QVERIFY(h.manager->hasRunningTask(c.taskId));
    QCOMPARE(h.manager->queuedCount(), 0);

    h.runnerForTask(c.taskId)->finish(true, QStringLiteral("完成"));
    QVERIFY(!h.manager->hasRunningTask(c.taskId));
    QCOMPARE(h.manager->runningCount(), 0);
}

void TestLiveMixClipQueue::concurrencySettingNormalizesToSupportedRange()
{
    Harness h;
    QVERIFY(h.init());
    h.setMaxConcurrent(0);
    QCOMPARE(h.store->config().finish.maxConcurrentTasks, 1);
    h.setMaxConcurrent(99);
    QCOMPARE(h.store->config().finish.maxConcurrentTasks, 3);

    const qint64 sourceA = h.addSource(QStringLiteral("源A"));
    const qint64 sourceB = h.addSource(QStringLiteral("源B"));
    const qint64 sourceC = h.addSource(QStringLiteral("源C"));
    const qint64 sourceD = h.addSource(QStringLiteral("源D"));
    const ClipTaskEnqueueResult a =
        h.manager->enqueue(sourceA, QStringLiteral("A"), makeOptions());
    const ClipTaskEnqueueResult b =
        h.manager->enqueue(sourceB, QStringLiteral("B"), makeOptions());
    const ClipTaskEnqueueResult c =
        h.manager->enqueue(sourceC, QStringLiteral("C"), makeOptions());
    const ClipTaskEnqueueResult d =
        h.manager->enqueue(sourceD, QStringLiteral("D"), makeOptions());
    QVERIFY(a.started && b.started && c.started);
    QVERIFY(!d.started);
    QCOMPARE(h.manager->runningCount(), 3);
    QCOMPARE(h.manager->queuedCount(), 1);

    h.runnerForTask(a.taskId)->finish(true, QStringLiteral("完成"));
    h.runnerForTask(b.taskId)->finish(true, QStringLiteral("完成"));
    h.runnerForTask(c.taskId)->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.repo->clipTask(d.taskId).status, ClipTaskStatus::Running);
    h.runnerForTask(d.taskId)->finish(true, QStringLiteral("完成"));
    QCOMPARE(h.manager->runningCount(), 0);
}

void TestLiveMixClipQueue::concurrencyBudgetEnforcesGlobalLimits()
{
    ClipConcurrencyBudget budget;
    QCOMPARE(budget.limit(ClipConcurrencyBudget::AsrChunk), kMaxConcurrentAsrChunks);
    QCOMPARE(budget.limit(ClipConcurrencyBudget::LlmSelection),
             kMaxConcurrentLlmSelections);
    QCOMPARE(budget.limit(ClipConcurrencyBudget::DraftBuild),
             kMaxConcurrentDraftBuilds);
    QCOMPARE(budget.active(ClipConcurrencyBudget::AsrChunk), 0);

    // ASR 分片预算：占满后拒绝，归还后恢复。
    for (int i = 0; i < kMaxConcurrentAsrChunks; ++i) {
        QVERIFY(budget.hasCapacity(ClipConcurrencyBudget::AsrChunk));
        QVERIFY(budget.tryAcquire(ClipConcurrencyBudget::AsrChunk));
        QCOMPARE(budget.active(ClipConcurrencyBudget::AsrChunk), i + 1);
    }
    QVERIFY(!budget.hasCapacity(ClipConcurrencyBudget::AsrChunk));
    QVERIFY(!budget.tryAcquire(ClipConcurrencyBudget::AsrChunk));
    QCOMPARE(budget.active(ClipConcurrencyBudget::AsrChunk), kMaxConcurrentAsrChunks);
    // 其它类型预算相互独立。
    QVERIFY(budget.hasCapacity(ClipConcurrencyBudget::LlmSelection));
    QVERIFY(budget.tryAcquire(ClipConcurrencyBudget::LlmSelection));
    QCOMPARE(budget.active(ClipConcurrencyBudget::LlmSelection), 1);
    budget.release(ClipConcurrencyBudget::LlmSelection);
    QCOMPARE(budget.active(ClipConcurrencyBudget::LlmSelection), 0);
    QCOMPARE(budget.active(ClipConcurrencyBudget::AsrChunk), kMaxConcurrentAsrChunks);
    budget.release(ClipConcurrencyBudget::AsrChunk);
    QCOMPARE(budget.active(ClipConcurrencyBudget::AsrChunk), kMaxConcurrentAsrChunks - 1);
    QVERIFY(budget.hasCapacity(ClipConcurrencyBudget::AsrChunk));
    QVERIFY(budget.tryAcquire(ClipConcurrencyBudget::AsrChunk));
    QVERIFY(!budget.tryAcquire(ClipConcurrencyBudget::AsrChunk));
    for (int i = 0; i < kMaxConcurrentAsrChunks; ++i) {
        budget.release(ClipConcurrencyBudget::AsrChunk);
    }
    QCOMPARE(budget.active(ClipConcurrencyBudget::AsrChunk), 0);
    // 多余 release 不应把计数变成负数。
    budget.release(ClipConcurrencyBudget::AsrChunk);
    QCOMPARE(budget.active(ClipConcurrencyBudget::AsrChunk), 0);

    // LLM / 草稿预算也各自封顶。
    for (int i = 0; i < kMaxConcurrentLlmSelections; ++i) {
        QVERIFY(budget.tryAcquire(ClipConcurrencyBudget::LlmSelection));
    }
    QVERIFY(!budget.tryAcquire(ClipConcurrencyBudget::LlmSelection));
    budget.release(ClipConcurrencyBudget::LlmSelection);
    QVERIFY(budget.tryAcquire(ClipConcurrencyBudget::LlmSelection));
    for (int i = 0; i < kMaxConcurrentDraftBuilds; ++i) {
        QVERIFY(budget.tryAcquire(ClipConcurrencyBudget::DraftBuild));
    }
    QVERIFY(!budget.tryAcquire(ClipConcurrencyBudget::DraftBuild));
    budget.release(ClipConcurrencyBudget::DraftBuild);
    QVERIFY(budget.hasCapacity(ClipConcurrencyBudget::DraftBuild));
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    cleanTestPaths();
    TestLiveMixClipQueue tc;
    const int status = QTest::qExec(&tc, argc, argv);
    cleanTestPaths();
    return status;
}

#include "tst_livemix_clip_queue.moc"
