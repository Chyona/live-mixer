#pragma once

// 数字人口播流水线（工作线程任务）。
//
// 严格对应界面的四步：
// 1. 解析文案：校验形象与文案、统一画幅、上传正脸视频；
// 2. 合成语音：按所选音色合成配音（预置豆包音色 / 复刻音色）；
// 3. 驱动数字人：调用网关视频对口型（videoretalk），轮询任务；
// 4. 渲染成片：字幕对齐、capcut-mate 草稿包装、云渲染、下载成片与草稿。
//
// 与智能口播（Oral）、智能混剪（Mixcut）的流水线完全独立：只复用
// HttpClient、FfmpegUtils 等通用底层能力，不修改也不调用它们的业务代码。

#include "../data/DigitalData.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>

#include <atomic>

class HttpClient;

namespace Digital {

class ApiClient;
class AssetsClient;
class CapCutClient;
struct CaptionCue;

struct PipelineRequest
{
    int runId = 0;
    QString apiKey;
    QString gatewayBaseUrl;
    DigitalData::DigitalProject project;
    QString cacheDir;
    QString outputDir;
    QString draftRoot;
    bool includeBgm = true;
};

class PipelineService : public QObject
{
    Q_OBJECT

public:
    explicit PipelineService(const PipelineRequest &request,
                             QObject *parent = nullptr);

public slots:
    void run();
    // 线程安全：只设置取消标记，由流水线在阶段/轮询边界退出。
    void cancel();

signals:
    void runUpdated(const DigitalData::DigitalRun &run);
    // success=false 时 message 是面向用户的失败原因，result 不可用。
    void finished(bool success, const QString &message,
                  const DigitalData::DigitalResult &result);

private:
    bool isCancelled() const { return m_cancelled.load(); }

    void initRun();
    void setStage(DigitalData::Stage stage, StudioData::StageStatus status,
                  double progress, const QString &detail);
    void finishStage(DigitalData::Stage stage, const QString &detail);
    void addLog(DigitalData::Stage stage, const QString &text,
                StudioData::Tone tone, bool degradedReport = true);
    void emitRun();
    void updateOverall();

    bool prepareAvatar(CapCutClient *capcut, HttpClient *http, QString *error);
    bool prepareVoice(ApiClient *api, CapCutClient *capcut, QString *error);
    bool driveAvatar(ApiClient *api, QString *error);
    bool composeDraft(CapCutClient *capcut, AssetsClient *assets,
                      ApiClient *api, HttpClient *http, QString *error);
    bool buildCaptions(ApiClient *api, QVector<CaptionCue> *captions,
                       QString *error);
    QVector<CaptionCue> estimateCaptions(int maxChars) const;
    bool addTitleTrack(CapCutClient *capcut, const QString &draftUrl,
                       QString *error);
    bool addCaptionTrack(CapCutClient *capcut, const QString &draftUrl,
                         const QVector<CaptionCue> &captions,
                         QString *error);
    bool addBgmTrack(CapCutClient *capcut, AssetsClient *assets,
                     const QString &draftUrl, QString *error);
    bool renderAndDownload(CapCutClient *capcut, HttpClient *http,
                           const QString &draftUrl, QString *error);
    bool downloadDraft(CapCutClient *capcut, QString *error);
    DigitalData::DigitalResult buildResult() const;

    PipelineRequest m_request;
    DigitalData::DigitalRun m_run;
    QElapsedTimer m_clock;
    int m_logSeq = 0;
    QString m_workDir;
    QString m_avatarUrl;
    QString m_audioUrl;
    QString m_avatarOutputUrl;
    qint64 m_audioDurationMs = 0;
    qint64 m_outputDurationMs = 0;
    qint64 m_avatarDurationMs = 0;
    int m_canvasWidth = 1080;
    int m_canvasHeight = 1920;
    int m_subtitleCount = 0;
    QString m_draftUrl;
    QString m_draftId;
    QString m_draftPath;
    QString m_videoPath;
    QString m_previewPath;
    QString m_renderVideoUrl;
    QString m_bgmName;
    QString m_resultId;
    qint64 m_generatedAt = 0;
    std::atomic_bool m_cancelled{false};
};

} // namespace Digital
