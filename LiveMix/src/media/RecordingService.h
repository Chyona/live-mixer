#pragma once

#include <QHash>
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QString>

class ConfigStore;
class MediaRepository;
class QNetworkAccessManager;
class QNetworkReply;

// Owns online sources: progressive mp4 links are downloaded over HTTP as the
// original file, while live/HLS/unknown links are recorded with ffmpeg.
// Douyin, WeChat Channels, Kuaishou and Bilibili live room pages are resolved
// to their signed stream URL first.
// Configuration is read from ConfigStore at job start.
class RecordingService : public QObject
{
    Q_OBJECT

public:
    struct StartResult
    {
        bool ok = false;
        // 同地址任务已在进行中时不重复创建，duplicate=true 且 error 为提示文案；
        // 此时 sourceId（录制/下载中）或 pendingId（探测/解析中）指向已有任务。
        bool duplicate = false;
        qint64 sourceId = -1;
        qint64 sessionId = -1;
        // 异步开始流程（链接探测 / 直播间解析）的临时任务 ID。
        // 该阶段素材尚未落库，UI 可先用它展示占位卡片；同步创建时为 -1。
        qint64 pendingId = -1;
        QString error;
    };

    RecordingService(ConfigStore *configStore, MediaRepository *repository,
                     QObject *parent = nullptr);
    ~RecordingService() override;

    StartResult startOnlineRecording(const QString &uri, const QString &title = QString());
    bool stopRecording(qint64 sourceId);
    bool isRecording(qint64 sourceId) const;
    void stopAllAndWait(int timeoutMs = 8000);
    void shutdown();

    // 由链接与可选标题推导展示名称；录制占位卡片与后台落库共用同一规则。
    static QString deriveTitle(const QString &uri, const QString &title);

signals:
    // pendingId 对应异步开始流程的占位任务；同步创建素材时为 -1。
    void sourceAdded(qint64 sourceId, qint64 pendingId);
    void recordingProgress(qint64 sourceId, qint64 durationMs);
    // 直链下载进度：totalBytes 未知时为 -1。
    void downloadProgress(qint64 sourceId, qint64 receivedBytes, qint64 totalBytes);
    // 下载后的处理阶段（如音频转码）提示。
    void downloadStatus(qint64 sourceId, const QString &text);
    // 异步开始阶段若失败，sourceId 为 -1、pendingId 指向对应的占位卡片。
    void recordingFinished(qint64 sourceId, qint64 pendingId, bool success,
                           const QString &message);

private:
    struct Job;
    struct Probe;
    struct DouyinResolve;
    struct WechatChannelsResolve;
    struct KuaishouResolve;
    struct BilibiliResolve;

    Job *findJob(qint64 sourceId) const;
    // 同地址的录制/下载/探测/解析任务已在执行时返回 true，
    // 并通过 sourceId / pendingId 返回已有任务 ID。
    bool hasActiveDuplicate(const QString &sourceUri, qint64 *sourceId,
                            qint64 *pendingId) const;

    // 先探测链接内容：mp4 直链走下载，其余交给 ffmpeg 录制。
    void beginLinkProbe(const QString &uri, const QString &title, qint64 pendingId);
    void finishLinkProbe(Probe *probe, bool timedOut);
    void abortPendingProbes();

    // 抖音直播间：页面里的流地址带签名且会变化，因此每次录制都重新
    // 拉取页面解析 FLV / HLS 地址，并先确认流可播放再开始录制。
    void beginDouyinResolve(const QString &pageUri, const QString &title,
                            qint64 pendingId);
    void finishDouyinPage(DouyinResolve *resolve, bool timedOut);
    void beginDouyinStreamProbe(DouyinResolve *resolve);
    void finishDouyinStreamProbe(DouyinResolve *resolve, bool timedOut);
    void failDouyinResolve(DouyinResolve *resolve, const QString &message);
    void abortPendingDouyinResolves();

    // 视频号直播间：页面是 SPA，流地址由 finder-preview 接口下发且带签名，
    // 因此每次录制都重新调用 live/get_live_info 解析 HLS / FLV 地址，
    // 并先确认流可播放再开始录制。
    void beginWechatChannelsResolve(const QString &pageUri, const QString &title,
                                    qint64 pendingId);
    void finishWechatChannelsInfo(WechatChannelsResolve *resolve, bool timedOut);
    void beginWechatChannelsStreamProbe(WechatChannelsResolve *resolve);
    void finishWechatChannelsStreamProbe(WechatChannelsResolve *resolve, bool timedOut);
    void failWechatChannelsResolve(WechatChannelsResolve *resolve,
                                   const QString &message);
    void abortPendingWechatChannelsResolves();

