// LiveMix 客户端自动升级可靠性测试（Qt Test，offscreen）。
//
// 覆盖：静默检查新版本 → 下载 → SHA256 校验 → 待安装状态落盘；同版本 / 旧版本 /
// 预发布版本 / 跳过版本不下载；SHA 不匹配、HTTP 错误、截断下载不落待安装；
// 非法版本响应与缺少平台安装包；待安装元数据损坏、平台不匹配、版本已升级、
// 多次失败放弃、安装包缺失 / 被篡改等安装前校验。
// 所有请求只发往本地 mock-service-plane（版本检查与更新包下载路由）。

#include <QtTest>
#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QUrl>

#include <functional>

#include "core/AppConfig.h"
#include "services/BackendConnectivity.h"
#include "services/UpdateService.h"

#include "TestIdentity.h"

namespace {


QString mockUrl()
{
    return qEnvironmentVariable("MOCK_URL").trimmed();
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
    } else if (method == QLatin1String("DELETE")) {
        reply = manager.sendCustomRequest(request, "DELETE");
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

int ledgerCount(const QString &path)
{
    int count = 0;
    for (const QJsonValue &value : ledger()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("path")).toString() == path) {
            ++count;
        }
    }
    return count;
}

int latestCount()
{
    return ledgerCount(QStringLiteral("/openapi/webui/v1/client-versions/latest"));
}

int downloadCount()
{
    int count = 0;
    for (const QJsonValue &value : ledger()) {
        if (value.toObject().value(QStringLiteral("path")).toString()
            .startsWith(QLatin1String("/downloads/"))) {
            ++count;
        }
    }
    return count;
}

QJsonObject latestRequestRecord()
{
    QJsonObject last;
    for (const QJsonValue &value : ledger()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("path")).toString()
            == QLatin1String("/openapi/webui/v1/client-versions/latest")) {
            last = record;
        }
    }
    return last;
}

bool waitForCondition(const std::function<bool()> &predicate, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(25);
    }
    return predicate();
}

void addFault(const QJsonObject &fault)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/faults"), fault);
    QCOMPARE(response.status, 200);
}

void clearFaults()
{
    const AdminResponse response = adminCall(QStringLiteral("DELETE"),
                                             QStringLiteral("/__admin/faults"));
    QCOMPARE(response.status, 200);
}

void setMockConfig(const QJsonObject &patch)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/config"), patch);
    QCOMPARE(response.status, 200);
}

QString updatesDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("updates"));
}

QString pendingUpdatePath()
{
    return QDir(updatesDir()).filePath(QStringLiteral("pending-update.json"));
}

