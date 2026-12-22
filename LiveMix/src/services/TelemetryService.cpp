#include "TelemetryService.h"

#include "BackendConnectivity.h"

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
#include <QHostAddress>
#include <QHostInfo>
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
#include <QUdpSocket>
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
constexpr int kMaxRejectedReports = 20;
constexpr int kMaxLogBytes = 60 * 1024;
constexpr int kDedupeWindowSecs = 10 * 60;
constexpr int kMaxRetryDelayMs = 24 * 60 * 60 * 1000;

QString pendingDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("pending_reports"));
}

QString rejectedDir()
{
    return QDir(pendingDir()).filePath(QStringLiteral("rejected"));
}

// 上报用的版本号统一带 v 前缀，与服务端版本记录（如 v2.1.9）保持一致。
QString reportingAppVersion()
{
    QString version = QCoreApplication::applicationVersion().trimmed();
    if (!version.isEmpty() && !version.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        version.prepend(QLatin1Char('v'));
    }
    return version;
}

// 返回不超过 maxBytes 的 UTF-8 前缀长度，保证不截断多字节字符。
int utf8PrefixLength(const QByteArray &data, int maxBytes)
{
    if (data.size() <= maxBytes) {
        return data.size();
    }
    int cut = std::max(0, maxBytes);
    while (cut > 0 && (static_cast<unsigned char>(data.at(cut)) & 0xC0) == 0x80) {
        --cut;
    }
    return cut;
}

int retryAfterDelayMs(const QByteArray &headerValue)
{
    bool ok = false;
    const qlonglong seconds = headerValue.trimmed().toLongLong(&ok);
    if (!ok || seconds <= 0) {
        return kReportRetryMs;
    }
    return static_cast<int>(std::clamp<qlonglong>(seconds * 1000, 1000, kMaxRetryDelayMs));
}

// 将被服务端永久拒绝（400/413）的上报移到 rejected 目录保留，避免直接丢弃日志。
QString quarantinePendingFile(const QString &path)
{
    const QString dir = rejectedDir();
    if (!QDir().mkpath(dir)) {
        return QString();
    }
    const QString target = QDir(dir).filePath(QFileInfo(path).fileName());
    QFile::remove(target);
    if (!QFile::rename(path, target)) {
        if (!QFile::copy(path, target)) {
            return QString();
        }
        QFile::remove(path);
    }
    QFileInfoList files =
        QDir(dir).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::NoSort);
    std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) {
        const QDateTime ma = a.lastModified();
        const QDateTime mb = b.lastModified();
        if (ma != mb) {
            return ma > mb;
        }
        return a.fileName() > b.fileName();
    });
    for (int i = kMaxRejectedReports; i < files.size(); ++i) {
        QFile::remove(files.at(i).absoluteFilePath());
    }
    return target;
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

