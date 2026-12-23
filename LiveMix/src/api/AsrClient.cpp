// 文件作用：调用 api.jcaigc.cn 的豆包语音识别异步接口，并把分句结果转换为领域模型。
#include "AsrClient.h"

#include "HttpClient.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QThread>
#include <QUrl>

#include <algorithm>

namespace {

// 豆包标准版：识别效果最好，支持长音频；只接受公网 URL，
// 网关异步接口只负责提交与查询，不再让单条 HTTP 请求等到识别结束。
constexpr char kModel[] = "volc.seedasr.auc";

// 单次请求超时：异步提交和查询都是短请求，必须远低于中间代理常见的
// 10 分钟空闲超时；提交内部要等豆包受理，留 6 分钟余量。
constexpr int kAsrSubmitTimeoutMs = 6 * 60 * 1000;
constexpr int kAsrPollTimeoutMs = 60 * 1000;

// 轮询间隔、瞬时错误退避上限与单个分片的总等待上限。
// 网关中继限流默认 120 次/分钟，一键成片最多 5 个分片并发轮询，
// 间隔取 3 秒并加随机抖动，避免触发限流。
constexpr int kAsrPollIntervalMs = 3000;
constexpr int kAsrPollJitterMs = 1000;
constexpr int kAsrPollBackoffMaxMs = 20000;
constexpr int kAsrTaskMaxWaitMs = 60 * 60 * 1000;

QUrl transcriptionsUrl(const QString &gatewayBaseUrl, const QString &suffix)
{
    QUrl url = QUrl::fromUserInput(gatewayBaseUrl.trimmed());
    if (!url.isValid() || url.host().isEmpty()) {
        return QUrl();
    }
    QString path = url.path();
    if (!path.endsWith(QLatin1Char('/'))) {
        path += QLatin1Char('/');
    }
    url.setPath(path + QStringLiteral("audio/transcriptions") + suffix);
    return url;
}

QUrl taskPollUrl(const QString &gatewayBaseUrl, const QString &taskId)
{
    return transcriptionsUrl(gatewayBaseUrl,
                             QStringLiteral("/tasks/") + taskId);
}

QString errorMessage(const HttpResponse &response)
{
    const QJsonObject error = response.json.value(QStringLiteral("error")).toObject();
    QString message = error.value(QStringLiteral("message")).toString().trimmed();
    if (message.isEmpty()) {
        message = response.json.value(QStringLiteral("message")).toString().trimmed();
    }
    if (message.isEmpty()) {
        message = response.error;
    }
    if (message.isEmpty()) {
        message = QStringLiteral("HTTP %1").arg(response.httpStatus);
    }
    return httpErrorMessage(response, message);
}

bool sleepInterruptible(int milliseconds, const std::function<bool()> &shouldAbort)
{
    int remaining = milliseconds;
    while (remaining > 0) {
        if (shouldAbort && shouldAbort()) {
            return false;
        }
        const int slice = qMin(remaining, 100);
        QThread::msleep(static_cast<unsigned long>(slice));
        remaining -= slice;
    }
    return !(shouldAbort && shouldAbort());
}

int nextPollIntervalMs()
{
    return kAsrPollIntervalMs
        + QRandomGenerator::global()->bounded(kAsrPollJitterMs + 1);
}

int pollBackoffDelayMs(int consecutiveFailures, int retryAfterMs)
{
    if (retryAfterMs > 0) {
        return qBound(500, retryAfterMs, 60000);
    }
    const int shift = qMin(qMax(0, consecutiveFailures - 1), 4);
    return qMin(kAsrPollBackoffMaxMs, kAsrPollIntervalMs << shift);
}

} // namespace

AsrClient::AsrClient(HttpClient *http)
    : m_http(http)
{
}

QString AsrClient::modelName()
{
    return QString::fromLatin1(kModel);
}

