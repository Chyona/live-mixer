// LiveMix 客户端遥测 / 心跳 / 崩溃上报 / 后端连通性可靠性测试（Qt Test）。
//
// 覆盖：自动上报开关与手动反馈、消息去重、脱敏与日志压缩边界、离线队列落盘与
// 恢复补发、400 隔离 / 429 退避 / 5xx 离线切换、待发队列上限与损坏文件清理、
// 心跳负载字段、崩溃记录消费与升级失败记录、BackendConnectivity 状态机。
// 所有请求只发往本地 mock-service-plane（MOCK_URL / LIVEMIX_BACKEND_URL）。

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QElapsedTimer>

#include "core/AppConfig.h"
#include "core/CrashHandler.h"
#include "core/Logger.h"
#include "core/ServiceEndpoints.h"
#include "services/BackendConnectivity.h"
#include "services/TelemetryService.h"

#include "TestIdentity.h"

namespace {


QString mockUrl()
{
    return qEnvironmentVariable("MOCK_URL").trimmed();
}

QString expectedPlatform()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#else
    return QSysInfo::productType().toLower();
#endif
}

struct AdminResponse
{
    int status = 0;
    QByteArray body;
    QJsonObject json;
};

AdminResponse adminCall(const QString &method, const QString &path,
                        const QJsonObject &payload = QJsonObject())
{
    AdminResponse result;
    const QString base = mockUrl();
    if (base.isEmpty()) {
        return result;
    }
    QNetworkAccessManager manager;
    QNetworkRequest request(QUrl(base + path));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    QNetworkReply *reply = nullptr;
    if (method == QLatin1String("GET")) {
        reply = manager.get(request);
    } else {
        const QByteArray body = payload.isEmpty()
            ? QByteArray("{}")
            : QJsonDocument(payload).toJson(QJsonDocument::Compact);
        reply = manager.post(request, body);
    }
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (reply->isRunning()) {
        loop.exec();
    }
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.body = reply->readAll();
    result.json = QJsonDocument::fromJson(result.body).object();
    reply->deleteLater();
    return result;
}

QJsonArray ledger()
{
    const AdminResponse response = adminCall(QStringLiteral("GET"),
                                             QStringLiteral("/__admin/requests"));
    return response.json.value(QStringLiteral("requests")).toArray();
}

QJsonArray ledgerForPath(const QString &path)
{
    QJsonArray filtered;
    for (const QJsonValue &value : ledger()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("path")).toString() == path) {
            filtered.append(record);
        }
    }
    return filtered;
}

QJsonArray reportRecords()
{
    return ledgerForPath(QStringLiteral("/openapi/webui/v1/client-reports"));
}

QJsonArray heartbeatRecords()
{
    return ledgerForPath(QStringLiteral("/openapi/webui/v1/clients/heartbeat"));
}

void addFault(const QJsonObject &fault)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/faults"), fault);
    QCOMPARE(response.status, 200);
}

void deleteFaults()
{
    QNetworkAccessManager manager;
    QNetworkRequest request(QUrl(mockUrl() + QStringLiteral("/__admin/faults")));
    QNetworkReply *reply = manager.sendCustomRequest(request, "DELETE");
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (reply->isRunning()) {
        loop.exec();
    }
    reply->deleteLater();
}

void setMockConfig(const QJsonObject &patch)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/config"), patch);
    QCOMPARE(response.status, 200);
}

QString pendingDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("pending_reports"));
}

QString rejectedDir()
{
    return QDir(pendingDir()).filePath(QStringLiteral("rejected"));
}

QStringList pendingJsonFiles()
{
    return QDir(pendingDir())
        .entryList({QStringLiteral("*.json")}, QDir::Files | QDir::NoSymLinks, QDir::Time);
}

QJsonObject readJsonFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool writeTextFile(const QString &path, const QByteArray &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(content) == content.size();
}

QByteArray decodeLog(const QJsonObject &payload)
{
    const QString base64 = payload.value(QStringLiteral("logCompressed")).toString();
    if (base64.isEmpty()) {
        return {};
    }
    return qUncompress(QByteArray::fromBase64(base64.toLatin1()));
}

void cleanTestPaths()
{
    for (QStandardPaths::StandardLocation location :
         {QStandardPaths::AppConfigLocation, QStandardPaths::CacheLocation,
          QStandardPaths::AppDataLocation}) {
        const QString path = QStandardPaths::writableLocation(location);
        if (!path.isEmpty() && path.contains(livemixTestOrg())) {
            QDir(path).removeRecursively();
        }
    }
}