// 返回本机与服务器通信时使用的本地 IP：UDP connectToHost 不会发送数据包，
// 只让操作系统按路由表选出访问该服务器地址时使用的源地址。
QString localAddressForPeer(const QHostAddress &peer, quint16 port)
{
    if (peer.isNull()) {
        return QString();
    }
    const bool ipv4Peer = peer.protocol() == QAbstractSocket::IPv4Protocol;
    QUdpSocket socket;
    if (!socket.bind(ipv4Peer ? QHostAddress::AnyIPv4 : QHostAddress::AnyIPv6, 0)) {
        return QString();
    }
    socket.connectToHost(peer, port);
    if (socket.state() != QAbstractSocket::ConnectedState && !socket.waitForConnected(1000)) {
        return QString();
    }
    const QHostAddress local = socket.localAddress();
    if (local.isNull()) {
        return QString();
    }
    bool isIpv4 = false;
    const quint32 ipv4 = local.toIPv4Address(&isIpv4);
    if (isIpv4) {
        const QHostAddress address(ipv4);
        if (address == QHostAddress::AnyIPv4) {
            return QString();
        }
        return address.toString();
    }
    if (local == QHostAddress::AnyIPv6) {
        return QString();
    }
    QString text = local.toString();
    // 去掉链路本地 IPv6 的接口 scope（如 %en0），保证服务端可解析。
    const qsizetype scopeIndex = text.indexOf(QLatin1Char('%'));
    if (scopeIndex >= 0) {
        text.truncate(scopeIndex);
    }
    return text;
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
        m_initialActionsSent = false;

        if (!m_network) {
            m_network = new QNetworkAccessManager(this);
            connect(&BackendConnectivity::instance(), &BackendConnectivity::wentOnline, this,
                    [this] {
                        // 网络恢复：补发一次心跳并刷新积压的上报队列。
                        m_initialActionsSent = true;
                        sendHeartbeat();
                        flushPending();
                    });
            connect(&BackendConnectivity::instance(), &BackendConnectivity::wentOffline, this,
                    [this] {
                        // 断网后暂停所有重试计时器，直到网络恢复。
                        if (m_heartbeatRetryTimer) {
                            m_heartbeatRetryTimer->stop();
                        }
                        if (m_retryTimer) {
                            m_retryTimer->stop();
                        }
                    });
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

        BackendConnectivity::instance().start();
        QTimer::singleShot(kStartupDelayMs, this, [this] {
            if (!BackendConnectivity::instance().isOnline() || m_initialActionsSent) {
                return;
            }
            m_initialActionsSent = true;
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
        const QString detailText = detail.trimmed();
        QString log;
        if (!detailText.isEmpty()) {
            log = QStringLiteral("[report detail] %1\n").arg(detailText);
        }
        const int detailBytes = log.toUtf8().size();
        const int logBudget = std::max(0, kMaxLogBytes - detailBytes);
        if (logBudget > 0) {
            log += Logger::recentLog(logBudget);
        }
        log = redactText(log, apiKey);

        QJsonObject payload;
        payload.insert(QStringLiteral("reportId"),
                       QUuid::createUuid().toString(QUuid::WithoutBraces));
        payload.insert(QStringLiteral("fingerprint"), ClientIdentity::fingerprint());
        payload.insert(QStringLiteral("platform"), os.platform);
        payload.insert(QStringLiteral("appVersion"), reportingAppVersion());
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
            // 按 UTF-8 字节截断到 kMaxLogBytes（服务端上限 64KB），避免因编码差异超限被 400 拒绝。
            QByteArray rawLog = log.toUtf8();
            if (rawLog.size() > kMaxLogBytes) {
                rawLog = rawLog.left(utf8PrefixLength(rawLog, kMaxLogBytes));
            }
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
        if (!BackendConnectivity::instance().isOnline()) {
            // 断网或服务端不可用时不发送心跳，等待网络恢复后由 wentOnline 触发。
            return;
        }
        const QUrl url = ServiceEndpoints::backendApiUrl(
            QStringLiteral("/openapi/webui/v1/clients/heartbeat"));
        const QString host = url.host();
        if (host.isEmpty()) {
            postHeartbeat(url, QString());
            return;
        }
        const quint16 port =
            static_cast<quint16>(url.port(url.scheme() == QLatin1String("http") ? 80 : 443));
        // 纯 IP 直接用路由探测，避免 QHostInfo 对 IP 字面量做反向解析。
        QHostAddress literalHost;
        if (literalHost.setAddress(host)) {
            postHeartbeat(url, localAddressForPeer(literalHost, port));
            return;
        }
        // 先解析服务器地址，再按路由选出本机与服务器通信使用的 IP。
        QHostInfo::lookupHost(host, this, [this, url, port](const QHostInfo &info) {
            if (!m_network || !m_config || !BackendConnectivity::instance().isOnline()) {
                return;
            }
            QString reportedIp;
            const QList<QHostAddress> addresses = info.addresses();
            // 优先 IPv4（服务端大多只监听 IPv4）；不可用时再尝试 IPv6。
            for (const QHostAddress &address : addresses) {
                if (address.protocol() == QAbstractSocket::IPv4Protocol) {
                    reportedIp = localAddressForPeer(address, port);
                    if (!reportedIp.isEmpty()) {
                        break;
                    }
                }
            }
            if (reportedIp.isEmpty()) {
                for (const QHostAddress &address : addresses) {
                    if (address.protocol() == QAbstractSocket::IPv6Protocol) {
                        reportedIp = localAddressForPeer(address, port);
                        if (!reportedIp.isEmpty()) {
                            break;
                        }
                    }
                }
            }
            postHeartbeat(url, reportedIp);
        });
    }

    void postHeartbeat(const QUrl &url, const QString &reportedIp)
    {
        if (!m_network || !m_config) {
            return;
        }
        if (!BackendConnectivity::instance().isOnline()) {
            return;
        }
        const ClientInfo::OsInfo os = ClientInfo::collect();
        QJsonObject payload;
        payload.insert(QStringLiteral("fingerprint"), ClientIdentity::fingerprint());
        payload.insert(QStringLiteral("platform"), os.platform);
        payload.insert(QStringLiteral("appVersion"), reportingAppVersion());
        payload.insert(QStringLiteral("osName"), os.osName);
        payload.insert(QStringLiteral("osVersion"), os.osVersion);
        payload.insert(QStringLiteral("osArch"), os.osArch);
        // 本机与服务器通信使用的 IP；无法确定时显式上报空字符串。
        payload.insert(QStringLiteral("clientReportedIp"), reportedIp);
        // 每次心跳携带当前配置的 API Key；未配置时显式上报空字符串。
        payload.insert(QStringLiteral("apiKey"),
                       m_config ? m_config->config().service.apiKey.trimmed() : QString());

        QNetworkReply *reply = m_network->post(
            jsonRequest(url), QJsonDocument(payload).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, this, [this, reply] {
            const int status =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = reply->error() == QNetworkReply::NoError && status >= 200
                && status < 300;
            if (ok) {
                BackendConnectivity::instance().reportReachable();
            } else if (BackendConnectivity::isUnreachableReply(reply)) {
                qDebug() << "Telemetry heartbeat failed, backend unreachable:" << reply->errorString()
                         << status;
                BackendConnectivity::instance().reportUnreachable();
            } else {
                // 服务器可达但返回异常：保持在线并按原间隔重试。
                qDebug() << "Telemetry heartbeat failed:" << reply->errorString() << status;
                BackendConnectivity::instance().reportReachable();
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
        // 断网或服务端不可用时只写入本地队列，不发送；恢复联网后再统一补发。
        if (BackendConnectivity::instance().isOnline()) {
            postPendingFile(path);
        }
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
        if (!BackendConnectivity::instance().isOnline()) {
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

    void scheduleRetry(int delayMs)
    {
        if (!m_retryTimer) {
            return;
        }
        delayMs = std::clamp(delayMs, 1000, kMaxRetryDelayMs);
        if (m_retryTimer->isActive()) {
            const int remaining = m_retryTimer->remainingTime();
            if (remaining >= 0 && remaining >= delayMs) {
                return;
            }
        }
        m_retryTimer->start(delayMs);
    }

    bool postPendingFile(const QString &path)
    {
        if (!m_network || m_inFlight.contains(path)) {
            return false;
        }
        if (!BackendConnectivity::instance().isOnline()) {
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
            if (ok) {
                QFile::remove(path);
                BackendConnectivity::instance().reportReachable();
            } else if (status == 400 || status == 413) {
                // 400/413 说明内容永久无效，不重试，但保留文件避免无提示丢失日志。
                BackendConnectivity::instance().reportReachable();
                const QString savedPath = quarantinePendingFile(path);
                if (savedPath.isEmpty()) {
                    qWarning() << "Telemetry report rejected but file not moved:" << status
                               << reply->errorString() << path;
                } else {
                    qWarning() << "Telemetry report rejected, preserved at" << savedPath << status
                               << reply->errorString();
                }
            } else if (status == 429) {
                // 按服务端 Retry-After 退避，避免配额耗尽时每分钟重试。
                BackendConnectivity::instance().reportReachable();
                const int delayMs = retryAfterDelayMs(reply->rawHeader("Retry-After"));
                qWarning() << "Telemetry report rate limited, retry in" << delayMs << "ms";
                scheduleRetry(delayMs);
            } else if (BackendConnectivity::isUnreachableReply(reply)) {
                // 断网或服务端不可用：暂停重试，等待网络恢复后由 wentOnline 统一补发。
                qDebug() << "Telemetry report paused, backend unreachable:" << reply->errorString()
                         << status;
                BackendConnectivity::instance().reportUnreachable();
            } else {
                BackendConnectivity::instance().reportReachable();
                qDebug() << "Telemetry report failed, will retry later:" << reply->errorString()
                         << status;
                scheduleRetry(kReportRetryMs);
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
    bool m_initialActionsSent = false;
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