QJsonObject readPending()
{
    QFile file(pendingUpdatePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool writeTextFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(data) == data.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

QString sha256Hex(const QByteArray &data)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QString currentPlatformKey()
{
#ifdef Q_OS_WIN
    return QStringLiteral("windows-x64");
#elif defined(Q_OS_MACOS)
    return QSysInfo::currentCpuArchitecture().startsWith(QStringLiteral("arm"))
        ? QStringLiteral("macos-arm64")
        : QStringLiteral("macos-x64");
#else
    return QString();
#endif
}

QString packageExtension()
{
#ifdef Q_OS_WIN
    return QStringLiteral(".exe");
#elif defined(Q_OS_MACOS)
    return QStringLiteral(".dmg");
#else
    return QStringLiteral(".bin");
#endif
}

QStringList partFiles()
{
    return QDir(updatesDir()).entryList({QStringLiteral("*.part")}, QDir::Files);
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

} // namespace

class TestLiveMixUpdate : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();

    void autoDownloadSuccessPersistsPendingUpdate();
    void sameOldPrereleaseAndSkippedVersionsDoNotDownload();
    void checksumMismatchDiscardsDownload();
    void httpErrorAndTruncatedDownloadDoNotInstall();
    void invalidVersionResponsesAreHandledGracefully();
    void pendingInstallRejectsInvalidMetadata();
    void pendingInstallRejectsTamperedOrMissingPackage();
    void pendingInstallAbandonedAfterMaxAttempts();

private:
    void configureUpdate(const QString &version, const QString &package,
                         const QString &shaOverride = QString(),
                         const QString &notes = QString())
    {
        setMockConfig(QJsonObject{
            {QStringLiteral("update_version"), version},
            {QStringLiteral("update_package"), package},
            {QStringLiteral("update_sha256"), shaOverride},
            {QStringLiteral("update_notes"), notes},
            {QStringLiteral("update_response"), QString()},
            {QStringLiteral("update_status"), 0},
        });
    }

    void writePendingMetadata(const QJsonObject &pending)
    {
        QDir().mkpath(updatesDir());
        QVERIFY(writeTextFile(pendingUpdatePath(), QJsonDocument(pending).toJson()));
    }

    void waitAutoDownloadSettled(int downloadRequestsBefore)
    {
        QVERIFY(waitForCondition([&] { return downloadCount() > downloadRequestsBefore; }));
        QVERIFY(waitForCondition([&] { return partFiles().isEmpty(); }, 3000));
        QTest::qWait(100);
    }

    ConfigStore *m_store = nullptr;
    QTemporaryDir *m_configDir = nullptr;
    QString m_originalBackend;
};

void TestLiveMixUpdate::initTestCase()
{
    QCoreApplication::setOrganizationName(livemixTestOrg());
    QCoreApplication::setApplicationName(livemixTestApp());
    QCoreApplication::setApplicationVersion(QStringLiteral("2.1.0"));
    // 把后台基地址固定到本地 mock（未启动 mock 时指向必然拒绝的端口），
    // 避免误连真实更新服务。
    m_originalBackend = QString::fromLocal8Bit(qgetenv("LIVEMIX_BACKEND_URL"));
    const QString backend = mockUrl().isEmpty() ? QStringLiteral("http://127.0.0.1:1")
                                                : mockUrl();
    qputenv("LIVEMIX_BACKEND_URL", backend.toUtf8());
    cleanTestPaths();
    m_configDir = new QTemporaryDir();
    QVERIFY(m_configDir->isValid());
    m_store = new ConfigStore(m_configDir->filePath(QStringLiteral("config.json")));
    AppConfig config = ConfigStore::defaults();
    config.service.apiUrl = mockUrl() + QStringLiteral("/v1");
    config.service.apiKey = QStringLiteral("test-key");
    m_store->setConfig(config);
    m_store->save();
    UpdateService::instance().setConfigStore(m_store);
}

void TestLiveMixUpdate::cleanupTestCase()
{
    if (m_originalBackend.isEmpty()) {
        qunsetenv("LIVEMIX_BACKEND_URL");
    } else {
        qputenv("LIVEMIX_BACKEND_URL", m_originalBackend.toUtf8());
    }
    cleanTestPaths();
    delete m_store;
    m_store = nullptr;
    delete m_configDir;
    m_configDir = nullptr;
}

void TestLiveMixUpdate::init()
{
    if (mockUrl().isEmpty()) {
        return;
    }
    QDir(updatesDir()).removeRecursively();
    clearFaults();
    const AdminResponse reset = adminCall(QStringLiteral("POST"),
                                          QStringLiteral("/__admin/reset"));
    QCOMPARE(reset.status, 200);
    configureUpdate(QString(), QString());
    AppConfig config = m_store->config();
    config.update.skippedVersion.clear();
    m_store->setConfig(config);
    m_store->save();
    BackendConnectivity::instance().reportReachable();
}

void TestLiveMixUpdate::autoDownloadSuccessPersistsPendingUpdate()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QByteArray package = QByteArray("update-package-payload-v2.2.0\n");
    configureUpdate(QStringLiteral("2.2.0"), QString::fromUtf8(package), QString(),
                    QStringLiteral("修复若干问题"));
    const int latestBefore = latestCount();
    const int downloadBefore = downloadCount();
    QVERIFY(UpdateService::instance().pendingUpdateVersion().isEmpty());
    QSignalSpy pendingSpy(&UpdateService::instance(),
                          &UpdateService::pendingUpdateChanged);

    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return downloadCount() == downloadBefore + 1; }));
    QVERIFY(waitForCondition([] { return QFileInfo::exists(pendingUpdatePath()); }));
    QVERIFY(waitForCondition([] { return partFiles().isEmpty(); }));
    QVERIFY(UpdateService::instance().hasPendingUpdate());
    // 新版本准备好后暴露版本号并发出状态变化信号，供设置页「关于」展示提示。
    QVERIFY(waitForCondition([] {
        return UpdateService::instance().pendingUpdateVersion() == QStringLiteral("2.2.0");
    }));
    QVERIFY(pendingSpy.count() >= 1);

    // 版本检查请求携带设备指纹，且走回环 mock。
    const QJsonObject latestRecord = latestRequestRecord();
    QCOMPARE(latestCount(), latestBefore + 1);
    QVERIFY2(latestRecord.value(QStringLiteral("query")).toString()
                 .contains(QStringLiteral("fingerprint=")),
             qPrintable(latestRecord.value(QStringLiteral("query")).toString()));
    QCOMPARE(latestRecord.value(QStringLiteral("status")).toInt(), 200);

    const QJsonObject pending = readPending();
    QCOMPARE(pending.value(QStringLiteral("schema")).toInt(), 1);
    QCOMPARE(pending.value(QStringLiteral("version")).toString(), QStringLiteral("2.2.0"));
    QCOMPARE(pending.value(QStringLiteral("platform")).toString(), currentPlatformKey());
    QCOMPARE(pending.value(QStringLiteral("state")).toString(), QStringLiteral("downloaded"));
    QVERIFY(pending.value(QStringLiteral("downloadedAt")).toInteger() > 0);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 0);
    const QString fileName = pending.value(QStringLiteral("fileName")).toString();
    QVERIFY(fileName.contains(QStringLiteral("2.2.0")));
    QVERIFY(fileName.endsWith(packageExtension()));
    const QString packagePath = QDir(updatesDir()).filePath(fileName);
    QVERIFY(QFileInfo::exists(packagePath));
    QCOMPARE(readFile(packagePath), package);
    QCOMPARE(pending.value(QStringLiteral("sha256")).toString().toLower(), sha256Hex(package));
    // 下载地址是 mock 回环地址。
    const QUrl url(pending.value(QStringLiteral("url")).toString());
    QCOMPARE(url.host(), QStringLiteral("127.0.0.1"));

    // 已下载版本再次自动检查不应重复下载（幂等）。
    const int downloadsAfter = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return latestCount() >= latestBefore + 2; }));
    QTest::qWait(200);
    QCOMPARE(downloadCount(), downloadsAfter);
    QVERIFY(UpdateService::instance().hasPendingUpdate());
}

