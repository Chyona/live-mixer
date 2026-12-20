#include "TelemetryService.h"

#include "../core/AppConfig.h"
#include "../core/ClientIdentity.h"
#include "../core/Logger.h"
#include "../core/ServiceEndpoints.h"

#include <QCoreApplication>
#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QUrl>
#include <QDebug>

#include <algorithm>

namespace {

constexpr int kHeartbeatIntervalMs = 6 * 60 * 60 * 1000;
constexpr int kHeartbeatRetryMs = 5 * 60 * 1000;
constexpr int kReportRetryMs = 60 * 1000;
constexpr int kStartupDelayMs = 1500;
constexpr int kReportTimeoutMs = 15000;
constexpr int kMaxPendingReports = 50;
constexpr int kMaxLogBytes = 60 * 1024;
constexpr int kDedupeWindowSecs = 10 * 60;

QString pendingDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("pending_reports"));
}

bool isCancelledMessage(const QString &message)
{
    return message.contains(QStringLiteral("已取消"));
}

QString redactText(QString text, const QString &apiKey)
{
    if (!apiKey.isEmpty()) {
        text.replace(apiKey, QStringLiteral("***"));
    }
    text.replace(QRegularExpression(QStringLiteral("(?i)(authorization\\s*[:=]\\s*)\\S+")),
                 QStringLiteral("\\1***"));
    text.replace(QRegularExpression(QStringLiteral("sk-[A-Za-z0-9_-]{8,}")),
                 QStringLiteral("sk-***"));
    return text;
}