QNetworkReply *localGet(QNetworkAccessManager *manager, const QString &url)
{
    QNetworkRequest request{QUrl(url)};
    request.setTransferTimeout(3000);
    QNetworkReply *reply = manager->get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (reply->isRunning()) {
        loop.exec();
    }
    return reply;
}

} // namespace

class TestLiveMixTelemetry : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();

    void telemetryDisabledSuppressesAutomaticButNotManual();
    void telemetryDedupeAndRedaction();
    void telemetryPendingQueuePersistsAndFlushes();
    void telemetryServerErrorHandling();
    void telemetryRateLimitRetriesAfterRetryAfter();
    void telemetryPendingQueueCapAndCorruptFile();
    void telemetryHeartbeatPayloadAndFailureStates();
    void telemetryConsumesCrashReports();
    void telemetryConcurrentSubmitFromThreads();
    void backendConnectivityUnreachableReply();
    void backendConnectivityStateTransitions();

private:
    ConfigStore makeStore(bool enabled, const QString &apiKey = QStringLiteral("test-key"))
    {
        const QString path = m_configDir->filePath(QStringLiteral("config.json"));
        ConfigStore store(path);
        AppConfig config = ConfigStore::defaults();
        config.service.apiUrl = mockUrl() + QStringLiteral("/v1");
        config.service.apiKey = apiKey;
        config.general.errorReporting = enabled;
        store.setConfig(config);
        store.save();
        return store;
    }

    void activateTelemetry()
    {
        BackendConnectivity::instance().reportUnreachable();
        BackendConnectivity::instance().reportReachable();
    }

    QTemporaryDir *m_configDir = nullptr;
    QTemporaryDir *m_logDir = nullptr;
    QString m_originalBackend;
    QByteArray m_originalLogDir;
    bool m_hadLogDir = false;
};

void TestLiveMixTelemetry::initTestCase()
{
    QCoreApplication::setOrganizationName(livemixTestOrg());
    QCoreApplication::setApplicationName(livemixTestApp());
    QCoreApplication::setApplicationVersion(QStringLiteral("2.1.7"));
    cleanTestPaths();

    m_configDir = new QTemporaryDir();
    m_logDir = new QTemporaryDir();
    QVERIFY(m_configDir->isValid());
    QVERIFY(m_logDir->isValid());

    m_originalBackend = QString::fromLocal8Bit(qgetenv("LIVEMIX_BACKEND_URL"));
    m_hadLogDir = qEnvironmentVariableIsSet("LIVEMIX_LOG_DIR");
    m_originalLogDir = qgetenv("LIVEMIX_LOG_DIR");

    qputenv("LIVEMIX_BACKEND_URL", mockUrl().toUtf8());
    qputenv("LIVEMIX_LOG_DIR", m_logDir->path().toUtf8());
    Logger::install();
    CrashHandler::install();
    QVERIFY(!CrashHandler::crashDirectory().isEmpty());
}

void TestLiveMixTelemetry::cleanupTestCase()
{
    Telemetry::stop();
    if (m_originalBackend.isEmpty()) {
        qunsetenv("LIVEMIX_BACKEND_URL");
    } else {
        qputenv("LIVEMIX_BACKEND_URL", m_originalBackend.toUtf8());
    }
    if (m_hadLogDir) {
        qputenv("LIVEMIX_LOG_DIR", m_originalLogDir);
    } else {
        qunsetenv("LIVEMIX_LOG_DIR");
    }
    delete m_configDir;
    m_configDir = nullptr;
    delete m_logDir;
    m_logDir = nullptr;
    cleanTestPaths();
}

void TestLiveMixTelemetry::init()
{
    if (mockUrl().isEmpty()) {
        return;
    }
    Telemetry::stop();
    qputenv("LIVEMIX_BACKEND_URL", mockUrl().toUtf8());

    QDir(pendingDir()).removeRecursively();
    QDir(CrashHandler::crashDirectory()).removeRecursively();
    QDir().mkpath(CrashHandler::crashDirectory());
    deleteFaults();
    const AdminResponse reset = adminCall(QStringLiteral("POST"),
                                          QStringLiteral("/__admin/reset"));
    QCOMPARE(reset.status, 200);
    setMockConfig(QJsonObject{
        {QStringLiteral("update_status"), 0},
        {QStringLiteral("report_status"), 0},
        {QStringLiteral("report_body"), QString()},
        {QStringLiteral("heartbeat_status"), 0},
        {QStringLiteral("update_version"), QString()},
    });
    // 每个用例从在线状态开始（除离线用例自行切换）。
    BackendConnectivity::instance().reportReachable();
}