void TestLiveMixUpdate::sameOldPrereleaseAndSkippedVersionsDoNotDownload()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QStringList notNewer = {
        QStringLiteral("2.1.0"),
        QStringLiteral("2.0.9"),
        QStringLiteral("v2.1.0-beta"),
        QStringLiteral("not-a-version"),
    };
    for (const QString &version : notNewer) {
        configureUpdate(version, QStringLiteral("pkg"));
        const int latestBefore = latestCount();
        const int downloadBefore = downloadCount();
        UpdateService::instance().check(false, nullptr);
        QVERIFY2(waitForCondition([&] { return latestCount() > latestBefore; }),
                 qPrintable(version));
        QTest::qWait(150);
        QCOMPARE(downloadCount(), downloadBefore);
        QVERIFY(!UpdateService::instance().hasPendingUpdate());
    }

    // 跳过版本：即使远程更新也不下载。
    AppConfig config = m_store->config();
    config.update.skippedVersion = QStringLiteral("2.2.0");
    m_store->setConfig(config);
    m_store->save();
    configureUpdate(QStringLiteral("2.2.0"), QStringLiteral("pkg"));
    const int latestBefore = latestCount();
    const int downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return latestCount() > latestBefore; }));
    QTest::qWait(200);
    QCOMPARE(downloadCount(), downloadBefore);
    QVERIFY(!UpdateService::instance().hasPendingUpdate());

    // 预发布版本号大于当前版本时仍视为新版本（2.2.0-beta > 2.1.0）。
    config.update.skippedVersion.clear();
    m_store->setConfig(config);
    m_store->save();
    configureUpdate(QStringLiteral("2.2.0-beta"), QStringLiteral("beta-pkg"));
    const int downloadBeforeBeta = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return downloadCount() > downloadBeforeBeta; }));
    QVERIFY(waitForCondition([] { return QFileInfo::exists(pendingUpdatePath()); }));
    QCOMPARE(readPending().value(QStringLiteral("version")).toString(),
             QStringLiteral("2.2.0-beta"));
}

void TestLiveMixUpdate::checksumMismatchDiscardsDownload()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    configureUpdate(QStringLiteral("2.2.0"), QStringLiteral("payload"),
                    QString(64, QLatin1Char('0')));
    const int latestBefore = latestCount();
    const int downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return latestCount() > latestBefore; }));
    waitAutoDownloadSettled(downloadBefore);
    QVERIFY(!UpdateService::instance().hasPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(partFiles().isEmpty());
    QCOMPARE(QDir(updatesDir()).entryList({QStringLiteral("*.dmg"), QStringLiteral("*.exe"),
                                           QStringLiteral("*.bin")}, QDir::Files).size(),
             0);
}