    // 快手直播间：页面内嵌的 __INITIAL_STATE__ 带有签名流地址且会过期，
    // 因此每次录制都重新打开直播间页面解析 FLV / HLS 地址，
    // 并先确认流可播放再开始录制。
    void beginKuaishouResolve(const QString &pageUri, const QString &title,
                              qint64 pendingId);
    void beginKuaishouPageRequest(KuaishouResolve *resolve);
    void finishKuaishouPage(KuaishouResolve *resolve, bool timedOut);
    void beginKuaishouStreamProbe(KuaishouResolve *resolve);
    void finishKuaishouStreamProbe(KuaishouResolve *resolve, bool timedOut);
    void failKuaishouResolve(KuaishouResolve *resolve, const QString &message);
    void abortPendingKuaishouResolves();

    // B站直播间：先调用房间信息接口确认开播状态与标题，再调用播放地址接口
    // 解析带签名的 FLV / HLS 地址，并先确认流可播放再开始录制。
    void beginBilibiliResolve(const QString &pageUri, const QString &title,
                              qint64 pendingId);
    void beginBilibiliInfoRequest(BilibiliResolve *resolve);
    void finishBilibiliInfo(BilibiliResolve *resolve, bool timedOut);
    void beginBilibiliPlayInfoRequest(BilibiliResolve *resolve);
    void finishBilibiliPlayInfo(BilibiliResolve *resolve, bool timedOut);
    void beginBilibiliStreamProbe(BilibiliResolve *resolve);
    void finishBilibiliStreamProbe(BilibiliResolve *resolve, bool timedOut);
    void failBilibiliResolve(BilibiliResolve *resolve, const QString &message);
    void abortPendingBilibiliResolves();

    // forceHls：探测已确认内容是 HLS 播放列表时显式指定 demuxer，
    // 避免无扩展名 / 非标准 MIME 的链接被 ffmpeg 拒绝。
    // inputUri：实际交给 ffmpeg 的流地址（抖音/快手/B站等解析结果）；为空时使用 sourceUri。
    // pendingId：异步开始流程的占位任务 ID；同步调用时为 -1。
    // userAgent / referer：平台 CDN 校验请求头时传给 ffmpeg 的 HTTP 头；为空时不添加。
    // requestedUri：用户最初输入的地址；抖音短链解析后 sourceUri 变为规范房间地址，
    // 去重时仍需匹配原始短链，为空时与 sourceUri 相同。
    StartResult startStreamRecording(const QString &sourceUri, const QString &title,
                                     bool forceHls = false,
                                     const QString &inputUri = QString(),
                                     qint64 pendingId = -1,
                                     const QString &userAgent = QString(),
                                     const QString &referer = QString(),
                                     const QString &requestedUri = QString());
    void startDownloadJob(const QString &sourceUri, const QString &title,
                          qint64 pendingId = -1);
    void handleDownloadReadyRead(Job *job);
    void handleDownloadFinished(Job *job);
    void beginAudioNormalization(Job *job);
    // warning 写入源视频的 error_message；message 用于完成提示。
    void finishDownloadFile(Job *job, bool normalized, const QString &message,
                            const QString &warning = QString());

    void handleStandardOutput(Job *job);
    void handleStandardError(Job *job);
    void handleFinished(Job *job, int exitCode, QProcess::ExitStatus exitStatus);
    void finalize(Job *job, bool success, const QString &message);

    static bool isHttpUrl(const QString &uri);

    ConfigStore *m_configStore = nullptr;
    MediaRepository *m_repository = nullptr;
    QNetworkAccessManager *m_network = nullptr;
    // 流探测/重试使用的直连网络管理器：ffmpeg 录制默认不走系统代理，
    // 代理探测失败（例如代理出口导致平台下发不可达的边缘节点）时改直连重试。
    QNetworkAccessManager *m_directNetwork = nullptr;
    QHash<qint64, Job *> m_jobs;
    // 异步开始流程的占位任务自增 ID（不会为 -1）。
    qint64 m_nextPendingId = 1;
    QSet<Probe *> m_probes;
    QSet<DouyinResolve *> m_douyinResolves;
    QSet<WechatChannelsResolve *> m_wechatChannelsResolves;
    QSet<KuaishouResolve *> m_kuaishouResolves;
    QSet<BilibiliResolve *> m_bilibiliResolves;
};