QNetworkRequest jsonRequest(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiveMixStudio/%1")
                          .arg(QCoreApplication::applicationVersion()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(kReportTimeoutMs);
    return request;
}

class TelemetryService : public QObject
{
public:
    explicit TelemetryService(QObject *parent = nullptr)
        : QObject(parent)
    {
    }

    ~TelemetryService() override { stop(); }

    void start(ConfigStore *configStore)
    {
        m_config = configStore;

        if (!m_network) {
            m_network = new QNetworkAccessManager(this);
        }
        if (!m_heartbeatTimer) {
            m_heartbeatTimer = new QTimer(this);
            m_heartbeatTimer->setInterval(kHeartbeatIntervalMs);
            connect(m_heartbeatTimer, &QTimer::timeout, this, [this] {
                sendHeartbeat();
                flushPending();
            });
        }
        if (!m_heartbeatRetryTimer) {
            m_heartbeatRetryTimer = new QTimer(this);
            m_heartbeatRetryTimer->setSingleShot(true);
            m_heartbeatRetryTimer->setInterval(kHeartbeatRetryMs);
            connect(m_heartbeatRetryTimer, &QTimer::timeout, this, [this] {
                sendHeartbeat();
            });
        }
        if (!m_retryTimer) {
            m_retryTimer = new QTimer(this);
            m_retryTimer->setSingleShot(true);
            m_retryTimer->setInterval(kReportRetryMs);
            connect(m_retryTimer, &QTimer::timeout, this, [this] { flushPending(); });
        }

        QTimer::singleShot(kStartupDelayMs, this, [this] {
            sendHeartbeat();
            flushPending();
        });
        m_heartbeatTimer->start();
    }

    void stop()
    {
        if (m_heartbeatTimer) {
            m_heartbeatTimer->stop();
        }
        if (m_heartbeatRetryTimer) {
            m_heartbeatRetryTimer->stop();
        }
        if (m_retryTimer) {
            m_retryTimer->stop();
        }
        m_config = nullptr;
    }

    void report(const QString &category, const QString &module, const QString &taskId,
                const QString &step, const QString &message, const QString &detail,
                bool force)
    {
        if (!m_network) {
            return;
        }
        if (!force && (!m_config || !m_config->config().general.errorReporting)) {
            return;
        }
        if (!force && isCancelledMessage(message)) {
            return;
        }

        const QString trimmedMessage =
            message.trimmed().isEmpty() ? QStringLiteral("未知错误") : message.trimmed();
        // 签名包含任务标识：同一任务重复报同一错误时去重，不同任务失败分别上报。
        const QString signature = category + QLatin1Char('|') + module + QLatin1Char('|')
            + taskId + QLatin1Char('|') + step + QLatin1Char('|') + trimmedMessage;
        // 使用 UTC 时间（RFC3339 带 Z 后缀），避免本地时间缺少时区偏移被服务端拒绝。
        const QDateTime now = QDateTime::currentDateTimeUtc();
        if (!force) {
            const auto it = m_recentSignatures.constFind(signature);
            if (it != m_recentSignatures.constEnd()
                && it.value().secsTo(now) < kDedupeWindowSecs) {
                return;
            }
        }
        m_recentSignatures.insert(signature, now);
        if (m_recentSignatures.size() > 200) {
            m_recentSignatures.clear();
            m_recentSignatures.insert(signature, now);
        }

        const ClientInfo::OsInfo os = ClientInfo::collect();
        const QString apiKey =
            m_config ? m_config->config().service.apiKey.trimmed() : QString();
        QString log = Logger::recentLog(kMaxLogBytes);
        if (!detail.trimmed().isEmpty()) {
            log = QStringLiteral("[report detail] %1\n%2").arg(detail.trimmed(), log);
        }
        log = redactText(log, apiKey);

        QJsonObject payload;
        payload.insert(QStringLiteral("reportId"),
                       QUuid::createUuid().toString(QUuid::WithoutBraces));
        payload.insert(QStringLiteral("fingerprint"), ClientIdentity::fingerprint());
        payload.insert(QStringLiteral("platform"), os.platform);
        payload.insert(QStringLiteral("appVersion"), QCoreApplication::applicationVersion());
        payload.insert(QStringLiteral("osName"), os.osName);
        payload.insert(QStringLiteral("osVersion"), os.osVersion);
        payload.insert(QStringLiteral("osArch"), os.osArch);
        payload.insert(QStringLiteral("category"), category);
        payload.insert(QStringLiteral("module"), module);
        payload.insert(QStringLiteral("taskId"), taskId);
        payload.insert(QStringLiteral("step"), step);
        payload.insert(QStringLiteral("message"), redactText(trimmedMessage, apiKey));
        if (!log.trimmed().isEmpty()) {
            // 日志压缩后再以 Base64 放进 JSON，服务端解压后上传对象存储，数据库只保存 URL。
            const QByteArray rawLog = log.toUtf8();
            const QByteArray compressed = qCompress(rawLog, 6);
            payload.insert(QStringLiteral("logCompressed"),
                           QString::fromLatin1(compressed.toBase64()));
        }
        payload.insert(QStringLiteral("occurredAt"), now.toString(Qt::ISODateWithMs));

        enqueueAndSend(payload);
    }

private:
    void sendHeartbeat()
    {
        if (!m_network || !m_config) {
            return;
        }
        const ClientInfo::OsInfo os = ClientInfo::collect();
        QJsonObject payload;
        payload.insert(QStringLiteral("fingerprint"), ClientIdentity::fingerprint());
        payload.insert(QStringLiteral("platform"), os.platform);
        payload.insert(QStringLiteral("appVersion"), QCoreApplication::applicationVersion());
        payload.insert(QStringLiteral("osName"), os.osName);
        payload.insert(QStringLiteral("osVersion"), os.osVersion);
        payload.insert(QStringLiteral("osArch"), os.osArch);
        // 每次心跳携带当前配置的 API Key；未配置时显式上报空字符串。
        payload.insert(QStringLiteral("apiKey"),
                       m_config ? m_config->config().service.apiKey.trimmed() : QString());

        const QUrl url = ServiceEndpoints::backendApiUrl(
            QStringLiteral("/openapi/webui/v1/clients/heartbeat"));
        QNetworkReply *reply = m_network->post(
            jsonRequest(url), QJsonDocument(payload).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, this, [this, reply] {
            const int status =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = reply->error() == QNetworkReply::NoError && status >= 200
                && status < 300;
            if (!ok) {
                qDebug() << "Telemetry heartbeat failed:" << reply->errorString() << status;
                if (m_heartbeatRetryTimer && !m_heartbeatRetryTimer->isActive()) {
                    m_heartbeatRetryTimer->start();
                }
            }
            reply->deleteLater();
        });
    }

    void enqueueFile(const QJsonObject &payload, const QString &filePath)
    {
        const QFileInfo info(filePath);
        QDir().mkpath(info.absolutePath());
        QSaveFile file(filePath);
        if (!file.open(QIODevice::WriteOnly)) {
            return;
        }
        file.write(QJsonDocument(payload).toJson(QJsonDocument::Compact));
        file.commit();
    }

    void enqueueAndSend(const QJsonObject &payload)
    {
        const QString reportId = payload.value(QStringLiteral("reportId")).toString();
        const QString dir = pendingDir();
        prunePendingDir(dir);
        const QString path = QDir(dir).filePath(reportId + QStringLiteral(".json"));
        enqueueFile(payload, path);
        postPendingFile(path);
    }

    void prunePendingDir(const QString &dir)
    {
        QDir pending(dir);
        if (!pending.exists()) {
            return;
        }
        const QFileInfoList files =
            pending.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Time);
        for (int i = kMaxPendingReports - 1; i < files.size(); ++i) {
            QFile::remove(files.at(i).absoluteFilePath());
        }
    }

    void flushPending()
    {
        if (!m_network || !m_config) {
            return;
        }
        QDir pending(pendingDir());
        if (!pending.exists()) {
            return;
        }
        const QFileInfoList files =
            pending.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Time);
        int sent = 0;
        for (const QFileInfo &info : files) {
            if (sent >= 20) {
                break;
            }
            if (postPendingFile(info.absoluteFilePath())) {
                ++sent;
            }
        }
    }

    bool postPendingFile(const QString &path)
    {
        if (!m_network || m_inFlight.contains(path)) {
            return false;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }
        const QByteArray body = file.readAll();
        file.close();
        const QJsonDocument document = QJsonDocument::fromJson(body);
        if (!document.isObject()) {
            QFile::remove(path);
            return false;
        }

        m_inFlight.insert(path);
        const QUrl url = ServiceEndpoints::backendApiUrl(
            QStringLiteral("/openapi/webui/v1/client-reports"));
        QNetworkReply *reply = m_network->post(jsonRequest(url), body);
        connect(reply, &QNetworkReply::finished, this, [this, reply, path] {
            const int status =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = reply->error() == QNetworkReply::NoError && status >= 200
                && status < 300;
            // 2xx 表示已接收；400/413 说明内容永久无效，删除避免无限重试。
            const bool drop = ok || status == 400 || status == 413;
            if (drop) {
                if (!ok) {
                    qWarning() << "Telemetry report rejected and dropped:" << status
                               << reply->errorString();
                }
                QFile::remove(path);
            } else {
                qDebug() << "Telemetry report failed, will retry later:" << reply->errorString()
                         << status;
                if (m_retryTimer && !m_retryTimer->isActive()) {
                    m_retryTimer->start();
                }
            }
            m_inFlight.remove(path);
            reply->deleteLater();
        });
        return true;
    }

    ConfigStore *m_config = nullptr;
    QNetworkAccessManager *m_network = nullptr;
    QTimer *m_heartbeatTimer = nullptr;
    QTimer *m_heartbeatRetryTimer = nullptr;
    QTimer *m_retryTimer = nullptr;
    QHash<QString, QDateTime> m_recentSignatures;
    QSet<QString> m_inFlight;
};

TelemetryService *service()
{
    static TelemetryService *instance = new TelemetryService();
    return instance;
}

} // namespace

namespace Telemetry {

void start(ConfigStore *configStore)
{
    service()->start(configStore);
}

void stop()
{
    service()->stop();
}

void reportTaskFailure(const QString &module, const QString &message,
                       const QString &taskId, const QString &step)
{
    service()->report(QStringLiteral("task_failed"), module, taskId, step, message,
                      QString(), false);
}

void reportUpdateFailure(const QString &message, const QString &detail)
{
    service()->report(QStringLiteral("update_failed"), QStringLiteral("update"), QString(),
                      QString(), message, detail, false);
}

void reportManual(const QString &message, const QString &detail)
{
    service()->report(QStringLiteral("manual"), QStringLiteral("app"), QString(), QString(),
                      message, detail, true);
}

} // namespace Telemetry