void TestLiveMixTelemetry::telemetryDisabledSuppressesAutomaticButNotManual()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    ConfigStore store = makeStore(false, QStringLiteral("test-key-disabled"));
    Telemetry::start(&store);
    activateTelemetry();

    Telemetry::reportRuntimeError(QStringLiteral("moduleA"),
                                  QStringLiteral("自动上报关闭-不应发送-1"),
                                  QStringLiteral("detail"));
    Telemetry::reportTaskFailure(QStringLiteral("liveclip"), QStringLiteral("应被取消"),
                                 QStringLiteral("task-1"), QStringLiteral("step"), QString(),
                                 true);
    Telemetry::reportRuntimeError(QStringLiteral("moduleA"),
                                  QStringLiteral("请求已取消"),
                                  QStringLiteral("detail"));
    QVERIFY2(pendingJsonFiles().isEmpty(), "关闭自动上报时不应落盘任何自动上报");

    Telemetry::reportManual(QStringLiteral("手动反馈-应发送-1"),
                            QStringLiteral("手写详情"));
    QCOMPARE(pendingJsonFiles().size(), 1); // 同步原子落盘
    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 1, 5000);

    const QJsonObject record = reportRecords().first().toObject();
    const QJsonObject payload =
        QJsonDocument::fromJson(record.value(QStringLiteral("body")).toString().toUtf8())
            .object();
    QCOMPARE(payload.value(QStringLiteral("category")).toString(),
             QStringLiteral("manual"));
    QCOMPARE(payload.value(QStringLiteral("module")).toString(), QStringLiteral("app"));
    QCOMPARE(payload.value(QStringLiteral("message")).toString(),
             QStringLiteral("手动反馈-应发送-1"));
    QVERIFY(!payload.contains(QStringLiteral("__force")));
    const QByteArray log = decodeLog(payload);
    QVERIFY(QString::fromUtf8(log).contains(QStringLiteral("手写详情")));
    QVERIFY(pendingJsonFiles().isEmpty());

    // 等一小段时间确认没有其他请求被补发。
    QTest::qWait(250);
    QCOMPARE(reportRecords().size(), 1);
    QVERIFY(pendingJsonFiles().isEmpty());
}