bool AsrClient::transcribeAsync(const QString &audioUrl,
                                const QString &gatewayBaseUrl,
                                const QString &apiKey, AsrTranscript *transcript,
                                QString *error, int *httpStatus,
                                int *retryAfterMs,
                                const std::function<bool()> &shouldAbort,
                                bool *taskSubmitted,
                                bool *taskTerminalFailure)
{
    if (httpStatus) {
        *httpStatus = 0;
    }
    if (retryAfterMs) {
        *retryAfterMs = 0;
    }
    if (taskSubmitted) {
        *taskSubmitted = false;
    }
    if (taskTerminalFailure) {
        *taskTerminalFailure = false;
    }
    if (!m_http || !transcript) {
        if (error) {
            *error = QStringLiteral("ASR 客户端未初始化。");
        }
        return false;
    }
    if (audioUrl.trimmed().isEmpty() || apiKey.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("ASR 需要音频 URL 与 API 密钥。");
        }
        return false;
    }

    const QUrl tasksUrl =
        transcriptionsUrl(gatewayBaseUrl, QStringLiteral("/tasks"));
    if (!tasksUrl.isValid() || tasksUrl.host().isEmpty()) {
        if (error) {
            *error = QStringLiteral("API 地址无效：%1").arg(gatewayBaseUrl);
        }
        return false;
    }

    // 提交任务：请求参数与同步接口一致，模型仍用豆包标准版 + file_url。
    // timestamp_granularities 要求每个分句额外返回逐词时间线，字幕按标点
    // 断句后用它对齐起止时间。
    const HttpResponse submitted = m_http->postMultipart(
        tasksUrl,
        {
            {QStringLiteral("file_url"), audioUrl},
            {QStringLiteral("model"), QString::fromLatin1(kModel)},
            {QStringLiteral("language"), QStringLiteral("zh")},
            {QStringLiteral("response_format"), QStringLiteral("verbose_json")},
            {QStringLiteral("timestamp_granularities[]"), QStringLiteral("word")},
        },
        QString(), QString(), QByteArray("Bearer ") + apiKey.toUtf8(),
        kAsrSubmitTimeoutMs, shouldAbort);
    if (httpStatus) {
        *httpStatus = submitted.httpStatus;
    }
    if (retryAfterMs) {
        *retryAfterMs = submitted.retryAfterMs();
    }
    if (!submitted.isHttpOk() || submitted.json.contains(QStringLiteral("error"))) {
        if (error) {
            *error = QStringLiteral("ASR 识别失败：%1").arg(errorMessage(submitted));
        }
        return false;
    }

    // 服务端已经受理（或至少返回了成功响应），后续即使查询失败也不能再重发，
    // 否则会在网关侧重复创建任务并重复计费。
    if (taskSubmitted) {
        *taskSubmitted = true;
    }
    const QString taskId =
        submitted.json.value(QStringLiteral("task_id")).toString().trimmed();
    if (taskId.isEmpty()) {
        if (error) {
            *error = QStringLiteral("ASR 识别失败：异步识别接口未返回任务 ID。");
        }
        return false;
    }

    const QUrl pollUrl = taskPollUrl(gatewayBaseUrl, taskId);
    if (!pollUrl.isValid() || pollUrl.host().isEmpty()) {
        if (error) {
            *error = QStringLiteral("API 地址无效：%1").arg(gatewayBaseUrl);
        }
        return false;
    }
    qInfo() << "ASR async task submitted:" << taskId;
    const QVector<QPair<QByteArray, QByteArray>> headers{
        {QByteArrayLiteral("Authorization"), QByteArray("Bearer ") + apiKey.toUtf8()},
    };

    QElapsedTimer waitClock;
    waitClock.start();
    int pollDelayMs = nextPollIntervalMs();
    int consecutiveFailures = 0;

    while (true) {
        if (shouldAbort && shouldAbort()) {
            if (error) {
                *error = QStringLiteral("已取消");
            }
            return false;
        }
        const qint64 elapsed = waitClock.elapsed();
        if (elapsed >= kAsrTaskMaxWaitMs) {
            if (error) {
                *error = QStringLiteral("ASR 识别失败：异步识别任务等待超时（%1 分钟，任务 %2）。")
                             .arg(kAsrTaskMaxWaitMs / 60000)
                             .arg(taskId);
            }
            return false;
        }
        const int sleepMs = int(qMin<qint64>(pollDelayMs, kAsrTaskMaxWaitMs - elapsed));
        if (!sleepInterruptible(sleepMs, shouldAbort)) {
            if (error) {
                *error = QStringLiteral("已取消");
            }
            return false;
        }

        const HttpResponse polled =
            m_http->getWithHeaders(pollUrl, headers, kAsrPollTimeoutMs, shouldAbort);
        if (httpStatus) {
            *httpStatus = polled.httpStatus;
        }
        if (retryAfterMs) {
            *retryAfterMs = polled.retryAfterMs();
        }
        if (shouldAbort && shouldAbort()) {
            if (error) {
                *error = QStringLiteral("已取消");
            }
            return false;
        }

        const auto retryLater = [&](const QString &reason) {
            ++consecutiveFailures;
            pollDelayMs = pollBackoffDelayMs(consecutiveFailures,
                                             polled.retryAfterMs());
            if (consecutiveFailures == 1 || consecutiveFailures % 5 == 0) {
                qWarning() << "ASR async task poll failed, retry in" << pollDelayMs
                           << "ms; task:" << taskId
                           << "attempt:" << consecutiveFailures << reason;
            }
        };

        if (!polled.networkOk) {
            retryLater(polled.error);
            continue;
        }
        if (polled.httpStatus == 429 || polled.httpStatus >= 500) {
            retryLater(errorMessage(polled));
            continue;
        }
        if (!polled.isHttpOk()) {
            if (error) {
                *error = QStringLiteral("ASR 识别失败：%1").arg(errorMessage(polled));
            }
            return false;
        }
        if (polled.json.isEmpty()) {
            retryLater(QStringLiteral("响应不是有效 JSON"));
            continue;
        }

        consecutiveFailures = 0;
        pollDelayMs = nextPollIntervalMs();

        const QString status =
            polled.json.value(QStringLiteral("status")).toString().trimmed().toLower();
        if (status == QLatin1String("failed") || status == QLatin1String("expired")
            || status == QLatin1String("cancelled")
            || status == QLatin1String("canceled")) {
            if (taskTerminalFailure) {
                *taskTerminalFailure = true;
            }
            const QString message = errorMessage(polled);
            qWarning() << "ASR async task failed:" << taskId << status << message;
            if (error) {
                *error = QStringLiteral("ASR 识别失败（taskId=%1, status=%2）：%3")
                             .arg(taskId)
                             .arg(status)
                             .arg(message.isEmpty() ? QStringLiteral("识别任务失败。")
                                                    : message);
            }
            return false;
        }

        // 完成时网关直接返回与同步接口一致的 verbose_json 识别结果。
        if (polled.json.contains(QStringLiteral("segments"))
            || polled.json.contains(QStringLiteral("text"))) {
            const AsrTranscript result =
                AsrTranscript::fromOpenAiVerboseJson(polled.json);
            if (result.isEmpty() && !polled.json.contains(QStringLiteral("text"))) {
                if (error) {
                    *error = QStringLiteral("ASR 返回格式异常。");
                }
                return false;
            }
            *transcript = result;
            return true;
        }
        if (status == QLatin1String("succeeded")) {
            if (error) {
                *error = QStringLiteral("ASR 返回格式异常。");
            }
            return false;
        }
        // queued / processing：继续按间隔轮询。
    }
}
