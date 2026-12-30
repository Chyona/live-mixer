#pragma once

#include "ClipTypes.h"
#include "MediaTypes.h"
#include "PromptTypes.h"

#include <QSqlDatabase>
#include <QString>
#include <QVector>

struct RecordingHandle
{
    qint64 sourceId = -1;
    qint64 sessionId = -1;
};

// SQLite-backed business data: source videos and recording sessions.
// User preferences are intentionally not stored here; see ConfigStore.
class MediaRepository
{
public:
    explicit MediaRepository(const QString &databasePath = QString());
    ~MediaRepository();

    MediaRepository(const MediaRepository &) = delete;
    MediaRepository &operator=(const MediaRepository &) = delete;

    QString databasePath() const { return m_databasePath; }
    bool isOpen() const { return m_db.isOpen(); }
    bool open(QString *error = nullptr);
    void close();

    QVector<MediaSource> sources(QString *error = nullptr) const;
    MediaSource source(qint64 sourceId, QString *error = nullptr) const;

    // ASR 缓存：fingerprint 由源文件大小和修改时间组成，源文件变化后会重新识别。
    // found 表示是否命中缓存；函数返回值表示数据库操作是否成功。
    bool loadCachedAsr(qint64 sourceId, const QString &fingerprint,
                       AsrTranscript *transcript, bool *found,
                       QString *error = nullptr) const;
    bool saveAsrResult(qint64 sourceId, const QString &fingerprint,
                       const AsrTranscript &transcript, QString *error = nullptr);

    // 读取源视频保存的完整转写稿（直播全文），不校验源文件指纹：
    // 结果页导出 SRT 时即使源文件已移动或删除也能导出已完成的转写。
    bool hasAsrResult(qint64 sourceId, bool *found, QString *error = nullptr) const;
    bool loadAsrResult(qint64 sourceId, AsrTranscript *transcript, bool *found,
                       QString *error = nullptr) const;

    // 分片级 ASR 缓存：长直播按分片识别后逐片缓存，任务重跑/失败恢复时
    // 只重做未完成分片，避免重复计费。cacheKey 含源指纹、样本区间与模型名。
    bool loadCachedAsrChunk(qint64 sourceId, const QString &cacheKey,
                            AsrTranscript *transcript, bool *found,
                            QString *error = nullptr) const;
    bool saveAsrChunk(qint64 sourceId, const QString &cacheKey,
                      const AsrTranscript &transcript, QString *error = nullptr);

    // 剪映草稿记录（一条切片对应一条草稿）。
    qint64 addClipDraft(const ClipDraft &draft, QString *error = nullptr);
    QVector<ClipDraft> clipDrafts(qint64 sourceId = -1,
                                  QString *error = nullptr) const;
    QVector<ClipDraft> clipDraftsForTask(qint64 taskId,
                                         QString *error = nullptr) const;
    ClipDraft clipDraft(qint64 id, QString *error = nullptr) const;
    bool markDraftDownloaded(qint64 draftId, const QString &localPath,
                             QString *error = nullptr);
    // 记录最近一次导出成片的本地路径，重启后仍可显示首帧并预览。
    bool markDraftExported(qint64 draftId, const QString &videoPath,
                           QString *error = nullptr);

    // 一键成片任务：启动时创建，进度随时更新，结束后保留历史供任务中心回看。
    qint64 createClipTask(qint64 sourceId, const QString &title,
                          QString *error = nullptr);
    // 带参数快照与初始状态创建任务（排队队列使用）。
    qint64 createClipTaskWithOptions(qint64 sourceId, const QString &title,
                                     const QString &optionsJson,
                                     ClipTaskStatus status,
                                     QString *error = nullptr);
    // 排队任务取得执行槽位：queued → running。任务不在排队状态时返回 false。
    bool markClipTaskRunning(qint64 taskId, QString *error = nullptr);
    // 按入队顺序返回排队中的任务。
    QVector<ClipTask> queuedClipTasks(QString *error = nullptr) const;
    // 取消排队中的任务；运行中/已结束的任务不会被删除。
    bool removeQueuedClipTask(qint64 taskId, QString *error = nullptr);
    bool updateClipTask(qint64 taskId, int step, int progress, const QString &message,
                        QString *error = nullptr);
    bool incrementClipTaskDrafts(qint64 taskId, QString *error = nullptr);
    bool finishClipTask(qint64 taskId, ClipTaskStatus status, const QString &message,
                        QString *error = nullptr);
    QVector<ClipTask> clipTasks(QString *error = nullptr) const;
    ClipTask clipTask(qint64 id, QString *error = nullptr) const;
    // 该源视频当前的活跃任务：运行中优先，其次最早入队；没有时返回 id < 0。
    ClipTask activeClipTaskForSource(qint64 sourceId,
                                     QString *error = nullptr) const;
    // 应用退出后遗留的 running / queued 任务标记为失败，避免任务中心永远显示
    // 运行中或排队中；正在运行的任务提示未完成，排队任务保留快照供重试。
    bool recoverInterruptedClipTasks(QString *error = nullptr);