void TestLiveMixTelemetry::telemetryDedupeAndRedaction()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QString secretKey = QStringLiteral("sk-live-secretkey12345");
    const QString bearerToken = QStringLiteral("abcdefgh1234567890");
    ConfigStore store = makeStore(true, secretKey);
    Telemetry::start(&store);
    activateTelemetry();

    qWarning().noquote() << "测试日志包含密钥" << secretKey
                         << "Bearer" << bearerToken << "尾部中文标记";
    Telemetry::reportRuntimeError(
        QStringLiteral("moduleDedupe"),
        QStringLiteral("失败消息 ") + secretKey,
        QStringLiteral("authorization=sk-other123456789 Bearer %1").arg(bearerToken),
        QStringLiteral("task-redact"), QStringLiteral("upload"));
    // 同一签名重复提交应被 10 分钟去重窗口合并。
    Telemetry::reportRuntimeError(
        QStringLiteral("moduleDedupe"),
        QStringLiteral("失败消息 ") + secretKey,
        QStringLiteral("authorization=sk-other123456789 Bearer %1").arg(bearerToken),
        QStringLiteral("task-redact"), QStringLiteral("upload"));
    // 相同消息但 detail 根因不同：普通失败不去重。
    Telemetry::reportRuntimeError(
        QStringLiteral("moduleDedupe"),
        QStringLiteral("失败消息 ") + secretKey,
        QStringLiteral("根因不同：detail-B"), QStringLiteral("task-redact"),
        QStringLiteral("upload"));
    // 降级事件按任务+阶段+消息去重，detail 不参与签名。
    Telemetry::reportDegraded(QStringLiteral("moduleDegrade"),
                              QStringLiteral("降级告警-去重"),
                              QStringLiteral("轮询进度 10%"), QStringLiteral("task-d"),
                              QStringLiteral("step-d"));
    Telemetry::reportDegraded(QStringLiteral("moduleDegrade"),
                              QStringLiteral("降级告警-去重"),
                              QStringLiteral("轮询进度 90%"), QStringLiteral("task-d"),
                              QStringLiteral("step-d"));

    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 3, 5000);
    QTest::qWait(250);
    QCOMPARE(reportRecords().size(), 3);

    for (const QJsonValue &value : reportRecords()) {
        const QJsonObject record = value.toObject();
        const QString bodyText = record.value(QStringLiteral("body")).toString();
        QVERIFY(!bodyText.contains(secretKey));
        QVERIFY(!bodyText.contains(bearerToken));
        QVERIFY(!bodyText.contains(QStringLiteral("sk-other123456789")));
        QVERIFY(!bodyText.contains(QStringLiteral("__force")));
        const QJsonObject payload = QJsonDocument::fromJson(bodyText.toUtf8()).object();
        QVERIFY(!payload.value(QStringLiteral("reportId")).toString().isEmpty());
        QVERIFY(!payload.value(QStringLiteral("fingerprint")).toString().isEmpty());
        QCOMPARE(payload.value(QStringLiteral("platform")).toString(), expectedPlatform());
        QCOMPARE(payload.value(QStringLiteral("appVersion")).toString(), QStringLiteral("v2.1.7"));
        QVERIFY(!payload.value(QStringLiteral("osName")).toString().isEmpty());
        QVERIFY(!payload.value(QStringLiteral("occurredAt")).toString().isEmpty());
        const QByteArray compressed = QByteArray::fromBase64(
            payload.value(QStringLiteral("logCompressed")).toString().toLatin1());
        QVERIFY2(compressed.size() <= 60 * 1024 + 1024, qPrintable(QString::number(compressed.size())));
        const QByteArray log = decodeLog(payload);
        QVERIFY(log.size() <= 60 * 1024);
        const QString logText = QString::fromUtf8(log);
        QVERIFY(!logText.contains(secretKey));
        QVERIFY(!logText.contains(bearerToken));
        QVERIFY(!logText.contains(QStringLiteral("sk-other123456789")));
        QVERIFY(logText.contains(QStringLiteral("尾部中文标记")));
        const QString category = payload.value(QStringLiteral("category")).toString();
        QVERIFY(category == QLatin1String("runtime_error")
                || category == QLatin1String("task_degraded"));
    }
    // 检查两个普通失败中的 detail 都被脱敏且根因区分生效。
    bool foundDetailA = false;
    bool foundDetailB = false;
    for (const QJsonValue &value : reportRecords()) {
        const QJsonObject payload = QJsonDocument::fromJson(
            value.toObject().value(QStringLiteral("body")).toString().toUtf8()).object();
        const QString logText = QString::fromUtf8(decodeLog(payload));
        if (logText.contains(QStringLiteral("根因不同：detail-B"))) {
            foundDetailB = true;
        }
        if (logText.contains(QStringLiteral("***")) && payload.value(QStringLiteral("taskId")).toString()
                == QLatin1String("task-redact")) {
            foundDetailA = true;
        }
        if (payload.value(QStringLiteral("category")).toString()
            == QLatin1String("task_degraded")) {
            QCOMPARE(payload.value(QStringLiteral("module")).toString(),
                     QStringLiteral("moduleDegrade"));
        }
    }
    QVERIFY(foundDetailB);
    QVERIFY(foundDetailA);
    QVERIFY(pendingJsonFiles().isEmpty());
}

void TestLiveMixTelemetry::telemetryPendingQueuePersistsAndFlushes()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    ConfigStore store = makeStore(true);
    Telemetry::start(&store);
    // 断网：上报必须同步落盘且不发起任何网络请求。
    BackendConnectivity::instance().reportUnreachable();
    QCOMPARE(BackendConnectivity::instance().state(),
             BackendConnectivity::State::Offline);
    Telemetry::reportRuntimeError(QStringLiteral("moduleOffline"),
                                  QStringLiteral("离线消息-A"), QStringLiteral("d-A"));
    Telemetry::reportRuntimeError(QStringLiteral("moduleOffline"),
                                  QStringLiteral("离线消息-B"), QStringLiteral("d-B"));
    Telemetry::reportDegraded(QStringLiteral("moduleOffline"),
                              QStringLiteral("离线降级-C"), QStringLiteral("d-C"));
    QCOMPARE(pendingJsonFiles().size(), 3);
    for (const QString &name : pendingJsonFiles()) {
        const QJsonObject file = readJsonFile(QDir(pendingDir()).filePath(name));
        QVERIFY(!file.isEmpty());
        QVERIFY(!file.value(QStringLiteral("reportId")).toString().isEmpty());
        QVERIFY(!file.value(QStringLiteral("fingerprint")).toString().isEmpty());
    }
    QCOMPARE(reportRecords().size(), 0);
    QCOMPARE(heartbeatRecords().size(), 0);

    // 网络恢复：wentOnline 触发心跳 + 补发全部积压。
    BackendConnectivity::instance().reportReachable();
    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 3, 5000);
    QVERIFY(pendingJsonFiles().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(heartbeatRecords().size() >= 1, 5000);
}