void TestLiveMixUpdate::httpErrorAndTruncatedDownloadDoNotInstall()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    // HTTP 500。
    configureUpdate(QStringLiteral("2.2.0"), QStringLiteral("payload"));
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("update-download-500")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 500},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"server error\"}}")},
    });
    int downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    waitAutoDownloadSettled(downloadBefore);
    QVERIFY(!UpdateService::instance().hasPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    clearFaults();

    // 截断下载：声明完整长度但中途断开。
    const QString truncatedBody = QStringLiteral("this is a longer update package body");
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("update-download-truncate")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("truncate")},
        {QStringLiteral("body"), truncatedBody},
        {QStringLiteral("truncate_bytes"), 10},
    });
    downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    waitAutoDownloadSettled(downloadBefore);
    QVERIFY(!UpdateService::instance().hasPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(partFiles().isEmpty());
    clearFaults();
}

void TestLiveMixUpdate::invalidVersionResponsesAreHandledGracefully()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QVector<QPair<int, QString>> responses = {
        {404, QString()},
        {200, QStringLiteral("{bad json")},
        {200, QStringLiteral("{\"code\":1,\"data\":{\"version\":\"9.9.9\"}}")},
        {200, QStringLiteral("{\"code\":0,\"data\":{}}")},
        {200, QStringLiteral("{\"code\":0,\"data\":{\"version\":\"2.2.0\"}}")}, // 缺少平台安装包
        {500, QStringLiteral("{\"code\":500,\"message\":\"busy\"}")},
    };
    for (int i = 0; i < responses.size(); ++i) {
        setMockConfig(QJsonObject{
            {QStringLiteral("update_version"), QString()},
            {QStringLiteral("update_response"), responses.at(i).second},
            {QStringLiteral("update_status"), responses.at(i).first},
        });
        const int latestBefore = latestCount();
        const int downloadBefore = downloadCount();
        UpdateService::instance().check(false, nullptr);
        // 500 会被判为服务不可用而推迟检查；其余都应有明确请求记录。
        if (responses.at(i).first != 500) {
            QVERIFY2(waitForCondition([&] { return latestCount() > latestBefore; }),
                     qPrintable(QStringLiteral("case %1").arg(i)));
        } else {
            QVERIFY(waitForCondition([&] { return latestCount() > latestBefore; }));
        }
        QTest::qWait(150);
        QVERIFY(!UpdateService::instance().hasPendingUpdate());
        QCOMPARE(downloadCount(), downloadBefore);
        if (responses.at(i).first == 500) {
            // 500 让连通性进入离线，恢复在线后会自动补做一次检查（需先恢复正常响应）。
            QVERIFY(waitForCondition(
                [] { return BackendConnectivity::instance().state()
                            == BackendConnectivity::State::Offline; }));
            setMockConfig(QJsonObject{{QStringLiteral("update_status"), 0},
                                      {QStringLiteral("update_response"), QString()},
                                      {QStringLiteral("update_version"), QString()}});
            const int beforeRecover = latestCount();
            BackendConnectivity::instance().reportReachable();
            QVERIFY(waitForCondition([&] { return latestCount() > beforeRecover; }));
            QTest::qWait(150);
            QVERIFY(!UpdateService::instance().hasPendingUpdate());
        }
    }
}

void TestLiveMixUpdate::pendingInstallRejectsInvalidMetadata()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    // 元数据 JSON 损坏：直接清理并返回 false。
    QDir().mkpath(updatesDir());
    QVERIFY(writeTextFile(pendingUpdatePath(), "{bad"));
    QVERIFY(UpdateService::instance().hasPendingUpdate());
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));

    // 平台不匹配：清理元数据与安装包。
    const QJsonObject wrongPlatform{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("version"), QStringLiteral("2.2.0")},
        {QStringLiteral("fileName"), QStringLiteral("pkg") + packageExtension()},
        {QStringLiteral("sha256"), QString()},
        {QStringLiteral("url"), QStringLiteral("http://127.0.0.1/x")},
        {QStringLiteral("platform"), QStringLiteral("other-platform")},
        {QStringLiteral("state"), QStringLiteral("downloaded")},
        {QStringLiteral("attempts"), 0},
    };
    writePendingMetadata(wrongPlatform);
    const QString wrongPkg = QDir(updatesDir()).filePath(
        QStringLiteral("pkg") + packageExtension());
    QVERIFY(writeTextFile(wrongPkg, "pkg"));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(wrongPkg));

    // 版本不高于当前版本（已通过其它方式升级）：清理残留。
    QJsonObject currentVersionPending = wrongPlatform;
    currentVersionPending.insert(QStringLiteral("platform"), currentPlatformKey());
    currentVersionPending.insert(QStringLiteral("version"), QStringLiteral("2.1.0"));
    writePendingMetadata(currentVersionPending);
    QVERIFY(writeTextFile(wrongPkg, "pkg"));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(wrongPkg));

    // 文件名包含路径分隔符：视为非法元数据。
    QJsonObject traversal = currentVersionPending;
    traversal.insert(QStringLiteral("version"), QStringLiteral("2.2.0"));
    traversal.insert(QStringLiteral("fileName"), QStringLiteral("../evil.dmg"));
    writePendingMetadata(traversal);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));

    // 非法的 SHA 字段格式。
    QJsonObject badSha = currentVersionPending;
    badSha.insert(QStringLiteral("version"), QStringLiteral("2.2.0"));
    badSha.insert(QStringLiteral("sha256"), QStringLiteral("not-a-sha"));
    writePendingMetadata(badSha);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));

    // 冷却期内不重复尝试，保留待安装元数据。
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QJsonObject cooling = currentVersionPending;
    cooling.insert(QStringLiteral("version"), QStringLiteral("2.2.0"));
    cooling.insert(QStringLiteral("attempts"), 1);
    cooling.insert(QStringLiteral("lastAttemptAt"), now);
    cooling.insert(QStringLiteral("fileName"), QStringLiteral("cool.dmg"));
    writePendingMetadata(cooling);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(QFileInfo::exists(pendingUpdatePath()));
}

