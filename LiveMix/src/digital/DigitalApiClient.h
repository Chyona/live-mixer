#pragma once

// 数字人口播网关客户端：AI 写稿、语音合成、声音复刻、视频对口型与
// 字幕文本对齐。与智能口播 / 智能混剪的客户端完全独立，只复用 HttpClient。

#include "../data/DigitalData.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class HttpClient;

namespace Digital {

struct AvatarTaskStatus
{
    QString status; // queued / processing / succeeded / failed / expired
    int progress = 0;
    QString videoUrl;
    QString error;
};

struct VoiceCloneStatus
{
    QString voiceId;
    QString name;
    QString model;
    QString status; // DEPLOYING / OK / UNDEPLOYED
};

struct AlignedCaption
{
    qint64 startUs = 0;
    qint64 endUs = 0;
    QString text;
};

struct ScriptResult
{
    QString script;
    QString title;
    QString description;
    QStringList topics;
};

class ApiClient
{
public:
    using StatusCallback = std::function<void(const QString &)>;

    explicit ApiClient(HttpClient *http);

    // 视频对口型：POST /v1/video/generations，模型固定 videoretalk。
    // videoUrl / audioUrl 必须是公网可访问地址。
    bool submitAvatarVideo(const QString &baseUrl, const QString &apiKey,
                           const QString &videoUrl, const QString &audioUrl,
                           bool extendVideo, QString *taskId, QString *error);

    bool pollAvatarVideo(const QString &baseUrl, const QString &apiKey,
                         const QString &taskId, AvatarTaskStatus *status,
                         QString *error,
                         const std::function<bool()> &shouldAbort = {});

    // 语音合成：POST /v1/audio/speech，同步返回 MP3 二进制并写入 outputPath。
    // model 为空时按音色推断（豆包预置音色用 seed-tts-2.0，复刻音色用 cloneModel）。
    bool synthesizeSpeech(const QString &baseUrl, const QString &apiKey,
                          const QString &text,
                          const DigitalData::DigitalVoice &voice,
                          double speed, const QString &outputPath,
                          QString *error,
                          const StatusCallback &onStatus = {});

    // 声音复刻：POST /v1/audio/voices，返回 voice_id 与初始状态。
    bool createClonedVoice(const QString &baseUrl, const QString &apiKey,
                           const QString &samplePath, const QString &name,
                           const QString &model, VoiceCloneStatus *status,
                           QString *error);

    // 查询复刻音色状态：GET /v1/audio/voices/{voice_id}。
    bool clonedVoiceStatus(const QString &baseUrl, const QString &apiKey,
                           const QString &voiceId, VoiceCloneStatus *status,
                           QString *error,
                           const std::function<bool()> &shouldAbort = {});

    // 文本对齐时间线（autosubrt 独立服务）：给音频与文案，返回逐行微秒时间线。
    bool alignCaptions(const QString &apiKey, const QString &audioUrl,
                       const QString &text, int maxCharsPerLine,
                       QVector<AlignedCaption> *captions, QString *error);

    // AI 口播稿：POST /v1/chat/completions，模型 deepseek-flash。
    // 返回脚本、标题、描述与话题；模型未按 JSON 输出时把正文当作脚本。
    bool generateScript(const QString &baseUrl, const QString &apiKey,
                        const QString &prompt, int variant, ScriptResult *result,
                        QString *error,
                        const StatusCallback &onStatus = {});

    static QString ttsModelForVoice(const DigitalData::DigitalVoice &voice);

private:
    HttpClient *m_http = nullptr;
};

} // namespace Digital