void TestLiveMixTelemetry::telemetryServerErrorHandling()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    ConfigStore store = makeStore(true);
    Telemetry::start(&store);
    activateTelemetry();

    // 400：永久拒绝，移动到 rejected 目录保留，不重试。
    setMockConfig(QJsonObject{{QStringLiteral("report_status"), 400}});
    Telemetry::reportRuntimeError(QStringLiteral("module400"),
                                  QStringLiteral("400被拒消息"),
                                  QStringLiteral("detail-400"));
    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(pendingJsonFiles().isEmpty(), 5000);
    const QStringList rejected = QDir(rejectedDir())
                                     .entryList({QStringLiteral("*.json")}, QDir::Files);
    QCOMPARE(rejected.size(), 1);
    QCOMPARE(QDir(rejectedDir()).entryList(QDir::Files).size(), 1);
    const QJsonObject rejectedJson =
        readJsonFile(QDir(rejectedDir()).filePath(rejected.first()));
    QVERIFY(rejectedJson.value(QStringLiteral("message")).toString()
                .contains(QStringLiteral("400被拒消息")));
    // 400 说明服务器可达，仍保持在线；且不会自动重发。
    QCOMPARE(BackendConnectivity::instance().state(),
             BackendConnectivity::State::Online);
    QTest::qWait(300);
    QCOMPARE(reportRecords().size(), 1);

    // 恢复 200；再验证 500 导致离线并保留待发文件，网络恢复后补发成功。
    setMockConfig(QJsonObject{{QStringLiteral("report_status"), 0}});
    setMockConfig(QJsonObject{{QStringLiteral("report_status"), 500}});
    Telemetry::reportRuntimeError(QStringLiteral("module500"),
                                  QStringLiteral("500待重试消息"),
                                  QStringLiteral("detail-500"));
    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 2, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(
        BackendConnectivity::instance().state() == BackendConnectivity::State::Offline,
        5000);
    QCOMPARE(pendingJsonFiles().size(), 1);
    setMockConfig(QJsonObject{{QStringLiteral("report_status"), 0}});
    BackendConnectivity::instance().reportReachable();
    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 3, 5000);
    QVERIFY(pendingJsonFiles().isEmpty());
    const QJsonObject lastPayload = QJsonDocument::fromJson(
        reportRecords().last().toObject().value(QStringLiteral("body")).toString().toUtf8())
                                        .object();
    QCOMPARE(lastPayload.value(QStringLiteral("module")).toString(),
             QStringLiteral("module500"));
}

void TestLiveMixTelemetry::telemetryRateLimitRetriesAfterRetryAfter()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    ConfigStore store = makeStore(true);
    Telemetry::start(&store);
    activateTelemetry();

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("report-429")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/openapi/webui/v1/client-reports")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 429},
        {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Retry-After"), QStringLiteral("1")}}},
        {QStringLiteral("body"), QStringLiteral("{\"code\":429,\"message\":\"too many\"}")},
    });
    Telemetry::reportRuntimeError(QStringLiteral("module429"),
                                  QStringLiteral("限流消息"), QStringLiteral("detail"));
    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 1, 5000);
    // 429 后文件保留并按 Retry-After 重试；服务保持在线。
    QCOMPARE(pendingJsonFiles().size(), 1);
    QCOMPARE(BackendConnectivity::instance().state(),
             BackendConnectivity::State::Online);
    // 1 秒后自动重试成功（第一次故障已耗尽）。
    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 2, 5000);
    QVERIFY(pendingJsonFiles().isEmpty());
    QCOMPARE(reportRecords().at(0).toObject().value(QStringLiteral("status")).toInt(), 429);
    QCOMPARE(reportRecords().at(1).toObject().value(QStringLiteral("status")).toInt(), 200);
}

