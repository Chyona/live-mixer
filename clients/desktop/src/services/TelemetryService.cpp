#include "TelemetryService.h"

#include "BackendConnectivity.h"

#include "../core/AppConfig.h"
#include "../core/ClientIdentity.h"
#include "../core/CrashHandler.h"
#include "../core/Logger.h"
#include "../core/ServiceEndpoints.h"

#include <QCoreApplication>
#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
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
#include <QUdpSocket>
#include <QDebug>

#include <algorithm>
#include <atomic>

namespace {

constexpr int kHeartbeatIntervalMs = 6 * 60 * 60 * 1000;
constexpr int kHeartbeatRetryMs = 5 * 60 * 1000;
constexpr int kReportRetryMs = 60 * 1000;
constexpr int kStartupDelayMs = 1500;
constexpr int kReportTimeoutMs = 15000;
constexpr int kMaxPendingReports = 50;
constexpr int kMaxRejectedReports = 20;
constexpr int kMaxLogBytes = 60 * 1024;
constexpr int kMaxCrashDetailBytes = 32 * 1024;
constexpr int kDedupeWindowSecs = 10 * 60;
constexpr int kMaxRetryDelayMs = 24 * 60 * 60 * 1000;
constexpr int kMaxMemoryQueue = 20;
constexpr int kMaxDedupeEntries = 1000;

QString pendingDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("pending_reports"));
}

