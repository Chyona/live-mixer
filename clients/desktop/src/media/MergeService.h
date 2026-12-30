#pragma once

// 文件作用：素材合并后台任务。
// 把多段已完成的源视频按顺序拼接为一条 MP4：创建合并中的源视频记录并折叠
// 原素材 -> 后台 ffmpeg 拼接（同规格优先无损 copy，否则统一规格重编码）->
// 成功后转为普通 ready 素材。取消合并会删除合并记录并恢复原素材；失败保留
// 记录与子素材绑定，可重试或删除。

#include <QObject>
#include <QProcess>
#include <QString>
#include <QVector>

class ConfigStore;
class MediaRepository;

class MergeService : public QObject
{
    Q_OBJECT

public:
    struct StartResult
    {
        bool ok = false;
        qint64 sourceId = -1;
        QString error;
    };

    MergeService(ConfigStore *configStore, MediaRepository *repository,
                 QObject *parent = nullptr);
    ~MergeService() override;

    // 按给定顺序合并已完成的素材；标题为空时由调用方保证已填写。
    StartResult startMerge(const QVector<qint64> &sourceIds, const QString &title);
    // 重试失败的合并素材，沿用原顺序与输出路径。
    StartResult retryMerge(qint64 sourceId);
    // 取消正在进行的合并：终止 ffmpeg、清理临时文件并移除合并记录（原素材恢复）。
    bool cancelMerge(qint64 sourceId);
    bool isMerging(qint64 sourceId) const;
    bool hasActiveMerge() const;

    // 启动恢复后清理失败合并遗留的临时文件；在 recoverInterruptedMerges 之后调用。
    void cleanupLeftovers();
    // 应用退出：终止进程，保留数据库记录供下次启动恢复为可重试的失败任务。
    void shutdown();

signals:
    void mergeProgress(qint64 sourceId, int percent);
    // cancelled 为 true 表示用户取消；success 为 false 且 cancelled 为 false 表示失败。
    void mergeFinished(qint64 sourceId, bool success, bool cancelled,
                       const QString &message);

private:
    struct Job;
    struct InputSpec;

    StartResult launch(const QVector<qint64> &sourceIds, const QString &title,
                       qint64 existingSourceId, const QString &existingOutputPath,
                       bool restartExisting);
    bool collectInputs(const QVector<qint64> &sourceIds, QVector<InputSpec> *inputs,
                       QString *error);
    bool startProcess(Job *job, bool copyMode);
    void handleStdout(Job *job);
    void handleStderr(Job *job);
    void handleFinished(Job *job, int exitCode, QProcess::ExitStatus exitStatus);
    void finishSuccess(Job *job, const QString &finalPath, qint64 durationMs,
                       qint64 sizeBytes, const QString &probeJson);
    void failJob(Job *job, const QString &message);
    void cleanupProcess(Job *job);
    void removeJobFiles(const Job *job);

    ConfigStore *m_configStore = nullptr;
    MediaRepository *m_repository = nullptr;
    Job *m_job = nullptr;
};