void TestLiveMixTelemetry::telemetryPendingQueueCapAndCorruptFile()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    ConfigStore store = makeStore(true);
    Telemetry::start(&store);
    BackendConnectivity::instance().reportUnreachable();

    // 离线批量提交超过上限：只保留最新的 50 份，不能无限增长。
    for (int i = 0; i < 55; ++i) {
        Telemetry::reportTaskFailure(
            QStringLiteral("moduleCap"),
            QStringLiteral("批量离线失败 #%1").arg(i),
            QStringLiteral("task-cap-%1").arg(i), QStringLiteral("step"));
    }
    const int count = pendingJsonFiles().size();
    QVERIFY2(count <= 50, qPrintable(QString::number(count)));
    QVERIFY2(count >= 45, qPrintable(QString::number(count)));

    // 只保留一份待发文件，加入一个损坏文件后恢复网络：损坏文件被丢弃，
    // 正常文件成功补发。
    const QStringList remaining = pendingJsonFiles();
    QVERIFY(!remaining.isEmpty());
    for (int i = 1; i < remaining.size(); ++i) {
        QFile::remove(QDir(pendingDir()).filePath(remaining.at(i)));
    }
    const QString corruptPath = QDir(pendingDir()).filePath(QStringLiteral("corrupt.json"));
    QVERIFY(writeTextFile(corruptPath, "{broken json"));
    BackendConnectivity::instance().reportReachable();
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(corruptPath), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 1, 5000);
    QVERIFY(pendingJsonFiles().isEmpty());
}

void TestLiveMixTelemetry::telemetryHeartbeatPayloadAndFailureStates()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    ConfigStore store = makeStore(true, QStringLiteral("test-heartbeat-key"));
    Telemetry::start(&store);
    BackendConnectivity::instance().reportUnreachable();
    BackendConnectivity::instance().reportReachable();
    QTRY_VERIFY_WITH_TIMEOUT(heartbeatRecords().size() >= 1, 5000);

    const QJsonObject record = heartbeatRecords().first().toObject();
    QCOMPARE(record.value(QStringLiteral("status")).toInt(), 200);
    const QJsonObject payload = QJsonDocument::fromJson(
        record.value(QStringLiteral("body")).toString().toUtf8()).object();
    QVERIFY(!payload.value(QStringLiteral("fingerprint")).toString().isEmpty());
    QCOMPARE(payload.value(QStringLiteral("platform")).toString(), expectedPlatform());
    QCOMPARE(payload.value(QStringLiteral("appVersion")).toString(), QStringLiteral("v2.1.7"));
    QCOMPARE(payload.value(QStringLiteral("apiKey")).toString(),
             QStringLiteral("test-heartbeat-key"));
    QVERIFY(payload.contains(QStringLiteral("clientReportedIp")));
    QVERIFY(payload.value(QStringLiteral("clientReportedIp")).isString());
    QVERIFY(!payload.value(QStringLiteral("osName")).toString().isEmpty());
    QVERIFY(!payload.value(QStringLiteral("osVersion")).toString().isEmpty());
    QVERIFY(!payload.value(QStringLiteral("osArch")).toString().isEmpty());
    QCOMPARE(BackendConnectivity::instance().state(),
             BackendConnectivity::State::Online);

    // 心跳 400：服务器可达，保持在线（不进入离线）。
    setMockConfig(QJsonObject{{QStringLiteral("heartbeat_status"), 400}});
    BackendConnectivity::instance().reportUnreachable();
    BackendConnectivity::instance().reportReachable();
    QTRY_VERIFY_WITH_TIMEOUT(heartbeatRecords().size() >= 2, 5000);
    QTest::qWait(200);
    QCOMPARE(heartbeatRecords().last().toObject().value(QStringLiteral("status")).toInt(), 400);
    QCOMPARE(BackendConnectivity::instance().state(),
             BackendConnectivity::State::Online);

    // 心跳 500：服务不可用，切换到离线。
    setMockConfig(QJsonObject{{QStringLiteral("heartbeat_status"), 500}});
    BackendConnectivity::instance().reportUnreachable();
    BackendConnectivity::instance().reportReachable();
    QTRY_VERIFY_WITH_TIMEOUT(heartbeatRecords().size() >= 3, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(
        BackendConnectivity::instance().state() == BackendConnectivity::State::Offline,
        5000);
    setMockConfig(QJsonObject{{QStringLiteral("heartbeat_status"), 0}});
    BackendConnectivity::instance().reportReachable();
    QCOMPARE(BackendConnectivity::instance().state(),
             BackendConnectivity::State::Online);
}

