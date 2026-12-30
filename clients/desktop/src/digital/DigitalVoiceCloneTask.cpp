// 数字人声音克隆任务实现。

#include "DigitalVoiceCloneTask.h"

#include "DigitalApiClient.h"
#include "DigitalMediaUtils.h"
#include "../api/HttpClient.h"
#include "../media/FfmpegUtils.h"

#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QThread>

namespace {

constexpr char kCloneModel[] = "cosyvoice-v3.5-flash";
constexpr qint64 kCloneTimeoutMs = 5 * 60 * 1000;

} // namespace

namespace Digital {

VoiceCloneTask::VoiceCloneTask(const VoiceCloneRequest &request,
                               QObject *parent)
    : QObject(parent)
    , m_request(request)
{
}

void VoiceCloneTask::cancel()
{
    m_cancelled.store(true);
}

void VoiceCloneTask::run()
{
    const auto fail = [this](const QString &message) {
        qWarning() << "[digital] voice clone failed:" << message;
        emit finished(false, QString(), QString(), QString(), message);
    };

    if (m_request.apiKey.trimmed().isEmpty()) {
        fail(QStringLiteral("请先在设置中填写 API Key，再克隆音色。"));
        return;
    }
    if (!QFileInfo::exists(m_request.samplePath)) {
        fail(QStringLiteral("人声样本文件不存在，请重新上传。"));
        return;
    }
    const QString name = m_request.name.trimmed().left(30);
    if (name.isEmpty()) {
        fail(QStringLiteral("请填写音色名称。"));
        return;
    }
    if (!QDir().mkpath(m_request.workDir)) {
        fail(QStringLiteral("无法创建音色临时目录。"));
        return;
    }

    emit progressChanged(4, QStringLiteral("正在读取人声样本…"));
    qint64 durationMs = 0;
    FfmpegUtils::mediaDurationMs(m_request.samplePath, &durationMs);
    if (durationMs < 3000) {
        fail(QStringLiteral("人声样本太短，请上传至少 3 秒的清晰人声。"));
        return;
    }
    // 接口要求 3–30 秒；超过 30 秒时取最清晰的前 20 秒，控制训练时长与费用不变。
    const int maxSeconds = durationMs > 30000 ? 20 : 0;
    const QString samplePath =
        QDir(m_request.workDir).filePath(QStringLiteral("voice_sample.mp3"));
    QString mediaError;
    if (!MediaUtils::prepareVoiceSample(m_request.samplePath, samplePath,
                                        maxSeconds, &mediaError)) {
        fail(QStringLiteral("人声样本处理失败：%1").arg(mediaError));
        return;
    }
    if (QFileInfo(samplePath).size() > 7500 * 1024) {
        fail(QStringLiteral("人声样本超过 7.5MB，请换一段更短或更清晰的音频。"));
        return;
    }
    if (isCancelled()) {
        fail(QStringLiteral("已取消克隆"));
        return;
    }

    emit progressChanged(10, QStringLiteral("正在上传人声样本…"));
    HttpClient http;
    ApiClient client(&http);
    VoiceCloneStatus status;
    QString error;
    if (!client.createClonedVoice(m_request.baseUrl, m_request.apiKey,
                                  samplePath, name,
                                  QString::fromLatin1(kCloneModel), &status,
                                  &error)) {
        fail(error);
        return;
    }
    if (status.voiceId.isEmpty()) {
        fail(QStringLiteral("克隆音色创建成功，但未返回音色 ID。"));
        return;
    }

    emit progressChanged(22, QStringLiteral("音色训练中，通常需要 1–3 分钟…"));
    QElapsedTimer clock;
    clock.start();
    QString lastQueryError;
    while (!isCancelled() && clock.elapsed() < kCloneTimeoutMs) {
        QThread::msleep(3000);
        if (isCancelled()) {
            break;
        }
        VoiceCloneStatus current;
        QString statusError;
        if (!client.clonedVoiceStatus(m_request.baseUrl, m_request.apiKey,
                                      status.voiceId, &current, &statusError,
                                      [this] { return isCancelled(); })) {
            if (isCancelled()) {
                break;
            }
            // 状态查询偶发失败时继续等待，避免一次网络抖动丢弃已付费音色。
            lastQueryError = statusError;
            qWarning() << "[digital] voice clone status query failed:" << statusError;
            const int percent = qMin(
                88, 22 + int(clock.elapsed() * 66 / kCloneTimeoutMs));
            emit progressChanged(percent,
                                 QStringLiteral("等待音色训练结果：%1")
                                     .arg(statusError));
            continue;
        }
        const QString state = current.status.toUpper();
        if (state == QLatin1String("OK")) {
            emit progressChanged(100, QStringLiteral("克隆完成"));
            emit finished(true, status.voiceId,
                          current.model.isEmpty()
                              ? QString::fromLatin1(kCloneModel)
                              : current.model,
                          name, QString());
            return;
        }
        if (state == QLatin1String("UNDEPLOYED")) {
            fail(QStringLiteral("音色未通过审核，请换一段清晰、无背景音乐的"
                                "人声样本重新克隆。"));
            return;
        }
        const int percent =
            qMin(88, 22 + int(clock.elapsed() * 66 / kCloneTimeoutMs));
        emit progressChanged(
            percent,
            state == QLatin1String("DEPLOYING") || current.status.isEmpty()
                ? QStringLiteral("音色训练中，通常需要 1–3 分钟…")
                : QStringLiteral("正在等待音色状态：%1").arg(current.status));
    }
    if (isCancelled()) {
        fail(QStringLiteral("已取消克隆（云端训练可能仍会继续）。"));
    } else if (!lastQueryError.isEmpty()) {
        fail(QStringLiteral("音色训练超时，请稍后在音色库重试。最近状态查询错误：%1")
                 .arg(lastQueryError));
    } else {
        fail(QStringLiteral("音色训练超时，请稍后在音色库重试。"));
    }
}

} // namespace Digital