QString fallbackPendingDir()
{
    return QDir(QDir::tempPath()).filePath(QStringLiteral("LiveMixStudio/pending_reports"));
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
    static const QStringList markers = {
        QStringLiteral("已取消"),
        QStringLiteral("请求已取消"),
        QStringLiteral("已中止请求"),
        QStringLiteral("Operation canceled"),
        QStringLiteral("Operation cancelled"),
    };
    for (const QString &marker : markers) {
        if (message.contains(marker, Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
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
    text.replace(QRegularExpression(QStringLiteral("(?i)(bearer\\s+)[A-Za-z0-9._-]{8,}")),
                 QStringLiteral("\\1***"));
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

// 读取最近一个日志文件的尾部，用于崩溃重启上报时附带崩溃前的日志。
QString recentLogFileTail(int maxBytes)
{
    const QString dir = Logger::logDirectory();
    if (dir.isEmpty()) {
        return QString();
    }
    const QFileInfoList files =
        QDir(dir).entryInfoList({QStringLiteral("*.log")}, QDir::Files, QDir::Time);
    if (files.isEmpty()) {
        return QString();
    }
    QFile file(files.first().absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    const qint64 size = file.size();
    const qint64 keep = qMin<qint64>(size, maxBytes);
    if (!file.seek(size - keep)) {
        return QString();
    }
    QByteArray data = file.read(keep);
    // 截断可能落在多字节字符中间，跳过开头若干续字节。
    int skip = 0;
    while (skip < data.size()
           && (static_cast<unsigned char>(data.at(skip)) & 0xC0) == 0x80) {
        ++skip;
    }
    if (skip > 0) {
        data = data.mid(skip);
    }
    return QString::fromUtf8(data);
}

QString crashFileMessage(const QString &content)
{
    QString signalName;
    QString signalNumber;
    QString kind;
    QString message;
    const QStringList lines = content.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (line.startsWith(QStringLiteral("signalName="))) {
            signalName = line.mid(11).trimmed();
        } else if (line.startsWith(QStringLiteral("signal="))) {
            signalNumber = line.mid(7).trimmed();
        } else if (line.startsWith(QStringLiteral("kind="))) {
            kind = line.mid(5).trimmed();
        } else if (line.startsWith(QStringLiteral("message="))) {
            message = line.mid(8).trimmed();
        }
    }
    if (kind == QLatin1String("signal")) {
        return QStringLiteral("应用崩溃退出（%1）")
            .arg(signalName.isEmpty() ? QStringLiteral("信号 %1").arg(signalNumber)
                                      : signalName);
    }
    if (kind == QLatin1String("terminate")) {
        return QStringLiteral("应用异常终止（未捕获异常）");
    }
    if (kind == QLatin1String("exception")) {
        return QStringLiteral("应用异常退出（系统异常）");
    }
    if (kind == QLatin1String("fatal")) {
        return QStringLiteral("应用致命错误退出：%1")
            .arg(message.isEmpty() ? QStringLiteral("未知致命错误") : message);
    }
    if (kind == QLatin1String("update_helper")) {
        QString exitCode;
        for (const QString &line : lines) {
            if (line.startsWith(QStringLiteral("exitCode="))) {
                exitCode = line.mid(9).trimmed();
                break;
            }
        }
        return exitCode.isEmpty()
            ? QStringLiteral("自动更新安装失败")
            : QStringLiteral("自动更新安装失败（安装脚本退出码 %1）").arg(exitCode);
    }
    return QStringLiteral("应用异常退出");
}

// 配置快照：设置页/启动时在主线程更新，上报线程只读快照，避免跨线程读取 ConfigStore。
struct ConfigSnapshot
{
    bool enabled = true;
    QString apiKey;
    QString apiUrl;
};

QMutex g_configMutex;
ConfigSnapshot g_config;

ConfigSnapshot snapshotConfig()
{
    QMutexLocker locker(&g_configMutex);
    return g_config;
}

void setConfigSnapshot(const AppConfig &config)
{
    QMutexLocker locker(&g_configMutex);
    g_config.enabled = config.general.errorReporting;
    g_config.apiKey = config.service.apiKey.trimmed();
    g_config.apiUrl = config.service.apiUrl.trimmed();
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
        if (configStore) {
            setConfigSnapshot(configStore->config());
        }
        if (m_started) {
            // 重复调用只刷新配置；服务已在运行时不重建网络与定时器。
            return;
        }
        m_started = true;
        m_running.store(true);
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
        consumeCrashReports();
        QTimer::singleShot(kStartupDelayMs, this, [this] {
            if (!m_running.load() || !BackendConnectivity::instance().isOnline()
                || m_initialActionsSent) {
                return;
            }
            m_initialActionsSent = true;
            sendHeartbeat();
            flushPending();
        });
        m_heartbeatTimer->start();
    }

    void notifyConfigChanged()
    {
        if (m_running.load()) {
            scheduleFlush();
        }
    }

    void stop()
    {
        if (!m_started) {
            return;
        }
        m_started = false;
        m_running.store(false);
        if (m_heartbeatTimer) {
            m_heartbeatTimer->stop();
        }
        if (m_heartbeatRetryTimer) {
            m_heartbeatRetryTimer->stop();
        }
        if (m_retryTimer) {
            m_retryTimer->stop();
        }
        // 退出前把内存中尚未落盘的上报同步写入待发目录，保证下次启动补发。
        QList<QByteArray> unsaved;
        {
            QMutexLocker locker(&m_stateMutex);
            unsaved.swap(m_unsavedPayloads);
        }
        for (const QByteArray &bytes : unsaved) {
            savePayloadToDisk(bytes);
        }
    }

    // 任意线程可调用的统一上报入口。只做内存/本地文件操作，不接触 QNetwork。
    void submit(const QString &category, const QString &module,
                const QString &taskId, const QString &step,
                const QString &message, const QString &detail, bool force,
                bool cancelled, bool dedupe, int logLimitBytes = kMaxLogBytes)
    {
        if (cancelled) {
            return;
        }
        const ConfigSnapshot config = snapshotConfig();
        if (!force && !config.enabled) {
            return;
        }

        const QString trimmedMessage =
            message.trimmed().isEmpty() ? QStringLiteral("未知错误") : message.trimmed();
        if (!force && isCancelledMessage(trimmedMessage)) {
            return;
        }

        const QString detailText = detail.trimmed();
        const QDateTime now = QDateTime::currentDateTimeUtc();
        // 签名加入 detail 摘要：同一提示语但根因不同（如不同 HTTP 响应/文件/阶段）
        // 不再被去重误合并；taskId/step 也会区分不同任务。
        // 降级事件的 detail 含进度/耗时等易变字段，去重只看任务+阶段+消息，
        // 避免轮询失败等重复告警刷屏；普通失败仍纳入 detail 摘要区分不同根因。
        const QByteArray detailHash =
            category == QLatin1String("task_degraded")
                ? QByteArray()
                : QCryptographicHash::hash(detailText.toUtf8(),
                                           QCryptographicHash::Sha1)
                      .toHex()
                      .left(12);
        const QString signature = category + QLatin1Char('|') + module + QLatin1Char('|')
            + taskId + QLatin1Char('|') + step + QLatin1Char('|') + trimmedMessage
            + QLatin1Char('|') + QString::fromLatin1(detailHash);
        if (dedupe && !force) {
            QMutexLocker locker(&m_stateMutex);
            const qint64 nowSecs = now.toSecsSinceEpoch();
            const auto it = m_recentSignatures.constFind(signature);
            if (it != m_recentSignatures.constEnd()
                && nowSecs - it.value() < kDedupeWindowSecs) {
                return;
            }
            m_recentSignatures.insert(signature, nowSecs);
            if (m_recentSignatures.size() > kMaxDedupeEntries) {
                // 清理过期的去重记录，保留当前条目。
                for (auto iter = m_recentSignatures.begin();
                     iter != m_recentSignatures.end();) {
                    if (nowSecs - iter.value() >= kDedupeWindowSecs) {
                        iter = m_recentSignatures.erase(iter);
                    } else {
                        ++iter;
                    }
                }
            }
        }

        const ClientInfo::OsInfo os = ClientInfo::collect();
        const QString apiKey = config.apiKey;
        QString log;
        if (!detailText.isEmpty()) {
            log = QStringLiteral("[report detail] %1\n").arg(detailText);
        }
        const int logLimit = std::clamp(logLimitBytes, 0, kMaxLogBytes);
        const int detailBytes = log.toUtf8().size();
        const int logBudget = std::max(0, logLimit - detailBytes);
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
            if (rawLog.size() > logLimit) {
                rawLog = rawLog.left(utf8PrefixLength(rawLog, logLimit));
            }
            const QByteArray compressed = qCompress(rawLog, 6);
            payload.insert(QStringLiteral("logCompressed"),
                           QString::fromLatin1(compressed.toBase64()));
        }
        payload.insert(QStringLiteral("occurredAt"), now.toString(Qt::ISODateWithMs));
        if (force) {
            // 内部标记，发送前剥离；用于设置关闭自动上报时仍补发用户主动提交的反馈。
            payload.insert(QStringLiteral("__force"), true);
        }

        const QByteArray bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
        const bool saved = savePayloadToDisk(bytes);
        if (!saved) {
            QMutexLocker locker(&m_stateMutex);
            if (m_unsavedPayloads.size() < kMaxMemoryQueue) {
                m_unsavedPayloads.append(bytes);
            }
        }
        if (m_running.load()) {
            scheduleFlush();
        }
    }

private:
    // 主线程调用：唤醒队列发送。
    void scheduleFlush()
    {
        if (!m_running.load()) {
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this] {
                if (!m_running.load()) {
                    return;
                }
                flushUnsavedPayloads();
                QTimer::singleShot(0, this, [this] { flushPending(); });
            },
            Qt::QueuedConnection);
    }

    // 将指定内容原子写入待发目录；主目录失败时退到临时目录，并记录警告。
    bool savePayloadToDisk(const QByteArray &bytes)
    {
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
        if (!document.isObject()) {
            return false;
        }
        const QString reportId =
            document.object().value(QStringLiteral("reportId")).toString();
        const QString fileName = (reportId.isEmpty()
                                      ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                                      : reportId)
            + QStringLiteral(".json");

        auto writeToDir = [&](const QString &dirPath) -> bool {
            if (!QDir().mkpath(dirPath)) {
                return false;
            }
            QSaveFile file(QDir(dirPath).filePath(fileName));
            if (!file.open(QIODevice::WriteOnly)) {
                return false;
            }
            if (file.write(bytes) != bytes.size()) {
                file.cancelWriting();
                return false;
            }
            return file.commit();
        };

        prunePendingDir(pendingDir());
        if (writeToDir(pendingDir())) {
            return true;
        }
        qWarning() << "Telemetry report could not be saved to" << pendingDir()
                   << "; trying fallback directory";
        if (writeToDir(fallbackPendingDir())) {
            return true;
        }
        qWarning() << "Telemetry report could not be saved to fallback directory either";
        return false;
    }

    void flushUnsavedPayloads()
    {
        QList<QByteArray> pending;
        {
            QMutexLocker locker(&m_stateMutex);
            pending.swap(m_unsavedPayloads);
        }
        for (const QByteArray &bytes : pending) {
            if (!savePayloadToDisk(bytes)) {
                QMutexLocker locker(&m_stateMutex);
                if (m_unsavedPayloads.size() < kMaxMemoryQueue) {
                    m_unsavedPayloads.append(bytes);
                }
                break;
            }
        }
    }

    void sendHeartbeat()
    {
        if (!m_network || !m_running.load()) {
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
            if (!m_network || !m_running.load()
                || !BackendConnectivity::instance().isOnline()) {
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
        if (!m_network || !m_running.load()) {
            return;
        }
        if (!BackendConnectivity::instance().isOnline()) {
            return;
        }
        const ClientInfo::OsInfo os = ClientInfo::collect();
        const ConfigSnapshot config = snapshotConfig();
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
        payload.insert(QStringLiteral("apiKey"), config.apiKey);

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

    void prunePendingDir(const QString &dir)
    {
        QMutexLocker locker(&m_dirMutex);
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
        if (!m_network || !m_running.load()) {
            return;
        }
        if (!BackendConnectivity::instance().isOnline()) {
            return;
        }
        flushUnsavedPayloads();
        QStringList dirs;
        dirs.append(pendingDir());
        if (fallbackPendingDir() != pendingDir()) {
            dirs.append(fallbackPendingDir());
        }
        int sent = 0;
        for (const QString &dirPath : dirs) {
            QDir pending(dirPath);
            if (!pending.exists()) {
                continue;
            }
            const QFileInfoList files =
                pending.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Time);
            for (const QFileInfo &info : files) {
                if (sent >= 20) {
                    return;
                }
                if (postPendingFile(info.absoluteFilePath())) {
                    ++sent;
                }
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
        if (!m_network || !m_running.load() || m_inFlight.contains(path)) {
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
        QJsonParseError parseError;
        QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (!document.isObject()) {
            qWarning() << "Telemetry pending report is corrupt, discarding:" << path
                       << parseError.errorString();
            QFile::remove(path);
            return false;
        }
        QJsonObject payload = document.object();
        const bool force = payload.value(QStringLiteral("__force")).toBool(false);
        payload.remove(QStringLiteral("__force"));
        const ConfigSnapshot config = snapshotConfig();
        if (!force && !config.enabled) {
            // 用户在排队后关闭了自动上报：保留文件但不发送，重新开启后补发。
            return false;
        }
        const QByteArray postBody = QJsonDocument(payload).toJson(QJsonDocument::Compact);

        m_inFlight.insert(path);
        const QUrl url = ServiceEndpoints::backendApiUrl(
            QStringLiteral("/openapi/webui/v1/client-reports"));
        QNetworkReply *reply = m_network->post(jsonRequest(url), postBody);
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

    // 下次启动时把崩溃记录转换为正式上报（附带崩溃前日志文件尾部与当前日志）。
    void consumeCrashReports()
    {
        const QString dir = CrashHandler::crashDirectory();
        if (dir.isEmpty()) {
            return;
        }
        QDir crashDir(dir);
        if (!crashDir.exists()) {
            return;
        }
        const QFileInfoList files = crashDir.entryInfoList(
            {QStringLiteral("crash-*.txt")}, QDir::Files, QDir::Time);
        if (files.isEmpty()) {
            return;
        }
        const ConfigSnapshot config = snapshotConfig();
        for (const QFileInfo &info : files) {
            QFile file(info.absoluteFilePath());
            QString content;
            if (file.open(QIODevice::ReadOnly)) {
                const QByteArray raw = file.read(kMaxCrashDetailBytes);
                content = QString::fromUtf8(raw);
                file.close();
            }
            QFile::remove(info.absoluteFilePath());
            if (!config.enabled) {
                continue;
            }
            const QString message = crashFileMessage(content);
            QString detail = content;
            if (!content.contains(QStringLiteral("log:"))) {
                const QString logTail = recentLogFileTail(kMaxCrashDetailBytes);
                if (!logTail.trimmed().isEmpty()) {
                    detail += QStringLiteral("\n[last log tail]\n") + logTail;
                }
            }
            const bool updateHelper = content.contains(QStringLiteral("kind=update_helper"));
            submit(updateHelper ? QStringLiteral("update_failed") : QStringLiteral("crash"),
                   updateHelper ? QStringLiteral("update") : QStringLiteral("app"),
                   QString(), updateHelper ? QStringLiteral("install_helper")
                                           : QStringLiteral("crash"),
                   message, detail, false, false, false);
        }
    }

    QNetworkAccessManager *m_network = nullptr;
    QTimer *m_heartbeatTimer = nullptr;
    QTimer *m_heartbeatRetryTimer = nullptr;
    QTimer *m_retryTimer = nullptr;
    QSet<QString> m_inFlight;
    bool m_initialActionsSent = false;
    bool m_started = false;
    std::atomic<bool> m_running{false};

    QMutex m_stateMutex;
    QHash<QString, qint64> m_recentSignatures;
    QList<QByteArray> m_unsavedPayloads;
    QMutex m_dirMutex;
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

void updateConfig(const AppConfig &config)
{
    setConfigSnapshot(config);
    service()->notifyConfigChanged();
}

void stop()
{
    service()->stop();
}

void reportTaskFailure(const QString &module, const QString &message,
                       const QString &taskId, const QString &step,
                       const QString &detail, bool cancelled)
{
    service()->submit(QStringLiteral("task_failed"), module, taskId, step, message,
                      detail, false, cancelled, true);
}

void reportRuntimeError(const QString &module, const QString &message,
                        const QString &detail, const QString &taskId,
                        const QString &step, bool cancelled)
{
    service()->submit(QStringLiteral("runtime_error"), module, taskId, step, message,
                      detail, false, cancelled, true);
}

void reportDegraded(const QString &module, const QString &message,
                    const QString &detail, const QString &taskId,
                    const QString &step)
{
    service()->submit(QStringLiteral("task_degraded"), module, taskId, step, message,
                      detail, false, false, true, 8 * 1024);
}

void reportUpdateFailure(const QString &message, const QString &detail)
{
    service()->submit(QStringLiteral("update_failed"), QStringLiteral("update"),
                      QString(), QString(), message, detail, false, false, true);
}

void reportManual(const QString &message, const QString &detail)
{
    service()->submit(QStringLiteral("manual"), QStringLiteral("app"), QString(),
                      QString(), message, detail, true, false, true);
}

} // namespace Telemetry