void TestLiveMixTelemetry::telemetryConsumesCrashReports()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QString crashDir = CrashHandler::crashDirectory();
    QVERIFY(!crashDir.isEmpty());
    QDir().mkpath(crashDir);
    QVERIFY(writeTextFile(
        QDir(crashDir).filePath(QStringLiteral("crash-100-1.txt")),
        "kind=signal\nsignal=11\nsignalName=SIGSEGV\naddress=0x0\npid=100\n"
        "time=2026-12-23 10:00:00\nmessage=process terminated by signal\n"));
    QVERIFY(writeTextFile(
        QDir(crashDir).filePath(QStringLiteral("crash-101-2.txt")),
        "kind=update_helper\nexitCode=7\nmessage=installer failed\n"));
    QVERIFY(writeTextFile(
        QDir(crashDir).filePath(QStringLiteral("crash-102-3.txt")),
        "kind=fatal\npid=102\nmessage=QFile::open failed\nlog:\nfatal log line\n"));
    // 非 crash- 前缀文件不应被消费。
    QVERIFY(writeTextFile(QDir(crashDir).filePath(QStringLiteral("notes.txt")),
                          "keep me"));

    ConfigStore store = makeStore(true);
    Telemetry::stop();
    Telemetry::start(&store); // 启动时扫描并转换崩溃记录
    activateTelemetry();

    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == 3, 5000);
    QTest::qWait(200);
    QVERIFY(!QFileInfo::exists(QDir(crashDir).filePath(QStringLiteral("crash-100-1.txt"))));
    QVERIFY(!QFileInfo::exists(QDir(crashDir).filePath(QStringLiteral("crash-101-2.txt"))));
    QVERIFY(!QFileInfo::exists(QDir(crashDir).filePath(QStringLiteral("crash-102-3.txt"))));
    QVERIFY(QFileInfo::exists(QDir(crashDir).filePath(QStringLiteral("notes.txt"))));

    bool signalReport = false;
    bool helperReport = false;
    bool fatalReport = false;
    for (const QJsonValue &value : reportRecords()) {
        const QJsonObject payload = QJsonDocument::fromJson(
            value.toObject().value(QStringLiteral("body")).toString().toUtf8()).object();
        const QString category = payload.value(QStringLiteral("category")).toString();
        const QString message = payload.value(QStringLiteral("message")).toString();
        const QString log = QString::fromUtf8(decodeLog(payload));
        if (category == QLatin1String("crash")
            && message.contains(QStringLiteral("SIGSEGV"))) {
            signalReport = true;
            QCOMPARE(payload.value(QStringLiteral("module")).toString(),
                     QStringLiteral("app"));
            QVERIFY(log.contains(QStringLiteral("kind=signal")));
        } else if (category == QLatin1String("update_failed")
                   && message.contains(QStringLiteral("退出码 7"))) {
            helperReport = true;
            QVERIFY(log.contains(QStringLiteral("kind=update_helper")));
        } else if (category == QLatin1String("crash")
                   && message.contains(QStringLiteral("QFile::open failed"))) {
            fatalReport = true;
            QVERIFY(log.contains(QStringLiteral("fatal log line")));
        }
    }
    QVERIFY(signalReport);
    QVERIFY(helperReport);
    QVERIFY(fatalReport);

    // 关闭自动上报时仍消费崩溃文件（避免下次重复处理），但不生成上报。
    QVERIFY(writeTextFile(
        QDir(crashDir).filePath(QStringLiteral("crash-200-4.txt")),
        "kind=signal\nsignal=6\nsignalName=SIGABRT\npid=200\nmessage=abort\n"));
    ConfigStore disabledStore = makeStore(false);
    Telemetry::stop();
    Telemetry::start(&disabledStore);
    QTest::qWait(200);
    QVERIFY(!QFileInfo::exists(QDir(crashDir).filePath(QStringLiteral("crash-200-4.txt"))));
    QCOMPARE(reportRecords().size(), 3);
}