void TestLiveMixUpdate::pendingInstallRejectsTamperedOrMissingPackage()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    QJsonObject pending{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("version"), QStringLiteral("2.2.0")},
        {QStringLiteral("fileName"), QStringLiteral("update.dmg")},
        {QStringLiteral("sha256"), sha256Hex("expected-bytes")},
        {QStringLiteral("url"), QStringLiteral("http://127.0.0.1/x")},
        {QStringLiteral("platform"), currentPlatformKey()},
        {QStringLiteral("state"), QStringLiteral("downloaded")},
        {QStringLiteral("attempts"), 0},
    };
    const QString packagePath = QDir(updatesDir()).filePath(QStringLiteral("update.dmg"));

    // 已有旧版本实例运行时 Windows 安装器会等待其退出，实现会延迟安装；
    // 这种情况下跳过会走到安装前校验的用例，避免依赖本机是否开着应用。
#ifdef Q_OS_WIN
    bool otherInstance = false;
    QProcess probe;
    probe.start(QStringLiteral("tasklist"),
                {QStringLiteral("/FI"), QStringLiteral("IMAGENAME eq LiveMixStudio.exe"),
                 QStringLiteral("/NH")});
    if (probe.waitForFinished(3000)) {
        otherInstance = QString::fromLocal8Bit(probe.readAllStandardOutput())
                            .contains(QStringLiteral("LiveMixStudio.exe"),
                                      Qt::CaseInsensitive);
    }
#else
    const bool otherInstance =
        QProcess::execute(QStringLiteral("/usr/bin/pgrep"),
                          {QStringLiteral("-x"), QStringLiteral("LiveMixStudio")}) == 0;
#endif
    if (otherInstance) {
        QSKIP("本机正在运行 LiveMixStudio，跳过待安装校验用例");
    }

    // 安装包缺失：不启动安装，清理元数据。
    writePendingMetadata(pending);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));

    // 安装包内容被篡改（SHA256 不匹配）：丢弃安装包与元数据。
    writePendingMetadata(pending);
    QVERIFY(writeTextFile(packagePath, "tampered-bytes"));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath));

    // 空安装包同样拒绝。
    QJsonObject emptyPending = pending;
    emptyPending.insert(QStringLiteral("sha256"), QString());
    writePendingMetadata(emptyPending);
    QVERIFY(writeTextFile(packagePath, QByteArray()));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
}

void TestLiveMixUpdate::pendingInstallAbandonedAfterMaxAttempts()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QJsonObject pending{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("version"), QStringLiteral("2.2.0")},
        {QStringLiteral("fileName"), QStringLiteral("abandon.dmg")},
        {QStringLiteral("sha256"), QString()},
        {QStringLiteral("url"), QStringLiteral("http://127.0.0.1/x")},
        {QStringLiteral("platform"), currentPlatformKey()},
        {QStringLiteral("state"), QStringLiteral("downloaded")},
        {QStringLiteral("attempts"), 3},
    };
    writePendingMetadata(pending);
    const QString packagePath = QDir(updatesDir()).filePath(QStringLiteral("abandon.dmg"));
    QVERIFY(writeTextFile(packagePath, "pkg"));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath));
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    app.setApplicationVersion(QStringLiteral("2.1.0"));
    cleanTestPaths();
    TestLiveMixUpdate tc;
    const int status = QTest::qExec(&tc, argc, argv);
    cleanTestPaths();
    return status;
}

#include "tst_livemix_update.moc"