    // 用户创建的提示词；内置提示词不在数据库中，见 PromptCatalog。
    QVector<PromptEntry> userPrompts(QString *error = nullptr) const;
    qint64 addPrompt(const QString &name, const QString &note, const QString &content,
                     QString *error = nullptr);
    bool updatePrompt(qint64 promptId, const QString &name, const QString &note,
                      const QString &content, QString *error = nullptr);
    bool removePrompt(qint64 promptId, QString *error = nullptr);

    // container 为 "hls"（直播录制）或 "mp4"（mp4 直链下载）。
    RecordingHandle createRecordingSource(const QString &title, const QString &sourceUri,
                                          const QString &outputPath, qint64 startedAtMs,
                                          const QString &container = QStringLiteral("hls"),
                                          QString *error = nullptr);

    qint64 importLocalSource(const QString &title, const QString &filePath,
                             const QString &note, const ProbeInfo &probe,
                             QString *error = nullptr);

    bool finishRecording(qint64 sourceId, qint64 sessionId, SessionStatus sessionStatus,
                         SourceStatus sourceStatus, qint64 durationMs, qint64 sizeBytes,
                         const QString &errorMessage, qint64 finishedAtMs,
                         QString *error = nullptr);

    // 修正素材时长：HLS 录像的时长最初按播放列表 EXTINF 累加，若录制期间发生
    // 时间戳跳变，合成后的完整 MP4 时间轴会更短；成片流程以实际 MP4 时长为准
    // 并回写，避免列表显示、数量上限与裁剪时间轴不一致。
    bool updateSourceDuration(qint64 sourceId, qint64 durationMs,
                              QString *error = nullptr);

    bool removeSource(qint64 sourceId, QString *error = nullptr);

    // 合并素材：创建合并中的源视频记录并按顺序绑定子素材（子素材折叠隐藏，
    // 删除合并记录时通过级联自动恢复显示）。至少需要 2 段已完成的素材。
    qint64 createMergeSource(const QString &title, const QVector<qint64> &childIds,
                             const QString &outputPath, qint64 createdAtMs,
                             QString *error = nullptr);
    // 合并成功：写入成品路径对应的时长/体积/探测信息并转为 ready。
    bool finishMergeSource(qint64 sourceId, qint64 durationMs, qint64 sizeBytes,
                           const QString &probeJson, QString *error = nullptr);
    // 合并失败：保留记录与子素材绑定，卡片可重试或删除（删除后恢复子素材）。
    bool failMergeSource(qint64 sourceId, const QString &errorMessage,
                         QString *error = nullptr);
    // 重试失败的合并任务：回到合并中状态。
    bool restartMergeSource(qint64 sourceId, QString *error = nullptr);
    // 取消合并：删除合并记录，子素材恢复显示。
    bool discardMergeSource(qint64 sourceId, QString *error = nullptr);
    // 按拼接顺序返回合并素材的子素材 ID。
    QVector<qint64> mergeChildIds(qint64 parentId, QString *error = nullptr) const;
    // 应用退出时把仍处于合并中的素材标记为失败，重启后可重试。
    bool recoverInterruptedMerges(QString *error = nullptr);

    // Marks sessions left in the "recording" state by a previous process as
    // interrupted. Partial recordings are kept and flagged with a warning.
    bool recoverInterrupted(QString *error = nullptr);

    static QString defaultDatabasePath();

private:
    bool ensureSchema(QString *error);
    int schemaVersion();

    QString m_connectionName;
    QString m_databasePath;
    QSqlDatabase m_db;
};