void TestLiveMixTelemetry::telemetryConcurrentSubmitFromThreads()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    ConfigStore store = makeStore(true);
    Telemetry::start(&store);
    activateTelemetry();

    constexpr int kThreads = 8;
    QVector<QThread *> threads;
    for (int t = 0; t < kThreads; ++t) {
        QThread *thread = QThread::create([t] {
            Telemetry::reportRuntimeError(
                QStringLiteral("moduleThreads"),
                QStringLiteral("并发上报消息 #%1").arg(t),
                QStringLiteral("detail-%1").arg(t),
                QStringLiteral("task-thread-%1").arg(t),
                QStringLiteral("step"));
        });
        threads.append(thread);
    }
    for (QThread *thread : threads) {
        thread->start();
    }
    for (QThread *thread : threads) {
        QVERIFY(thread->wait(15000));
        delete thread;
    }

    QTRY_VERIFY_WITH_TIMEOUT(reportRecords().size() == kThreads, 8000);
    QTest::qWait(200);
    QCOMPARE(reportRecords().size(), kThreads);
    QVERIFY(pendingJsonFiles().isEmpty());
    QSet<QString> reportIds;
    QSet<QString> messages;
    for (const QJsonValue &value : reportRecords()) {
        const QJsonObject payload = QJsonDocument::fromJson(
            value.toObject().value(QStringLiteral("body")).toString().toUtf8()).object();
        QCOMPARE(payload.value(QStringLiteral("category")).toString(),
                 QStringLiteral("runtime_error"));
        QCOMPARE(payload.value(QStringLiteral("module")).toString(),
                 QStringLiteral("moduleThreads"));
        reportIds.insert(payload.value(QStringLiteral("reportId")).toString());
        messages.insert(payload.value(QStringLiteral("message")).toString());
    }
    QCOMPARE(reportIds.size(), kThreads);
    QCOMPARE(messages.size(), kThreads);
    for (int t = 0; t < kThreads; ++t) {
        QVERIFY(messages.contains(QStringLiteral("并发上报消息 #%1").arg(t)));
    }
}

void TestLiveMixTelemetry::backendConnectivityUnreachableReply()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    QNetworkAccessManager manager;

    QNetworkReply *okReply =
        localGet(&manager, mockUrl() + QStringLiteral("/v1/models"));
    QCOMPARE(okReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 200);
    QCOMPARE(BackendConnectivity::isUnreachableReply(okReply), false);
    okReply->deleteLater();

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("conn-404")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/v1/models")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 404},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"gone\"}}")},
    });
    QNetworkReply *notFound =
        localGet(&manager, mockUrl() + QStringLiteral("/v1/models"));
    QCOMPARE(notFound->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 404);
    QCOMPARE(BackendConnectivity::isUnreachableReply(notFound), false); // 4xx 说明可达
    notFound->deleteLater();

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("conn-503")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/v1/models")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 503},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"busy\"}}")},
    });
    QNetworkReply *unavailable =
        localGet(&manager, mockUrl() + QStringLiteral("/v1/models"));
    QCOMPARE(unavailable->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 503);
    QCOMPARE(BackendConnectivity::isUnreachableReply(unavailable), true);
    unavailable->deleteLater();

    QNetworkReply *refused =
        localGet(&manager, QStringLiteral("http://127.0.0.1:1/health"));
    QVERIFY(refused->error() != QNetworkReply::NoError);
    QCOMPARE(BackendConnectivity::isUnreachableReply(refused), true);
    refused->deleteLater();
    QCOMPARE(BackendConnectivity::isUnreachableReply(nullptr), true);
}

void TestLiveMixTelemetry::backendConnectivityStateTransitions()
{
    BackendConnectivity &connectivity = BackendConnectivity::instance();
    QSignalSpy stateSpy(&connectivity, &BackendConnectivity::stateChanged);
    QSignalSpy onlineSpy(&connectivity, &BackendConnectivity::wentOnline);
    QSignalSpy offlineSpy(&connectivity, &BackendConnectivity::wentOffline);

    connectivity.reportReachable();
    QCOMPARE(connectivity.state(), BackendConnectivity::State::Online);
    QVERIFY(connectivity.isOnline());
    QVERIFY(!connectivity.isOffline());
    connectivity.reportReachable(); // 重复调用不应重复发信号
    const int stateCountAfterOnline = stateSpy.size();
    const int onlineCount = onlineSpy.size();
    connectivity.reportReachable();
    QCOMPARE(stateSpy.size(), stateCountAfterOnline);
    QCOMPARE(onlineSpy.size(), onlineCount);

    connectivity.reportUnreachable();
    QCOMPARE(connectivity.state(), BackendConnectivity::State::Offline);
    QVERIFY(connectivity.isOffline());
    const int offlineCount = offlineSpy.size();
    QVERIFY(offlineCount >= 1);
    connectivity.reportUnreachable();
    QCOMPARE(offlineSpy.size(), offlineCount);

    connectivity.reportReachable();
    QCOMPARE(connectivity.state(), BackendConnectivity::State::Online);
    QVERIFY(onlineSpy.size() > onlineCount);

    // 重复 start 不应重置状态或重建定时器。
    const int beforeStart = stateSpy.size();
    connectivity.start();
    connectivity.start();
    QCOMPARE(connectivity.state(), BackendConnectivity::State::Online);
    QCOMPARE(stateSpy.size(), beforeStart);
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    app.setApplicationVersion(QStringLiteral("2.1.7"));
    TestLiveMixTelemetry tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_livemix_telemetry.moc"
