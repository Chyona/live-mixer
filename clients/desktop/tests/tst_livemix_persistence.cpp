// LiveMix 客户端持久化 / 配置 / 恢复类可靠性测试（Qt Test）。
//
// 覆盖：ConfigStore 默认值与迁移、损坏配置回退、原子保存权限、剪映草稿目录探测、
// 缓存清理（含 10 分钟保护期与 24 小时残留任务目录）、SQLite 仓库的 CRUD、
// 外键级联、旧库迁移、ASR 缓存隔离/损坏、崩溃后中断录制与任务的恢复。
// 不修改 LiveMix 源码；只读写测试临时目录与本测试专属的 Qt 标准路径。

#include <QtTest>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#elif defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "core/AppConfig.h"
#include "core/CacheCleaner.h"
#include "core/DraftDirectory.h"
#include "core/ServiceEndpoints.h"
#include "data/ClipTypes.h"
#include "data/MediaRepository.h"
#include "media/RecordingService.h"
#include "model/PromptCatalog.h"

#include "TestIdentity.h"

namespace {


QStringList testStandardPaths()
{
    return {
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation),
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation),
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation),
    };
}

void cleanTestStandardPaths()
{
    for (const QString &path : testStandardPaths()) {
        if (!path.isEmpty() && path.contains(livemixTestOrg())) {
            QDir(path).removeRecursively();
        }
    }
}

class EnvGuard
{
public:
    explicit EnvGuard(const QByteArray &name)
        : m_name(name)
        , m_hadValue(qEnvironmentVariableIsSet(name.constData()))
        , m_value(qgetenv(name.constData()))
    {
    }

    ~EnvGuard()
    {
        if (m_hadValue) {
            qputenv(m_name.constData(), m_value);
        } else {
            qunsetenv(m_name.constData());
        }
    }

    void set(const QByteArray &value) { qputenv(m_name.constData(), value); }
    void unset() { qunsetenv(m_name.constData()); }

private:
    QByteArray m_name;
    bool m_hadValue = false;
    QByteArray m_value;
};

bool writeFile(const QString &path, const QByteArray &data)
{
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

void setFileAge(const QString &path, int minutesAgo)
{
    const QDateTime when =
        QDateTime::currentDateTime().addSecs(-60LL * qMax(0, minutesAgo));
#ifdef Q_OS_UNIX
    const QByteArray encoded = QFile::encodeName(path);
    struct timespec times[2];
    times[0] = { when.toSecsSinceEpoch(), 0 };
    times[1] = { when.toSecsSinceEpoch(), 0 };
    ::utimensat(AT_FDCWD, encoded.constData(), times, 0);
#elif defined(Q_OS_WIN)
    // Windows 上 QFile 不能打开目录，目录时间需要用 FILE_FLAG_BACKUP_SEMANTICS 设置。
    const QString native = QDir::toNativeSeparators(path);
    HANDLE handle = ::CreateFileW(
        reinterpret_cast<LPCWSTR>(native.utf16()), FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        ULARGE_INTEGER ticks;
        ticks.QuadPart =
            static_cast<ULONGLONG>(when.toSecsSinceEpoch() + 11644473600LL) * 10000000ULL;
        FILETIME fileTime{ ticks.LowPart, ticks.HighPart };
        ::SetFileTime(handle, nullptr, &fileTime, &fileTime);
        ::CloseHandle(handle);
    }
#else
    QFile file(path);
    if (file.open(QIODevice::ReadWrite)) {
        file.setFileTime(when, QFileDevice::FileModificationTime);
        file.setFileTime(when, QFileDevice::FileAccessTime);
    }
#endif
}

AsrTranscript sampleTranscript(const QString &text)
{
    AsrTranscript transcript;
    transcript.text = text;
    AsrUtterance utterance;
    utterance.text = text;
    utterance.startMs = 0;
    utterance.endMs = 1200;
    transcript.utterances.append(utterance);
    return transcript;
}

bool ensureSqliteAvailable()
{
    return QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"));
}

struct RawDb
{
    QString connectionName;
    QSqlDatabase db;

    RawDb(const QString &path, const QString &suffix)
        : connectionName(QStringLiteral("raw-%1").arg(suffix))
    {
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        db.setDatabaseName(path);
    }

    ~RawDb()
    {
        if (db.isOpen()) {
            db.close();
        }
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(connectionName);
    }

    bool exec(const QString &sql)
    {
        QSqlQuery query(db);
        return query.exec(sql);
    }
};

QString jsonText(const QJsonObject &object)
{
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

} // namespace

class TestLiveMixPersistence : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();

    // ConfigStore
    void configDefaultsAndNormalization();
    void configMissingFileCreatesDefaults();
    void configRoundTripPersistsAllGroups();
    void configCorruptJsonFallsBackWithoutOverwriting();
    void configMissingSectionsAndWrongTypes();
    void configLegacyMigrations();
    void configSaveFailureReportsError();
    void configDefaultPathHonorsEnvOverride();
    void configEnsureDraftDirectory();
    void serviceEndpointsOverrideAndUrlBuilding();

    // DraftDirectory
    void draftDirectoryMarkersAndConfirmation();
    void draftDirectoryResolveParentsAndChildren();
    void draftDirectoryRejectsInvalidInputs();

    // CacheCleaner
    void cacheCleanerNoOpAndUnderLimit();
    void cacheCleanerDeletesOldestAndRespectsGrace();
    void cacheCleanerStaleJobDirectories();

    // MediaRepository
    void repositoryOpenAndForwardVersionGuard();
    void repositoryClosedOperationsFailGracefully();
    void repositorySourcesAndProbeRoundTrip();
    void repositoryRemoveSourceGuardAndCascade();
    void repositoryRecordingLifecycleAndInterruptedRecovery();
    void repositoryMergeSourcesLifecycle();
    void repositoryClipDraftsAndExportedPath();
    void repositoryClipTasksAndInterruptedRecovery();
    void repositoryClipTaskQueueAndDraftTaskMapping();
    void repositoryActiveClipTaskForSource();
    void repositoryV7ToV8Migration();
    void repositoryPromptCrudAndCatalog();
    void repositoryAsrCacheIsolationAndCorruption();
    void repositoryAsrChunkCache();
    void repositoryOldSchemaMigration();
    void repositoryConcurrentOpenAndPersistence();
    void repositoryConcurrentReadWrite();
    void recordingServiceRejectsDuplicateUri();

private:
    QString m_envOrig;
};

void TestLiveMixPersistence::initTestCase()
{
    QCoreApplication::setOrganizationName(livemixTestOrg());
    QCoreApplication::setApplicationName(livemixTestApp());
    cleanTestStandardPaths();
    m_envOrig = QString::fromLocal8Bit(qgetenv("LIVEMIX_CONFIG_PATH"));
}

void TestLiveMixPersistence::cleanupTestCase()
{
    if (m_envOrig.isEmpty()) {
        qunsetenv("LIVEMIX_CONFIG_PATH");
    } else {
        qputenv("LIVEMIX_CONFIG_PATH", m_envOrig.toUtf8());
    }
    cleanTestStandardPaths();
}

void TestLiveMixPersistence::init()
{
    // 每个用例前清空本测试专属的 Qt 缓存目录，避免相互污染。
    for (const QString &path : testStandardPaths()) {
        if (!path.isEmpty() && path.contains(livemixTestOrg())) {
            QDir(path).removeRecursively();
        }
    }
}

void TestLiveMixPersistence::configDefaultsAndNormalization()
{
    const AppConfig defaults = ConfigStore::defaults();
    QCOMPARE(defaults.version, 1);
    QCOMPARE(defaults.service.apiUrl, QStringLiteral("https://api.jcaigc.cn/v1"));
    QVERIFY(defaults.service.apiKey.isEmpty());
    QVERIFY(!defaults.storage.recordingDir.isEmpty());
    QVERIFY(!defaults.storage.exportDir.isEmpty());
    QVERIFY(defaults.storage.draftDir.isEmpty());
    QVERIFY(!defaults.storage.cacheDir.isEmpty());
    QCOMPARE(defaults.storage.cacheLimitGb, 100);
    QVERIFY(defaults.storage.autoCleanCache);
    QCOMPARE(defaults.recording.format, QStringLiteral("hls"));
    QCOMPARE(defaults.recording.segmentSeconds, 4);
    QVERIFY(defaults.recording.reconnect);
    QCOMPARE(defaults.recording.reconnectDelayMaxSeconds, 5);
    QCOMPARE(defaults.recording.stopTimeoutMs, 8000);
    QCOMPARE(defaults.ai.defaultPrompt, QStringLiteral("默认提示词"));
    QVERIFY(defaults.ai.exportSrt);
    QCOMPARE(defaults.general.theme, QStringLiteral("dark"));
    QVERIFY(defaults.general.errorReporting);
    QVERIFY(defaults.finish.transitions);
    QVERIFY(defaults.finish.sfx);
    QVERIFY(!defaults.finish.bilingualSubtitles);
    QVERIFY(defaults.finish.dedup);
    QVERIFY(defaults.finish.speedAuto);
    QCOMPARE(defaults.finish.fixedSpeed, 1.0);
    QCOMPARE(defaults.finish.maxConcurrentTasks, 1);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConfigStore store(dir.filePath(QStringLiteral("config.json")));
    AppConfig cfg = store.config();
    cfg.service.apiUrl = QStringLiteral("  http://127.0.0.1:1234/v1  ");
    cfg.service.apiKey = QStringLiteral("  test-key  ");
    cfg.storage.recordingDir = QStringLiteral("%1//rec/").arg(dir.path());
    cfg.storage.exportDir = QStringLiteral("%1/exp/").arg(dir.path());
    cfg.storage.draftDir = QStringLiteral("   ");
    cfg.storage.cacheDir = QString();
    cfg.storage.cacheLimitGb = 5000;
    cfg.recording.format = QStringLiteral("mp4");
    cfg.recording.segmentSeconds = 0;
    cfg.recording.reconnectDelayMaxSeconds = 99;
    cfg.recording.stopTimeoutMs = 10;
    cfg.recording.ffmpegPath = QStringLiteral("  /usr/bin/ffmpeg  ");
    cfg.ai.defaultPrompt = QStringLiteral("   ");
    cfg.finish.fixedSpeed = 9.0;
    cfg.finish.maxConcurrentTasks = 99;
    cfg.general.theme = QStringLiteral("light");
    cfg.update.skippedVersion = QStringLiteral("  v2.2.0  ");
    store.setConfig(cfg);

    const AppConfig normalized = store.config();
    QCOMPARE(normalized.version, 6);
    QCOMPARE(normalized.service.apiUrl, QStringLiteral("http://127.0.0.1:1234/v1"));
    QCOMPARE(normalized.service.apiKey, QStringLiteral("test-key"));
    QCOMPARE(normalized.storage.recordingDir, QDir::cleanPath(dir.path() + QStringLiteral("/rec")));
    QCOMPARE(normalized.storage.exportDir, QDir::cleanPath(dir.path() + QStringLiteral("/exp")));
    QVERIFY(normalized.storage.draftDir.isEmpty());
    QVERIFY(!normalized.storage.cacheDir.isEmpty());
    QCOMPARE(normalized.storage.cacheLimitGb, 1000);
    QCOMPARE(normalized.recording.format, QStringLiteral("hls"));
    QCOMPARE(normalized.recording.segmentSeconds, 1);
    QCOMPARE(normalized.recording.reconnectDelayMaxSeconds, 30);
    QCOMPARE(normalized.recording.stopTimeoutMs, 1000);
    QCOMPARE(normalized.recording.ffmpegPath, QStringLiteral("/usr/bin/ffmpeg"));
    QCOMPARE(normalized.ai.defaultPrompt, QStringLiteral("默认提示词"));
    QCOMPARE(normalized.finish.fixedSpeed, 2.0);
    QCOMPARE(normalized.finish.maxConcurrentTasks, 3);
    QCOMPARE(normalized.general.theme, QStringLiteral("dark"));
    QCOMPARE(normalized.update.skippedVersion, QStringLiteral("v2.2.0"));

    // 下界与 system 主题保留。
    AppConfig lower = defaults;
    lower.storage.cacheLimitGb = -3;
    lower.recording.segmentSeconds = 100;
    lower.recording.stopTimeoutMs = 999999;
    lower.finish.fixedSpeed = 0.01;
    lower.finish.maxConcurrentTasks = -5;
    lower.general.theme = QStringLiteral("system");
    store.setConfig(lower);
    QCOMPARE(store.config().storage.cacheLimitGb, 1);
    QCOMPARE(store.config().recording.segmentSeconds, 30);
    QCOMPARE(store.config().recording.stopTimeoutMs, 60000);
    QCOMPARE(store.config().finish.fixedSpeed, 0.5);
    QCOMPARE(store.config().finish.maxConcurrentTasks, 1);
    QCOMPARE(store.config().general.theme, QStringLiteral("system"));
}

void TestLiveMixPersistence::configMissingFileCreatesDefaults()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("nested/config.json"));
    ConfigStore store(path);
    QString error;
    QVERIFY2(store.load(&error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(QFileInfo::exists(path));
    const QJsonObject root =
        QJsonDocument::fromJson(readFile(path)).object();
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 6);
    QVERIFY(root.value(QStringLiteral("service")).isObject());
    QVERIFY(root.value(QStringLiteral("finish")).isObject());

#ifndef Q_OS_WIN
    const QFileDevice::Permissions perms = QFile::permissions(path);
    const QFileDevice::Permissions others = QFileDevice::ReadGroup
        | QFileDevice::WriteGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther
        | QFileDevice::WriteOther | QFileDevice::ExeOther;
    QCOMPARE(perms & others, QFileDevice::Permissions());
    QVERIFY(perms.testFlag(QFileDevice::ReadOwner));
    QVERIFY(perms.testFlag(QFileDevice::WriteOwner));
#endif

    ConfigStore again(path);
    QVERIFY(again.load(&error));
    QCOMPARE(again.config().storage.cacheLimitGb, 100);
}

void TestLiveMixPersistence::configRoundTripPersistsAllGroups()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("config.json"));

    ConfigStore store(path);
    AppConfig cfg = store.config();
    cfg.service.apiUrl = QStringLiteral("http://127.0.0.1:18080/v1");
    cfg.service.apiKey = QStringLiteral("test-key-roundtrip");
    cfg.storage.recordingDir = QStringLiteral("%1/recordings").arg(dir.path());
    cfg.storage.exportDir = QStringLiteral("%1/exports").arg(dir.path());
    cfg.storage.draftDir = QStringLiteral("%1/drafts").arg(dir.path());
    cfg.storage.cacheDir = QStringLiteral("%1/cache").arg(dir.path());
    cfg.storage.cacheLimitGb = 7;
    cfg.storage.autoCleanCache = false;
    cfg.recording.ffmpegPath = QStringLiteral("/opt/ffmpeg");
    cfg.recording.segmentSeconds = 9;
    cfg.recording.reconnect = false;
    cfg.recording.reconnectDelayMaxSeconds = 12;
    cfg.recording.stopTimeoutMs = 15000;
    cfg.ai.defaultPrompt = QStringLiteral("挑出卖点清晰的部分");
    cfg.ai.exportSrt = false;
    cfg.finish.transitions = false;
    cfg.finish.effects = false;
    cfg.finish.filters = false;
    cfg.finish.stickers = false;
    cfg.finish.bgm = false;
    cfg.finish.sfx = false;
    cfg.finish.bilingualSubtitles = true;
    cfg.finish.dedup = false;
    cfg.finish.speedAuto = false;
    cfg.finish.fixedSpeed = 1.35;
    cfg.finish.maxConcurrentTasks = 2;
    cfg.general.theme = QStringLiteral("system");
    cfg.general.launchAtLogin = true;
    cfg.general.minimizeToBackground = true;
    cfg.general.soundOnComplete = false;
    cfg.general.systemNotifications = false;
    cfg.general.errorReporting = false;
    cfg.update.skippedVersion = QStringLiteral("2.3.0");
    store.setConfig(cfg);
    QString error;
    QVERIFY2(store.save(&error), qPrintable(error));

    ConfigStore reloaded(path);
    QVERIFY2(reloaded.load(&error), qPrintable(error));
    const AppConfig &got = reloaded.config();
    QCOMPARE(got.service.apiUrl, cfg.service.apiUrl);
    QCOMPARE(got.service.apiKey, cfg.service.apiKey);
    QCOMPARE(got.storage.recordingDir, cfg.storage.recordingDir);
    QCOMPARE(got.storage.exportDir, cfg.storage.exportDir);
    QCOMPARE(got.storage.draftDir, cfg.storage.draftDir);
    QCOMPARE(got.storage.cacheDir, cfg.storage.cacheDir);
    QCOMPARE(got.storage.cacheLimitGb, 7);
    QCOMPARE(got.storage.autoCleanCache, false);
    QCOMPARE(got.recording.ffmpegPath, cfg.recording.ffmpegPath);
    QCOMPARE(got.recording.segmentSeconds, 9);
    QCOMPARE(got.recording.reconnect, false);
    QCOMPARE(got.recording.reconnectDelayMaxSeconds, 12);
    QCOMPARE(got.recording.stopTimeoutMs, 15000);
    QCOMPARE(got.ai.defaultPrompt, cfg.ai.defaultPrompt);
    QCOMPARE(got.ai.exportSrt, false);
    QCOMPARE(got.finish.transitions, false);
    QCOMPARE(got.finish.effects, false);
    QCOMPARE(got.finish.filters, false);
    QCOMPARE(got.finish.stickers, false);
    QCOMPARE(got.finish.bgm, false);
    QCOMPARE(got.finish.sfx, false);
    QCOMPARE(got.finish.bilingualSubtitles, true);
    QCOMPARE(got.finish.dedup, false);
    QCOMPARE(got.finish.speedAuto, false);
    QCOMPARE(got.finish.fixedSpeed, 1.35);
    QCOMPARE(got.finish.maxConcurrentTasks, 2);
    QCOMPARE(got.general.theme, QStringLiteral("system"));
    QCOMPARE(got.general.launchAtLogin, true);
    QCOMPARE(got.general.minimizeToBackground, true);
    QCOMPARE(got.general.soundOnComplete, false);
    QCOMPARE(got.general.systemNotifications, false);
    QCOMPARE(got.general.errorReporting, false);
    QCOMPARE(got.update.skippedVersion, QStringLiteral("2.3.0"));

    // 重复保存不应留下 .tmp 之类的半成品文件。
    const QStringList leftovers =
        QDir(dir.path()).entryList({QStringLiteral("*.tmp")}, QDir::Files);
    QVERIFY(leftovers.isEmpty());
}

void TestLiveMixPersistence::configCorruptJsonFallsBackWithoutOverwriting()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("config.json"));
    const QByteArray broken = "{ \"version\": 6, \"service\": {";
    QVERIFY(writeFile(path, broken));

    ConfigStore store(path);
    QString error;
    QVERIFY(!store.load(&error));
    QVERIFY(error.contains(QStringLiteral("配置文件格式错误")));
    // 损坏文件必须原样保留，不能被默认值覆盖导致用户配置彻底丢失。
    QCOMPARE(readFile(path), broken);
    QCOMPARE(store.config().service.apiUrl, ConfigStore::defaults().service.apiUrl);
    QCOMPARE(store.config().storage.cacheLimitGb, 100);

    // 合法 JSON 但不是对象（数组/字符串）同样回退默认值。
    QVERIFY(writeFile(path, "[]"));
    ConfigStore arrayStore(path);
    error.clear();
    QVERIFY(!arrayStore.load(&error));
    QVERIFY(!error.isEmpty());

    // 截断在半个 UTF-8 字符中间也要安全回退。
    QByteArray truncated = QByteArray("{\"service\":{\"apiKey\":\"") + QByteArray("\xE4\xB8", 2);
    QVERIFY(writeFile(path, truncated));
    ConfigStore truncatedStore(path);
    QVERIFY(!truncatedStore.load(&error));
    QCOMPARE(truncatedStore.config().service.apiUrl,
             ConfigStore::defaults().service.apiUrl);
}

void TestLiveMixPersistence::configMissingSectionsAndWrongTypes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("config.json"));
    const QJsonObject root{
        {QStringLiteral("version"), 6},
        {QStringLiteral("service"),
         QJsonObject{
             {QStringLiteral("apiUrl"), 123},
             {QStringLiteral("apiKey"), QStringLiteral("  mock-key  ")},
         }},
        {QStringLiteral("storage"),
         QJsonObject{
             {QStringLiteral("cacheLimitGb"), QStringLiteral("not-a-number")},
             {QStringLiteral("autoCleanCache"), QStringLiteral("yes")},
             {QStringLiteral("draftDir"), QStringLiteral("")},
             {QStringLiteral("unknownField"), true},
         }},
        {QStringLiteral("finish"),
         QJsonObject{
             {QStringLiteral("fixedSpeed"), QStringLiteral("fast")},
             {QStringLiteral("bilingualSubtitles"), true},
         }},
        {QStringLiteral("general"), QJsonObject{{QStringLiteral("theme"), 42}}},
    };
    QVERIFY(writeFile(path, QJsonDocument(root).toJson()));

    ConfigStore store(path);
    QString error;
    QVERIFY2(store.load(&error), qPrintable(error));
    const AppConfig &cfg = store.config();
    // 字段类型错误时回退默认值，而不是把配置整体判为损坏。
    QCOMPARE(cfg.service.apiUrl, ConfigStore::defaults().service.apiUrl);
    QCOMPARE(cfg.service.apiKey, QStringLiteral("mock-key"));
    QCOMPARE(cfg.storage.cacheLimitGb, 100);
    QCOMPARE(cfg.storage.autoCleanCache, true);
    QVERIFY(cfg.storage.draftDir.isEmpty() || QDir(cfg.storage.draftDir).isAbsolute());
    QCOMPARE(cfg.finish.fixedSpeed, 1.0);
    QCOMPARE(cfg.finish.bilingualSubtitles, true);
    QCOMPARE(cfg.general.theme, QStringLiteral("dark"));
    QCOMPARE(cfg.recording.segmentSeconds, 4);
    // 其它缺省字段使用默认值。
    QVERIFY(cfg.ai.exportSrt);
}

void TestLiveMixPersistence::configLegacyMigrations()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("config.json"));

    const QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    const QString legacyDraft =
        QDir::cleanPath(QDir(movies.isEmpty() ? QDir::homePath() : movies)
                            .filePath(QStringLiteral("LiveMix/CapDraft")));

    const QJsonObject v1{
        {QStringLiteral("version"), 1},
        {QStringLiteral("storage"),
         QJsonObject{
             {QStringLiteral("cacheLimitGb"), 10},
             {QStringLiteral("draftDir"), legacyDraft},
         }},
        {QStringLiteral("general"), QJsonObject{{QStringLiteral("minimizeToBackground"), true}}},
    };
    QVERIFY(writeFile(path, QJsonDocument(v1).toJson()));
    {
        ConfigStore store(path);
        QString error;
        QVERIFY2(store.load(&error), qPrintable(error));
        QCOMPARE(store.config().version, 6);
        QCOMPARE(store.config().storage.cacheLimitGb, 100);
        QCOMPARE(store.config().general.minimizeToBackground, false);
        QVERIFY(store.config().storage.draftDir != legacyDraft);
    }

    // 用户手动改过的缓存上限不能被迁移覆盖；v4 的自定义草稿目录要保留。
    const QString customDraft = dir.filePath(QStringLiteral("custom-draft"));
    const QJsonObject v4{
        {QStringLiteral("version"), 4},
        {QStringLiteral("storage"),
         QJsonObject{
             {QStringLiteral("cacheLimitGb"), 25},
             {QStringLiteral("draftDir"), customDraft},
         }},
        {QStringLiteral("general"), QJsonObject{{QStringLiteral("minimizeToBackground"), true}}},
    };
    QVERIFY(writeFile(path, QJsonDocument(v4).toJson()));
    {
        ConfigStore store(path);
        QString error;
        QVERIFY2(store.load(&error), qPrintable(error));
        QCOMPARE(store.config().storage.cacheLimitGb, 25);
        QCOMPARE(store.config().general.minimizeToBackground, true);
        QCOMPARE(store.config().storage.draftDir, QDir::cleanPath(customDraft));
    }

    // v5/v6 已不再执行旧默认值迁移。
    const QJsonObject v6{
        {QStringLiteral("version"), 6},
        {QStringLiteral("storage"),
         QJsonObject{
             {QStringLiteral("cacheLimitGb"), 10},
             {QStringLiteral("draftDir"), legacyDraft},
         }},
    };
    QVERIFY(writeFile(path, QJsonDocument(v6).toJson()));
    ConfigStore store(path);
    QString error;
    QVERIFY(store.load(&error));
    QCOMPARE(store.config().storage.cacheLimitGb, 10);
    QCOMPARE(store.config().storage.draftDir, QDir::cleanPath(legacyDraft));
}

void TestLiveMixPersistence::configSaveFailureReportsError()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString blocker = dir.filePath(QStringLiteral("blocker"));
    QVERIFY(writeFile(blocker, "not a directory"));

    ConfigStore store(blocker + QStringLiteral("/config.json"));
    QString error;
    QVERIFY(!store.save(&error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("配置目录")) || error.contains(QStringLiteral("配置")));

    // 路径本身是目录：读写都应给出错误而不是崩溃。
    ConfigStore dirStore(dir.path());
    error.clear();
    QVERIFY(!dirStore.save(&error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!dirStore.load(&error));
    QVERIFY(!error.isEmpty());
}

void TestLiveMixPersistence::configDefaultPathHonorsEnvOverride()
{
    EnvGuard guard("LIVEMIX_CONFIG_PATH");
    guard.unset();
    const QString defaultPath = ConfigStore::defaultFilePath();
    QVERIFY(defaultPath.endsWith(QStringLiteral("config.json")));

    guard.set("/tmp/livemix-test-config/../isolated/config.json");
    QCOMPARE(ConfigStore::defaultFilePath(),
             QStringLiteral("/tmp/isolated/config.json"));

    guard.set("/tmp/livemix-custom.json");
    ConfigStore store;
    QCOMPARE(store.filePath(), QStringLiteral("/tmp/livemix-custom.json"));
}

void TestLiveMixPersistence::configEnsureDraftDirectory()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("config.json"));
    ConfigStore store(path);
    AppConfig cfg = store.config();
    const QString configured = dir.filePath(QStringLiteral("draft-root/dir/.."));
    cfg.storage.draftDir = configured;
    store.setConfig(cfg);
    QCOMPARE(store.ensureDraftDirectory(),
             QDir::cleanPath(dir.filePath(QStringLiteral("draft-root"))));

    // 空草稿目录且本机未检测到剪映时返回空字符串，不崩溃。
    AppConfig empty = ConfigStore::defaults();
    empty.storage.draftDir.clear();
    ConfigStore emptyStore(dir.filePath(QStringLiteral("empty.json")));
    emptyStore.setConfig(empty);
    const QString detected = emptyStore.ensureDraftDirectory();
    if (!detected.isEmpty()) {
        QVERIFY(QDir(detected).isAbsolute());
    }
}

void TestLiveMixPersistence::serviceEndpointsOverrideAndUrlBuilding()
{
    QCOMPARE(ServiceEndpoints::capCutMateBaseUrl(),
             QStringLiteral("https://capcut-mate.jcaigc.cn"));
    QCOMPARE(ServiceEndpoints::capCutMateApiPrefix(),
             QStringLiteral("/openapi/capcut-mate/v1"));
    QCOMPARE(ServiceEndpoints::capCutMateUrl(QStringLiteral("create_draft")).toString(),
             QStringLiteral("https://capcut-mate.jcaigc.cn/openapi/capcut-mate/v1/create_draft"));
    QCOMPARE(ServiceEndpoints::assetsApiPrefix(), QStringLiteral("/openapi/assets/v1"));

    EnvGuard guard("LIVEMIX_BACKEND_URL");
    guard.unset();
    QCOMPARE(ServiceEndpoints::gogoshineBaseUrl(), QStringLiteral("https://gogoshine.com"));
    QCOMPARE(ServiceEndpoints::backendApiUrl(QStringLiteral("/openapi/webui/v1/clients/heartbeat")).toString(),
             QStringLiteral("https://gogoshine.com/openapi/webui/v1/clients/heartbeat"));

    guard.set("http://127.0.0.1:18080///");
    QCOMPARE(ServiceEndpoints::gogoshineBaseUrl(), QStringLiteral("http://127.0.0.1:18080"));
    QCOMPARE(ServiceEndpoints::backendApiUrl(QStringLiteral("openapi/webui/v1/clients/heartbeat")).toString(),
             QStringLiteral("http://127.0.0.1:18080/openapi/webui/v1/clients/heartbeat"));
    QCOMPARE(ServiceEndpoints::backendApiUrl(QStringLiteral("/x")).toString(),
             QStringLiteral("http://127.0.0.1:18080/x"));
}

void TestLiveMixPersistence::draftDirectoryMarkersAndConfirmation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QVERIFY(!DraftDirectory::hasJianyingDraftMarkers(QString()));
    QVERIFY(!DraftDirectory::hasJianyingDraftMarkers(dir.path()));
    QVERIFY(!DraftDirectory::isConfirmedJianyingDraftRoot(dir.path()));

    const QString root = dir.filePath(QStringLiteral("com.lveditor.draft"));
    QVERIFY(QDir().mkpath(root));
    QVERIFY(writeFile(root + QStringLiteral("/root_meta_info.json"), "{}"));
    QVERIFY(DraftDirectory::hasJianyingDraftMarkers(root));
    QVERIFY(DraftDirectory::isConfirmedJianyingDraftRoot(root));

    // 只有 .recycle_bin 目录也算草稿根目录。
    const QString recycleRoot = dir.filePath(QStringLiteral("recycle-root"));
    QVERIFY(QDir().mkpath(recycleRoot + QStringLiteral("/.recycle_bin")));
    QVERIFY(DraftDirectory::hasJianyingDraftMarkers(recycleRoot));

    // .recycle_bin 是普通文件时不算。
    const QString fileRoot = dir.filePath(QStringLiteral("file-root"));
    QVERIFY(QDir().mkpath(fileRoot));
    QVERIFY(writeFile(fileRoot + QStringLiteral("/.recycle_bin"), "x"));
    QVERIFY(!DraftDirectory::hasJianyingDraftMarkers(fileRoot));

#ifndef Q_OS_WIN
    const QString readOnly = dir.filePath(QStringLiteral("readonly-root"));
    QVERIFY(QDir().mkpath(readOnly));
    QVERIFY(writeFile(readOnly + QStringLiteral("/root_meta_info.json"), "{}"));
    QVERIFY(QFile::setPermissions(readOnly,
                                  QFile::ReadOwner | QFile::ExeOwner));
    QVERIFY(!DraftDirectory::isConfirmedJianyingDraftRoot(readOnly));
    QVERIFY(QFile::setPermissions(readOnly,
                                  QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
#endif
}

void TestLiveMixPersistence::draftDirectoryResolveParentsAndChildren()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 直接选中根目录。
    const QString root = dir.filePath(QStringLiteral("com.lveditor.draft"));
    QVERIFY(QDir().mkpath(root));
    QVERIFY(writeFile(root + QStringLiteral("/root_meta_info.json"), "{}"));
    QCOMPARE(DraftDirectory::resolveJianyingDraftRoot(root), QDir::cleanPath(root));

    // 选中上级目录（Projects / User Data / JianyingPro / 用户主目录）。
    QCOMPARE(DraftDirectory::resolveJianyingDraftRoot(dir.path()),
             QDir::cleanPath(root));
    const QString projects = dir.filePath(QStringLiteral("Projects"));
    QVERIFY(QDir().mkpath(projects + QStringLiteral("/com.lveditor.draft")));
    QVERIFY(writeFile(projects + QStringLiteral("/com.lveditor.draft/root_meta_info.json"), "{}"));
    QCOMPARE(DraftDirectory::resolveJianyingDraftRoot(projects),
             QDir::cleanPath(projects + QStringLiteral("/com.lveditor.draft")));

    // 选中草稿根目录内部的多层子目录，向上最多查找 4 层。
    const QString deepChild = root + QStringLiteral("/draft-a/sub1/sub2");
    QVERIFY(QDir().mkpath(deepChild));
    QCOMPARE(DraftDirectory::resolveJianyingDraftRoot(deepChild), QDir::cleanPath(root));
    QCOMPARE(DraftDirectory::resolveJianyingDraftRoot(root + QStringLiteral("/draft-a")),
             QDir::cleanPath(root));
    // 只有 root_meta_info.json 的父级结构也能从 JianyingPro 层级向下识别。
    const QString jianying = dir.filePath(
        QStringLiteral("JianyingPro/User Data/Projects/com.lveditor.draft"));
    QVERIFY(QDir().mkpath(jianying));
    QVERIFY(writeFile(jianying + QStringLiteral("/root_meta_info.json"), "{}"));
    QCOMPARE(DraftDirectory::resolveJianyingDraftRoot(dir.filePath(QStringLiteral("JianyingPro"))),
             QDir::cleanPath(jianying));
}

void TestLiveMixPersistence::draftDirectoryRejectsInvalidInputs()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(DraftDirectory::resolveJianyingDraftRoot(QString()).isEmpty());
    QVERIFY(DraftDirectory::resolveJianyingDraftRoot(QStringLiteral("   ")).isEmpty());
    QVERIFY(DraftDirectory::resolveJianyingDraftRoot(dir.filePath(QStringLiteral("missing")))
                .isEmpty());
    QVERIFY(DraftDirectory::resolveJianyingDraftRoot(dir.path()).isEmpty());
}

void TestLiveMixPersistence::cacheCleanerNoOpAndUnderLimit()
{
    const QString cacheLocation =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QVERIFY(!cacheLocation.isEmpty());
    const QString previews = QDir(cacheLocation).filePath(QStringLiteral("previews"));
    QVERIFY(QDir().mkpath(previews));
    const QString file = QDir(previews).filePath(QStringLiteral("old.jpg"));
    QVERIFY(writeFile(file, QByteArray(100, 'x')));
    setFileAge(file, 30);

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());

    const CacheCleaner::CleanupResult noOp =
        CacheCleaner::enforceLimit(workDir.path(), 0);
    QCOMPARE(noOp.totalBytes, qint64(0));
    QCOMPARE(noOp.removedFiles, 0);
    QVERIFY(QFileInfo::exists(file));
    const CacheCleaner::CleanupResult negative =
        CacheCleaner::enforceLimit(workDir.path(), -1);
    QCOMPARE(negative.removedFiles, 0);
    QVERIFY(QFileInfo::exists(file));

    // 未超过上限时不删除，但仍返回统计值。
    const CacheCleaner::CleanupResult under =
        CacheCleaner::enforceLimit(workDir.path(), 1000);
    QVERIFY(under.totalBytes >= 100);
    QCOMPARE(under.removedFiles, 0);
    QCOMPARE(under.freedBytes, qint64(0));
    QVERIFY(QFileInfo::exists(file));
}

void TestLiveMixPersistence::cacheCleanerDeletesOldestAndRespectsGrace()
{
    const QString cacheLocation =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QVERIFY(!cacheLocation.isEmpty());
    const QString previews = QDir(cacheLocation).filePath(QStringLiteral("previews"));
    QVERIFY(QDir().mkpath(previews));

    const QString old1 = QDir(previews).filePath(QStringLiteral("a-old.jpg"));
    const QString old2 = QDir(previews).filePath(QStringLiteral("b-old.jpg"));
    const QString recent = QDir(previews).filePath(QStringLiteral("c-recent.jpg"));
    QVERIFY(writeFile(old1, QByteArray(100, 'a')));
    QVERIFY(writeFile(old2, QByteArray(300, 'b')));
    QVERIFY(writeFile(recent, QByteArray(1000, 'c')));
    setFileAge(old1, 40);
    setFileAge(old2, 20);
    // recent 保持当前时间：处于 10 分钟保护期内，不应被删除。

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    const CacheCleaner::CleanupResult result =
        CacheCleaner::enforceLimit(workDir.path(), 250);
    QCOMPARE(result.totalBytes, qint64(1400));
    QCOMPARE(result.removedFiles, 2);
    QCOMPARE(result.freedBytes, qint64(400));
    QVERIFY(!QFileInfo::exists(old1));
    QVERIFY(!QFileInfo::exists(old2));
    QVERIFY(QFileInfo::exists(recent));

    // 即使只剩保护期内的文件且仍超限，也不能删除正在使用的缓存。
    const CacheCleaner::CleanupResult again =
        CacheCleaner::enforceLimit(workDir.path(), 1);
    QCOMPARE(again.removedFiles, 0);
    QVERIFY(QFileInfo::exists(recent));
}

void TestLiveMixPersistence::cacheCleanerStaleJobDirectories()
{
    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    const QString jobsDir = QDir(workDir.path()).filePath(QStringLiteral("clip-jobs"));

    const QString staleJob = QDir(jobsDir).filePath(QStringLiteral("job-old"));
    QVERIFY(QDir().mkpath(staleJob + QStringLiteral("/sub")));
    const QString staleFile = QDir(staleJob).filePath(QStringLiteral("sub/part.mp4"));
    QVERIFY(writeFile(staleFile, QByteArray(500, 's')));
    setFileAge(staleFile, 60 * 48);
    setFileAge(staleJob + QStringLiteral("/sub"), 60 * 48);
    setFileAge(staleJob, 60 * 48);

    const QString freshJob = QDir(jobsDir).filePath(QStringLiteral("job-new"));
    QVERIFY(QDir().mkpath(freshJob));
    const QString freshFile = QDir(freshJob).filePath(QStringLiteral("part.mp4"));
    QVERIFY(writeFile(freshFile, QByteArray(500, 'f')));

    const CacheCleaner::CleanupResult result =
        CacheCleaner::enforceLimit(workDir.path(), 1);
    // 只统计并清理 24 小时未变更的残留任务目录；正在运行的目录不参与。
    QCOMPARE(result.totalBytes, qint64(500));
    QCOMPARE(result.removedFiles, 1);
    QVERIFY(!QFileInfo::exists(staleFile));
    QVERIFY(!QFileInfo::exists(staleJob));
    // 正在运行的任务目录（最近仍在写入）不得被清理。
    QVERIFY(QFileInfo::exists(freshFile));
    QVERIFY(QFileInfo::exists(freshJob));
}

void TestLiveMixPersistence::repositoryOpenAndForwardVersionGuard()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("livemix.db"));

    MediaRepository repo(path);
    QString error;
    QVERIFY2(repo.open(&error), qPrintable(error));
    QVERIFY(repo.isOpen());
    QCOMPARE(repo.databasePath(), QDir::cleanPath(path));
    // 重复 open 应幂等。
    QVERIFY(repo.open(&error));
    repo.close();
    QVERIFY(!repo.isOpen());
    repo.close();

    // 版本高于客户端支持范围时必须拒绝打开，避免降级写坏新库。
    const QString futurePath = dir.filePath(QStringLiteral("future.db"));
    {
        RawDb raw(futurePath, QStringLiteral("future-create"));
        QVERIFY(raw.db.open());
        QVERIFY(raw.exec(QStringLiteral("PRAGMA user_version = 99")));
    }
    MediaRepository future(futurePath);
    error.clear();
    QVERIFY(!future.open(&error));
    QVERIFY(error.contains(QStringLiteral("高于当前应用支持的版本")));
    QVERIFY(!future.isOpen());

    // 数据库目录无法创建时返回错误。
    const QString blocker = dir.filePath(QStringLiteral("blocker"));
    QVERIFY(writeFile(blocker, "x"));
    MediaRepository bad(blocker + QStringLiteral("/livemix.db"));
    error.clear();
    QVERIFY(!bad.open(&error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!bad.isOpen());
}

void TestLiveMixPersistence::repositoryClosedOperationsFailGracefully()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MediaRepository repo(dir.filePath(QStringLiteral("closed.db")));
    QString error;

    QVERIFY(repo.sources(&error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("尚未打开")));
    MediaSource source = repo.source(1, &error);
    QCOMPARE(source.id, qint64(-1));
    QVERIFY(!error.isEmpty());
    bool found = true;
    error.clear();
    QVERIFY(!repo.loadCachedAsr(1, QStringLiteral("fp"), nullptr, &found, &error));
    QVERIFY(!found);
    error.clear();
    QVERIFY(!repo.saveAsrResult(1, QStringLiteral("fp"), sampleTranscript(QStringLiteral("x")), &error));
    QVERIFY(repo.addPrompt(QStringLiteral("n"), QString(), QString(), &error) < 0);
    error.clear();
    QVERIFY(repo.addClipDraft(ClipDraft(), &error) < 0);
    error.clear();
    QVERIFY(!repo.removeSource(1, &error));
    error.clear();
    QVERIFY(!repo.recoverInterrupted(&error));
    error.clear();
    QVERIFY(!repo.recoverInterruptedClipTasks(&error));
    error.clear();
    QVERIFY(!repo.updateSourceDuration(1, 1000, &error));
    error.clear();
    QVERIFY(!repo.finishRecording(1, 1, SessionStatus::Cancelled,
                                  SourceStatus::Failed, 0, 0, QString(), 0, &error));
}

void TestLiveMixPersistence::repositorySourcesAndProbeRoundTrip()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("sources.db"));
    MediaRepository repo(dbPath);
    QString error;
    QVERIFY2(repo.open(&error), qPrintable(error));

    ProbeInfo probe;
    probe.ok = true;
    probe.durationMs = 12345;
    probe.sizeBytes = 4096;
    probe.json = QStringLiteral("{\"format\":\"mp4\"}");
    const qint64 first = repo.importLocalSource(
        QStringLiteral("本地素材"), dir.filePath(QStringLiteral("video.mp4")),
        QStringLiteral("备注"), probe, &error);
    QVERIFY2(first > 0, qPrintable(error));
    const qint64 second = repo.importLocalSource(
        QStringLiteral("第二条"), dir.filePath(QStringLiteral("two.mp4")),
        QString(), ProbeInfo(), &error);
    QVERIFY(second > first);

    MediaSource source = repo.source(first, &error);
    QCOMPARE(source.id, first);
    QCOMPARE(source.title, QStringLiteral("本地素材"));
    QCOMPARE(source.kind, SourceKind::Local);
    QCOMPARE(source.status, SourceStatus::Ready);
    QCOMPARE(source.durationMs, qint64(12345));
    QCOMPARE(source.sizeBytes, qint64(4096));
    QCOMPARE(source.probeJson, probe.json);
    QCOMPARE(source.note, QStringLiteral("备注"));
    QCOMPARE(source.draftCount, 0);
    QVERIFY(source.isReady());

    // 第二条没有 probe 时按文件实际大小（不存在为 0）落库。
    const MediaSource secondSource = repo.source(second, &error);
    QCOMPARE(secondSource.durationMs, qint64(0));
    QCOMPARE(secondSource.sizeBytes, qint64(0));

    error.clear();
    const MediaSource missing = repo.source(99999, &error);
    QCOMPARE(missing.id, qint64(-1));
    QVERIFY(error.contains(QStringLiteral("未找到源视频")));

    QVERIFY(repo.updateSourceDuration(first, 15000, &error));
    QCOMPARE(repo.source(first, &error).durationMs, qint64(15000));
    QVERIFY(!repo.updateSourceDuration(first, 0, &error));
    QVERIFY(error.contains(QStringLiteral("时长无效")));
    QVERIFY(!repo.updateSourceDuration(99999, 1000, &error));
    QVERIFY(!repo.updateSourceDuration(-1, 1000, &error));

    // 重新打开数据库后数据仍在（WAL 落盘 + 持久化）。
    repo.close();
    MediaRepository reopened(dbPath);
    QVERIFY(reopened.open(&error));
    QCOMPARE(reopened.sources(&error).size(), 2);
    QCOMPARE(reopened.source(first, &error).durationMs, qint64(15000));
    QCOMPARE(reopened.source(first, &error).probeJson, probe.json);
}

void TestLiveMixPersistence::repositoryRemoveSourceGuardAndCascade()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MediaRepository repo(dir.filePath(QStringLiteral("cascade.db")));
    QString error;
    QVERIFY(repo.open(&error));

    const RecordingHandle handle = repo.createRecordingSource(
        QStringLiteral("录制中"), QStringLiteral("http://127.0.0.1/live.m3u8"),
        dir.filePath(QStringLiteral("live/index.m3u8")), 1000,
        QStringLiteral("hls"), &error);
    QVERIFY2(handle.sourceId > 0 && handle.sessionId > 0, qPrintable(error));
    QVERIFY(repo.source(handle.sourceId, &error).isRecording());

    // 录制进行中的素材不允许删除。
    QVERIFY(!repo.removeSource(handle.sourceId, &error));
    QVERIFY(error.contains(QStringLiteral("录制进行中")));

    const qint64 localId = repo.importLocalSource(
        QStringLiteral("本地"), dir.filePath(QStringLiteral("a.mp4")),
        QString(), ProbeInfo(), &error);
    QVERIFY(localId > 0);

    ClipDraft draft;
    draft.sourceId = localId;
    draft.draftId = QStringLiteral("draft-1");
    draft.title = QStringLiteral("切片");
    QVERIFY(repo.addClipDraft(draft, &error) > 0);
    QVERIFY(repo.createClipTask(localId, QStringLiteral("任务"), &error) > 0);
    QVERIFY(repo.saveAsrResult(localId, QStringLiteral("fp"),
                               sampleTranscript(QStringLiteral("缓存")), &error));
    QVERIFY(repo.saveAsrChunk(localId, QStringLiteral("key"),
                              sampleTranscript(QStringLiteral("分片")), &error));

    QVERIFY(repo.removeSource(localId, &error));
    QVERIFY(repo.clipDrafts(localId, &error).isEmpty());
    QVERIFY(repo.clipTasks(&error).isEmpty());
    bool found = true;
    QVERIFY(repo.loadCachedAsr(localId, QStringLiteral("fp"), nullptr, &found, &error));
    QVERIFY(!found);
    QVERIFY(repo.loadCachedAsrChunk(localId, QStringLiteral("key"), nullptr, &found, &error));
    QVERIFY(!found);
    QVERIFY(!repo.removeSource(localId, &error));
    error.clear();
    QVERIFY(!repo.removeSource(99999, &error));
    QVERIFY(error.contains(QStringLiteral("未找到源视频")));
}

void TestLiveMixPersistence::repositoryRecordingLifecycleAndInterruptedRecovery()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("recover.db"));
    qint64 hlsSourceId = -1;
    qint64 mp4SourceId = -1;
    qint64 failedSourceId = -1;
    const QString hlsDir = dir.filePath(QStringLiteral("hls-job"));
    const QString playlist = QDir(hlsDir).filePath(QStringLiteral("index.m3u8"));

    {
        MediaRepository repo(dbPath);
        QString error;
        QVERIFY(repo.open(&error));

        // HLS 录制：播放列表 + 分片，中断后应恢复为 Ready 并按 EXTINF 计算时长。
        QVERIFY(QDir().mkpath(hlsDir));
        QVERIFY(writeFile(playlist, "#EXTM3U\n#EXTINF:1.500,\nseg0.ts\n#EXTINF:2.000,\nseg1.ts\n"));
        QVERIFY(writeFile(QDir(hlsDir).filePath(QStringLiteral("seg0.ts")), QByteArray(100, 'a')));
        QVERIFY(writeFile(QDir(hlsDir).filePath(QStringLiteral("seg1.ts")), QByteArray(200, 'b')));
        hlsSourceId = repo.createRecordingSource(
            QStringLiteral("HLS 中断"), QStringLiteral("http://127.0.0.1/live"),
            playlist, 1000, QStringLiteral("hls"), &error).sourceId;
        QVERIFY(hlsSourceId > 0);

        // MP4 下载：正式文件存在，残留 .part 与 .normalizing.mp4 应被清理。
        const QString mp4Path = dir.filePath(QStringLiteral("download.mp4"));
        QVERIFY(writeFile(mp4Path, QByteArray(300, 'm')));
        QVERIFY(writeFile(mp4Path + QStringLiteral(".part"), QByteArray(10, 'p')));
        QVERIFY(writeFile(mp4Path + QStringLiteral(".normalizing.mp4"), QByteArray(10, 'n')));
        mp4SourceId = repo.createRecordingSource(
            QStringLiteral("MP4 中断"), QStringLiteral("http://127.0.0.1/a.mp4"),
            mp4Path, 1000, QStringLiteral("mp4"), &error).sourceId;
        QVERIFY(mp4SourceId > 0);

        // MP4 下载无正式文件：只留下 .part，应恢复为 Failed 并清理临时文件。
        const QString missingPath = dir.filePath(QStringLiteral("missing.mp4"));
        QVERIFY(writeFile(missingPath + QStringLiteral(".part"), QByteArray(10, 'q')));
        failedSourceId = repo.createRecordingSource(
            QStringLiteral("MP4 失败"), QStringLiteral("http://127.0.0.1/b.mp4"),
            missingPath, 1000, QStringLiteral("mp4"), &error).sourceId;
        QVERIFY(failedSourceId > 0);

        // 正常完成一条录制，恢复流程不能碰它。
        const RecordingHandle normal = repo.createRecordingSource(
            QStringLiteral("正常"), QStringLiteral("http://127.0.0.1/ok"),
            dir.filePath(QStringLiteral("ok.mp4")), 1000,
            QStringLiteral("mp4"), &error);
        QVERIFY(normal.sourceId > 0);
        QVERIFY(repo.finishRecording(normal.sourceId, normal.sessionId,
                                     SessionStatus::Completed, SourceStatus::Ready,
                                     5000, 1024, QString(), 2000, &error));
    }

    // 模拟应用崩溃后重启：新的仓库实例执行恢复。
    {
        MediaRepository repo(dbPath);
        QString error;
        QVERIFY(repo.open(&error));
        QVERIFY(repo.recoverInterrupted(&error));
        // 恢复幂等：再次调用不报错也不改变结果。
        QVERIFY(repo.recoverInterrupted(&error));

        const MediaSource hls = repo.source(hlsSourceId, &error);
        QVERIFY(hls.isReady());
        QCOMPARE(hls.durationMs, qint64(3500));
        QCOMPARE(hls.sizeBytes,
                 qint64(300 + QFileInfo(playlist).size()));
        QVERIFY(hls.errorMessage.contains(QStringLiteral("意外中断")));

        const MediaSource mp4 = repo.source(mp4SourceId, &error);
        QVERIFY(mp4.isReady());
        QCOMPARE(mp4.sizeBytes, qint64(300));
        QVERIFY(mp4.errorMessage.contains(QStringLiteral("下载意外中断")));
        QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("download.mp4"))));

        const MediaSource failed = repo.source(failedSourceId, &error);
        QVERIFY(failed.isFailed());
        QCOMPARE(failed.sizeBytes, qint64(0));
        QVERIFY(failed.errorMessage.contains(QStringLiteral("未生成有效文件")));
        QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("missing.mp4.part"))));

        const QVector<MediaSource> all = repo.sources(&error);
        int readyCount = 0;
        for (const MediaSource &source : all) {
            if (source.title == QStringLiteral("正常")) {
                QVERIFY(source.isReady());
                QCOMPARE(source.durationMs, qint64(5000));
                QCOMPARE(source.errorMessage, QString());
            }
            if (source.isReady()) {
                ++readyCount;
            }
        }
        QCOMPARE(readyCount, 3);
    }
}

void TestLiveMixPersistence::repositoryMergeSourcesLifecycle()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MediaRepository repo(dir.filePath(QStringLiteral("merge.db")));
    QString error;
    QVERIFY2(repo.open(&error), qPrintable(error));

    ProbeInfo probe;
    probe.ok = true;
    probe.durationMs = 5000;
    probe.sizeBytes = 1024;
    probe.json = QStringLiteral("{}");
    const qint64 a = repo.importLocalSource(
        QStringLiteral("素材 A"), dir.filePath(QStringLiteral("a.mp4")), QString(), probe,
        &error);
    const qint64 b = repo.importLocalSource(
        QStringLiteral("素材 B"), dir.filePath(QStringLiteral("b.mp4")), QString(), probe,
        &error);
    const qint64 c = repo.importLocalSource(
        QStringLiteral("素材 C"), dir.filePath(QStringLiteral("c.mp4")), QString(), probe,
        &error);
    QVERIFY(a > 0 && b > 0 && c > 0);

    // 至少 2 段且不能重复。
    QVERIFY(repo.createMergeSource(QStringLiteral("x"), {a}, dir.filePath("m.mp4"), 1000,
                                   &error)
            < 0);
    QVERIFY(error.contains(QStringLiteral("至少")));
    QVERIFY(repo.createMergeSource(QStringLiteral("x"), {a, a}, dir.filePath("m.mp4"),
                                   1000, &error)
            < 0);
    QVERIFY(error.contains(QStringLiteral("重复")));

    const QString mergeOut = dir.filePath(QStringLiteral("merged-ab.mp4"));
    const qint64 merged = repo.createMergeSource(
        QStringLiteral("A + B"), {a, b}, mergeOut, 1000, &error);
    QVERIFY2(merged > 0, qPrintable(error));

    MediaSource mergedSource = repo.source(merged, &error);
    QCOMPARE(mergedSource.mergedFrom, (QVector<qint64>{a, b}));
    QVERIFY(mergedSource.isMerged());
    QVERIFY(mergedSource.isMerging());
    QVERIFY(mergedSource.isRecording());
    QCOMPARE(mergedSource.localPath, mergeOut);

    // 子素材折叠，列表只剩合并素材与 C；子素材仍可按 ID 读取。
    QStringList titles;
    const QVector<MediaSource> listed = repo.sources(&error);
    for (const MediaSource &source : listed) {
        titles.append(source.title);
    }
    QCOMPARE(titles.size(), 2);
    QVERIFY(titles.contains(QStringLiteral("A + B")));
    QVERIFY(titles.contains(QStringLiteral("素材 C")));
    QVERIFY(!titles.contains(QStringLiteral("素材 A")));
    QCOMPARE(repo.source(a, &error).title, QStringLiteral("素材 A"));
    QCOMPARE(repo.source(merged, &error).mergedFrom, (QVector<qint64>{a, b}));

    // 合并中的素材不可删除，子素材也不能再被其它合并占用。
    QVERIFY(!repo.removeSource(merged, &error));
    QVERIFY(error.contains(QStringLiteral("合并进行中")));
    QVERIFY(repo.createMergeSource(QStringLiteral("再次"), {a, c},
                                   dir.filePath("m2.mp4"), 1001, &error)
            < 0);

    // 完成合并后成为普通 ready 素材。
    QVERIFY2(repo.finishMergeSource(merged, 12000, 2048, QStringLiteral("{\"ok\":true}"),
                                    &error),
             qPrintable(error));
    mergedSource = repo.source(merged, &error);
    QVERIFY(mergedSource.isReady());
    QVERIFY(mergedSource.isMerged());
    QCOMPARE(mergedSource.durationMs, qint64(12000));
    QCOMPARE(mergedSource.sizeBytes, qint64(2048));

    // 删除合并结果：只删合并记录，原素材恢复。
    QVERIFY2(repo.removeSource(merged, &error), qPrintable(error));
    QCOMPARE(repo.sources(&error).size(), 3);
    QVERIFY(repo.mergeChildIds(merged, &error).isEmpty());

    // 失败 -> 重试 -> 取消：失败记录保留，取消删除后恢复原素材。
    const qint64 failed = repo.createMergeSource(
        QStringLiteral("A + B 2"), {a, b}, dir.filePath("m3.mp4"), 2000, &error);
    QVERIFY(failed > 0);
    QVERIFY(repo.failMergeSource(failed, QStringLiteral("ffmpeg 失败"), &error));
    QVERIFY(repo.source(failed, &error).isMergeFailed());
    QVERIFY(!repo.source(failed, &error).isReady());
    QVERIFY(repo.restartMergeSource(failed, &error));
    QVERIFY(repo.source(failed, &error).isMerging());
    QVERIFY(repo.discardMergeSource(failed, &error));
    QCOMPARE(repo.sources(&error).size(), 3);

    // 中断恢复：遗留的合并中记录标记为失败，可重试。
    const qint64 interrupted = repo.createMergeSource(
        QStringLiteral("A + B 3"), {a, b}, dir.filePath("m4.mp4"), 3000, &error);
    QVERIFY(interrupted > 0);
    QVERIFY(repo.recoverInterruptedMerges(&error));
    const MediaSource recovered = repo.source(interrupted, &error);
    QVERIFY(recovered.isMergeFailed());
    QVERIFY(recovered.errorMessage.contains(QStringLiteral("中断")));
    QVERIFY(repo.discardMergeSource(interrupted, &error));

    // 嵌套合并：合并结果可继续作为输入；删除外层恢复直接子素材。
    const qint64 inner = repo.createMergeSource(
        QStringLiteral("A + B 4"), {a, b}, dir.filePath("m5.mp4"), 4000, &error);
    QVERIFY(inner > 0);
    QVERIFY(repo.finishMergeSource(inner, 10000, 1500, QString(), &error));
    const qint64 outer = repo.createMergeSource(
        QStringLiteral("AB + C"), {inner, c}, dir.filePath("m6.mp4"), 5000, &error);
    QVERIFY2(outer > 0, qPrintable(error));
    QCOMPARE(repo.sources(&error).size(), 1);
    QCOMPARE(repo.source(outer, &error).mergedFrom, (QVector<qint64>{inner, c}));
    QVERIFY(repo.finishMergeSource(outer, 15000, 2500, QString(), &error));
    QVERIFY(repo.removeSource(outer, &error));
    QStringList restored;
    const QVector<MediaSource> afterRestore = repo.sources(&error);
    for (const MediaSource &source : afterRestore) {
        restored.append(source.title);
    }
    QCOMPARE(restored.size(), 2);
    QVERIFY(restored.contains(QStringLiteral("A + B 4")));
    QVERIFY(restored.contains(QStringLiteral("素材 C")));
    QCOMPARE(repo.source(inner, &error).mergedFrom, (QVector<qint64>{a, b}));
}

void TestLiveMixPersistence::repositoryClipDraftsAndExportedPath()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MediaRepository repo(dir.filePath(QStringLiteral("drafts.db")));
    QString error;
    QVERIFY(repo.open(&error));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), dir.filePath(QStringLiteral("src.mp4")),
        QString(), ProbeInfo(), &error);
    QVERIFY(sourceId > 0);
    const qint64 otherSourceId = repo.importLocalSource(
        QStringLiteral("源2"), dir.filePath(QStringLiteral("src2.mp4")),
        QString(), ProbeInfo(), &error);
    QVERIFY(otherSourceId > 0);

    ClipDraft first;
    first.sourceId = sourceId;
    first.draftId = QStringLiteral("draft-a");
    first.draftUrl = QStringLiteral("https://example.invalid/draft-a");
    first.title = QStringLiteral("标题 A");
    first.description = QStringLiteral("描述 A");
    first.tags = {QStringLiteral("知识"), QStringLiteral("理财")};
    first.sourceStartMs = 1000;
    first.sourceEndMs = 5000;
    first.durationMs = 3900;
    first.createdAtMs = 100000;
    const qint64 firstId = repo.addClipDraft(first, &error);
    QVERIFY2(firstId > 0, qPrintable(error));

    ClipDraft second = first;
    second.draftId = QStringLiteral("draft-b");
    second.title = QStringLiteral("标题 B");
    second.createdAtMs = 200000;
    second.durationMs = -100; // 负值应按 0 保存
    second.tags.clear();
    const qint64 secondId = repo.addClipDraft(second, &error);
    QVERIFY(secondId > firstId);

    ClipDraft other;
    other.sourceId = otherSourceId;
    other.draftId = QStringLiteral("draft-c");
    other.title = QStringLiteral("其它源");
    other.createdAtMs = 300000;
    const qint64 otherId = repo.addClipDraft(other, &error);
    QVERIFY(otherId > 0);

    const QVector<ClipDraft> drafts = repo.clipDrafts(sourceId, &error);
    QCOMPARE(drafts.size(), 2);
    QCOMPARE(drafts.at(0).id, secondId);
    QCOMPARE(drafts.at(1).id, firstId);

    const ClipDraft loaded = repo.clipDraft(firstId, &error);
    QCOMPARE(loaded.title, QStringLiteral("标题 A"));
    QCOMPARE(loaded.description, QStringLiteral("描述 A"));
    QCOMPARE(loaded.tags, QStringList({QStringLiteral("知识"), QStringLiteral("理财")}));
    QCOMPARE(loaded.sourceStartMs, qint64(1000));
    QCOMPARE(loaded.sourceEndMs, qint64(5000));
    QCOMPARE(loaded.durationMs, qint64(3900));
    QCOMPARE(loaded.createdAtMs, qint64(100000));
    QCOMPARE(loaded.draftUrl, first.draftUrl);
    QCOMPARE(repo.clipDraft(secondId, &error).durationMs, qint64(0));
    QCOMPARE(repo.clipDraft(secondId, &error).tags, QStringList());

    QCOMPARE(repo.clipDrafts(-1, &error).size(), 3);
    QCOMPARE(repo.clipDrafts(otherSourceId, &error).size(), 1);
    QCOMPARE(repo.clipDrafts(99999, &error).size(), 0);
    error.clear();
    const ClipDraft missing = repo.clipDraft(99999, &error);
    QCOMPARE(missing.id, qint64(-1));
    QVERIFY(error.contains(QStringLiteral("未找到草稿")));

    QVERIFY(repo.markDraftDownloaded(firstId, dir.filePath(QStringLiteral("draft-a")), &error));
    QCOMPARE(repo.clipDraft(firstId, &error).downloadedPath,
             dir.filePath(QStringLiteral("draft-a")));
    QVERIFY(repo.markDraftExported(firstId, dir.filePath(QStringLiteral("out/a.mp4")), &error));
    QCOMPARE(repo.clipDraft(firstId, &error).exportedPath,
             dir.filePath(QStringLiteral("out/a.mp4")));
    QVERIFY(!repo.markDraftDownloaded(99999, QStringLiteral("x"), &error));
    QVERIFY(!repo.markDraftExported(99999, QStringLiteral("x"), &error));

    // 草稿数反映在源视频的 draftCount 中；导出路径重启后仍可读取。
    QCOMPARE(repo.source(sourceId, &error).draftCount, 2);
    repo.close();
    MediaRepository reopened(dir.filePath(QStringLiteral("drafts.db")));
    QVERIFY(reopened.open(&error));
    QCOMPARE(reopened.clipDraft(firstId, &error).exportedPath,
             dir.filePath(QStringLiteral("out/a.mp4")));
    QCOMPARE(reopened.source(sourceId, &error).draftCount, 2);
}

void TestLiveMixPersistence::repositoryClipTasksAndInterruptedRecovery()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("tasks.db"));
    qint64 runningTask = -1;
    qint64 completedTask = -1;
    qint64 failedTask = -1;

    {
        MediaRepository repo(dbPath);
        QString error;
        QVERIFY(repo.open(&error));
        const qint64 sourceId = repo.importLocalSource(
            QStringLiteral("源"), dir.filePath(QStringLiteral("src.mp4")),
            QString(), ProbeInfo(), &error);
        QVERIFY(sourceId > 0);

        // 不存在的源被外键约束拒绝，不能产生孤儿任务。
        QVERIFY(repo.createClipTask(99999, QStringLiteral("孤儿"), &error) < 0);
        QVERIFY(!error.isEmpty());

        runningTask = repo.createClipTask(sourceId, QStringLiteral("运行中任务"), &error);
        QVERIFY(runningTask > 0);
        const ClipTask created = repo.clipTask(runningTask, &error);
        QCOMPARE(created.status, ClipTaskStatus::Running);
        QCOMPARE(created.message, QStringLiteral("正在准备任务…"));
        QCOMPARE(created.draftCount, 0);

        QVERIFY(repo.updateClipTask(runningTask, 99, 999, QStringLiteral("越界参数"), &error));
        const ClipTask clamped = repo.clipTask(runningTask, &error);
        QCOMPARE(clamped.step, 2);
        QCOMPARE(clamped.progress, 100);
        QCOMPARE(clamped.message, QStringLiteral("越界参数"));
        QVERIFY(repo.updateClipTask(runningTask, -5, -20, QStringLiteral("负数参数"), &error));
        QCOMPARE(repo.clipTask(runningTask, &error).step, 0);
        QCOMPARE(repo.clipTask(runningTask, &error).progress, 0);
        QVERIFY(repo.incrementClipTaskDrafts(runningTask, &error));
        QVERIFY(repo.incrementClipTaskDrafts(runningTask, &error));
        QCOMPARE(repo.clipTask(runningTask, &error).draftCount, 2);

        completedTask = repo.createClipTask(sourceId, QStringLiteral("完成任务"), &error);
        QVERIFY(repo.finishClipTask(completedTask, ClipTaskStatus::Completed,
                                    QStringLiteral("完成"), &error));
        const ClipTask completed = repo.clipTask(completedTask, &error);
        QCOMPARE(completed.status, ClipTaskStatus::Completed);
        QCOMPARE(completed.progress, 100);
        QCOMPARE(completed.step, 2);
        QVERIFY(completed.finishedAtMs > 0);
        // 已结束的任务不能再被更新进度/草稿数。
        QVERIFY(repo.updateClipTask(completedTask, 0, 10, QStringLiteral("忽略"), &error));
        QCOMPARE(repo.clipTask(completedTask, &error).progress, 100);
        QVERIFY(repo.incrementClipTaskDrafts(completedTask, &error));
        QCOMPARE(repo.clipTask(completedTask, &error).draftCount, 0);

        failedTask = repo.createClipTask(sourceId, QStringLiteral("失败任务"), &error);
        QVERIFY(repo.finishClipTask(failedTask, ClipTaskStatus::Failed,
                                    QStringLiteral("出错了"), &error));
        QCOMPARE(repo.clipTask(failedTask, &error).status, ClipTaskStatus::Failed);
        QCOMPARE(repo.clipTask(failedTask, &error).progress, 0);
        error.clear();
        QCOMPARE(repo.clipTask(99999, &error).id, qint64(-1));
        QVERIFY(error.contains(QStringLiteral("未找到任务")));
    }

    {
        MediaRepository repo(dbPath);
        QString error;
        QVERIFY(repo.open(&error));
        const QVector<ClipTask> before = repo.clipTasks(&error);
        QCOMPARE(before.size(), 3);
        QCOMPARE(before.first().id, runningTask); // 运行中排最前

        QVERIFY(repo.recoverInterruptedClipTasks(&error));
        const ClipTask recovered = repo.clipTask(runningTask, &error);
        QCOMPARE(recovered.status, ClipTaskStatus::Failed);
        QCOMPARE(recovered.message, QStringLiteral("应用退出时任务未完成。"));
        QVERIFY(recovered.finishedAtMs > 0);
        QCOMPARE(repo.clipTask(completedTask, &error).status, ClipTaskStatus::Completed);
        QCOMPARE(repo.clipTask(failedTask, &error).message, QStringLiteral("出错了"));

        // 再次调用不会改动已恢复的任务。
        const qint64 finishedAt = recovered.finishedAtMs;
        QVERIFY(repo.recoverInterruptedClipTasks(&error));
        // updateClipTask 对不存在的 id 也返回 true（SQL 无报错），但不会新建记录。
        QVERIFY(repo.updateClipTask(99999, 1, 50, QStringLiteral("x"), &error));
        QCOMPARE(repo.clipTask(runningTask, &error).finishedAtMs, finishedAt);
        QCOMPARE(repo.clipTask(99999, &error).id, qint64(-1));
    }
}

void TestLiveMixPersistence::repositoryActiveClipTaskForSource()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MediaRepository repo(dir.filePath(QStringLiteral("active-task.db")));
    QString error;
    QVERIFY2(repo.open(&error), qPrintable(error));

    const qint64 sourceA = repo.importLocalSource(
        QStringLiteral("源A"), dir.filePath(QStringLiteral("a.mp4")),
        QString(), ProbeInfo(), &error);
    const qint64 sourceB = repo.importLocalSource(
        QStringLiteral("源B"), dir.filePath(QStringLiteral("b.mp4")),
        QString(), ProbeInfo(), &error);
    QVERIFY(sourceA > 0);
    QVERIFY(sourceB > 0);

    // 没有任务时返回无效任务，不视为错误。
    error.clear();
    QCOMPARE(repo.activeClipTaskForSource(sourceA, &error).id, qint64(-1));
    QVERIFY(error.isEmpty());

    const qint64 queuedA1 = repo.createClipTaskWithOptions(
        sourceA, QStringLiteral("A1"), QStringLiteral("{}"), ClipTaskStatus::Queued,
        &error);
    const qint64 queuedA2 = repo.createClipTaskWithOptions(
        sourceA, QStringLiteral("A2"), QStringLiteral("{}"), ClipTaskStatus::Queued,
        &error);
    const qint64 queuedB = repo.createClipTaskWithOptions(
        sourceB, QStringLiteral("B1"), QStringLiteral("{}"), ClipTaskStatus::Queued,
        &error);
    QVERIFY(queuedA1 > 0);
    QVERIFY(queuedA2 > 0);
    QVERIFY(queuedB > 0);

    // 多个排队任务时取最早入队的。
    ClipTask active = repo.activeClipTaskForSource(sourceA, &error);
    QCOMPARE(active.id, queuedA1);
    QCOMPARE(active.status, ClipTaskStatus::Queued);

    // 同源有运行中任务时优先返回运行中任务。
    QVERIFY(repo.markClipTaskRunning(queuedA2, &error));
    active = repo.activeClipTaskForSource(sourceA, &error);
    QCOMPARE(active.id, queuedA2);
    QCOMPARE(active.status, ClipTaskStatus::Running);

    // 运行中任务结束后回退到仍在排队的任务。
    QVERIFY(repo.finishClipTask(queuedA2, ClipTaskStatus::Completed,
                                QStringLiteral("完成"), &error));
    active = repo.activeClipTaskForSource(sourceA, &error);
    QCOMPARE(active.id, queuedA1);
    QCOMPARE(active.status, ClipTaskStatus::Queued);

    // 排队任务取消后该源无活跃任务；其它源不受影响。
    QVERIFY(repo.removeQueuedClipTask(queuedA1, &error));
    QCOMPARE(repo.activeClipTaskForSource(sourceA, &error).id, qint64(-1));
    QCOMPARE(repo.activeClipTaskForSource(sourceB, &error).id, queuedB);
    QCOMPARE(repo.activeClipTaskForSource(99999, &error).id, qint64(-1));
}

void TestLiveMixPersistence::repositoryClipTaskQueueAndDraftTaskMapping()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MediaRepository repo(dir.filePath(QStringLiteral("queue.db")));
    QString error;
    QVERIFY2(repo.open(&error), qPrintable(error));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), dir.filePath(QStringLiteral("src.mp4")),
        QString(), ProbeInfo(), &error);
    QVERIFY(sourceId > 0);

    // 初始状态只允许 queued / running。
    QVERIFY(repo.createClipTaskWithOptions(sourceId, QStringLiteral("非法"),
                                           QStringLiteral("{}"),
                                           ClipTaskStatus::Completed, &error) < 0);
    QVERIFY(!error.isEmpty());

    const QString options1 = QStringLiteral(R"({"promptLabel":"P1","targetClipCount":2})");
    const QString options2 = QStringLiteral(R"({"promptLabel":"P2"})");
    const qint64 queuedA = repo.createClipTaskWithOptions(
        sourceId, QStringLiteral("排队A"), options1, ClipTaskStatus::Queued, &error);
    QVERIFY2(queuedA > 0, qPrintable(error));
    const qint64 queuedB = repo.createClipTaskWithOptions(
        sourceId, QStringLiteral("排队B"), options2, ClipTaskStatus::Queued, &error);
    QVERIFY2(queuedB > queuedA, qPrintable(error));

    const ClipTask stored = repo.clipTask(queuedA, &error);
    QCOMPARE(stored.status, ClipTaskStatus::Queued);
    QVERIFY(stored.isQueued());
    QVERIFY(!stored.isRunning());
    QCOMPARE(stored.optionsJson, options1);
    QVERIFY(stored.message.contains(QStringLiteral("排队")));
    QCOMPARE(stored.step, 0);
    QCOMPARE(stored.progress, 0);

    QVector<ClipTask> queued = repo.queuedClipTasks(&error);
    QCOMPARE(queued.size(), 2);
    QCOMPARE(queued.at(0).id, queuedA);
    QCOMPARE(queued.at(1).id, queuedB);
    QCOMPARE(queued.at(0).optionsJson, options1);
    QCOMPARE(queued.at(1).optionsJson, options2);

    // queued → running 后自动从排队列表移除；重复启动被拒绝。
    QVERIFY2(repo.markClipTaskRunning(queuedA, &error), qPrintable(error));
    const ClipTask running = repo.clipTask(queuedA, &error);
    QCOMPARE(running.status, ClipTaskStatus::Running);
    QCOMPARE(running.message, QStringLiteral("正在准备任务…"));
    QCOMPARE(running.optionsJson, options1);
    error.clear();
    QVERIFY(!repo.markClipTaskRunning(queuedA, &error));
    QVERIFY(error.contains(QStringLiteral("不在排队状态")));
    queued = repo.queuedClipTasks(&error);
    QCOMPARE(queued.size(), 1);
    QCOMPARE(queued.at(0).id, queuedB);

    // 运行中任务可更新进度，但不能被当作排队任务删除。
    QVERIFY(repo.updateClipTask(queuedA, 1, 55, QStringLiteral("AI 选片中"), &error));
    QCOMPARE(repo.clipTask(queuedA, &error).step, 1);
    QCOMPARE(repo.clipTask(queuedA, &error).progress, 55);
    QVERIFY(!repo.removeQueuedClipTask(queuedA, &error));
    QVERIFY(error.contains(QStringLiteral("只能取消排队")));
    error.clear();
    QVERIFY(repo.removeQueuedClipTask(queuedB, &error));
    QCOMPARE(repo.clipTask(queuedB, &error).id, qint64(-1));
    error.clear();
    QVERIFY(!repo.removeQueuedClipTask(queuedB, &error));
    QVERIFY(!error.isEmpty());

    // 草稿按任务归属过滤；旧草稿 task_id=-1 不混入任何任务。
    const qint64 anotherTask = repo.createClipTaskWithOptions(
        sourceId, QStringLiteral("另一任务"), QStringLiteral("{}"),
        ClipTaskStatus::Running, &error);
    QVERIFY(anotherTask > 0);
    ClipDraft draft1;
    draft1.sourceId = sourceId;
    draft1.taskId = queuedA;
    draft1.draftId = QStringLiteral("d1");
    draft1.title = QStringLiteral("任务A草稿1");
    draft1.createdAtMs = 1000;
    const qint64 draft1Id = repo.addClipDraft(draft1, &error);
    QVERIFY2(draft1Id > 0, qPrintable(error));
    ClipDraft draft2 = draft1;
    draft2.taskId = queuedA;
    draft2.draftId = QStringLiteral("d2");
    draft2.title = QStringLiteral("任务A草稿2");
    draft2.createdAtMs = 2000;
    const qint64 draft2Id = repo.addClipDraft(draft2, &error);
    QVERIFY(draft2Id > 0);
    ClipDraft draftOther = draft1;
    draftOther.taskId = anotherTask;
    draftOther.draftId = QStringLiteral("d3");
    draftOther.title = QStringLiteral("另一任务草稿");
    draftOther.createdAtMs = 1500;
    const qint64 draftOtherId = repo.addClipDraft(draftOther, &error);
    QVERIFY(draftOtherId > 0);
    ClipDraft legacyDraft = draft1;
    legacyDraft.taskId = -1;
    legacyDraft.draftId = QStringLiteral("legacy");
    legacyDraft.title = QStringLiteral("旧草稿");
    legacyDraft.createdAtMs = 3000;
    QVERIFY(repo.addClipDraft(legacyDraft, &error) > 0);

    const QVector<ClipDraft> taskDrafts = repo.clipDraftsForTask(queuedA, &error);
    QCOMPARE(taskDrafts.size(), 2);
    QCOMPARE(taskDrafts.at(0).id, draft2Id);
    QCOMPARE(taskDrafts.at(1).id, draft1Id);
    QCOMPARE(taskDrafts.at(0).taskId, queuedA);
    const QVector<ClipDraft> otherDrafts = repo.clipDraftsForTask(anotherTask, &error);
    QCOMPARE(otherDrafts.size(), 1);
    QCOMPARE(otherDrafts.at(0).id, draftOtherId);
    QCOMPARE(otherDrafts.at(0).taskId, anotherTask);
    QVERIFY(repo.clipDraftsForTask(999999, &error).isEmpty());
    error.clear();
    QVERIFY(repo.clipDraftsForTask(-1, &error).isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(repo.clipDrafts(sourceId, &error).size(), 4);
    const ClipDraft legacyLoaded = repo.clipDraft(draft1Id, &error);
    QCOMPARE(legacyLoaded.taskId, queuedA);

    // 退出恢复：running → 未完成；queued → 尚未开始可重试；历史记录不受影响。
    const qint64 queuedC = repo.createClipTaskWithOptions(
        sourceId, QStringLiteral("排队C"), QStringLiteral("{}"),
        ClipTaskStatus::Queued, &error);
    QVERIFY(queuedC > 0);
    const qint64 finishedId = repo.createClipTask(sourceId, QStringLiteral("已完成"), &error);
    QVERIFY(repo.finishClipTask(finishedId, ClipTaskStatus::Completed,
                                QStringLiteral("完成"), &error));
    QVERIFY(repo.recoverInterruptedClipTasks(&error));
    const ClipTask recoveredRunning = repo.clipTask(queuedA, &error);
    QCOMPARE(recoveredRunning.status, ClipTaskStatus::Failed);
    QCOMPARE(recoveredRunning.message, QStringLiteral("应用退出时任务未完成。"));
    QVERIFY(recoveredRunning.finishedAtMs > 0);
    const ClipTask recoveredQueued = repo.clipTask(queuedC, &error);
    QCOMPARE(recoveredQueued.status, ClipTaskStatus::Failed);
    QCOMPARE(recoveredQueued.message,
             QStringLiteral("应用退出时任务尚未开始，可重试。"));
    QVERIFY(recoveredQueued.finishedAtMs > 0);
    QCOMPARE(recoveredQueued.optionsJson, QStringLiteral("{}"));
    QCOMPARE(repo.clipTask(finishedId, &error).status, ClipTaskStatus::Completed);
    QCOMPARE(repo.clipTask(anotherTask, &error).status, ClipTaskStatus::Failed);
    QVERIFY(repo.recoverInterruptedClipTasks(&error));
    QCOMPARE(repo.clipTask(queuedC, &error).finishedAtMs,
             recoveredQueued.finishedAtMs);

    // 任务列表排序：running 在最前，queued 其次，随后 failed / completed。
    const qint64 sortRunning = repo.createClipTaskWithOptions(
        sourceId, QStringLiteral("排序运行"), QStringLiteral("{}"),
        ClipTaskStatus::Running, &error);
    const qint64 sortQueued = repo.createClipTaskWithOptions(
        sourceId, QStringLiteral("排序排队"), QStringLiteral("{}"),
        ClipTaskStatus::Queued, &error);
    QVERIFY(sortRunning > 0 && sortQueued > 0);
    const QVector<ClipTask> ordered = repo.clipTasks(&error);
    QCOMPARE(ordered.at(0).id, sortRunning);
    QCOMPARE(ordered.at(1).id, sortQueued);
    QCOMPARE(ordered.first().optionsJson, QStringLiteral("{}"));
}

void TestLiveMixPersistence::repositoryV7ToV8Migration()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("v7.db"));
    {
        RawDb raw(dbPath, QStringLiteral("v7-old"));
        QVERIFY(raw.db.open());
        QVERIFY(raw.exec(QStringLiteral(
            "CREATE TABLE media_sources ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "title TEXT NOT NULL,"
            "source_kind TEXT NOT NULL CHECK (source_kind IN ('online','local')),"
            "source_uri TEXT NOT NULL,"
            "local_path TEXT NOT NULL DEFAULT '',"
            "note TEXT NOT NULL DEFAULT '',"
            "status TEXT NOT NULL CHECK (status IN ('recording','ready','failed')),"
            "duration_ms INTEGER NOT NULL DEFAULT 0,"
            "size_bytes INTEGER NOT NULL DEFAULT 0,"
            "probe_json TEXT NOT NULL DEFAULT '',"
            "error_message TEXT NOT NULL DEFAULT '',"
            "created_at_ms INTEGER NOT NULL,"
            "updated_at_ms INTEGER NOT NULL)")));
        QVERIFY(raw.exec(QStringLiteral(
            "INSERT INTO media_sources (id, title, source_kind, source_uri, local_path,"
            " status, created_at_ms, updated_at_ms)"
            " VALUES (1, '旧源', 'local', '/tmp/old.mp4', '/tmp/old.mp4', 'ready', 100, 100)")));
        // v7 clip_drafts：包含 duration_ms / exported_path，但没有 task_id。
        QVERIFY(raw.exec(QStringLiteral(
            "CREATE TABLE clip_drafts ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "source_id INTEGER NOT NULL,"
            "draft_id TEXT NOT NULL,"
            "draft_url TEXT NOT NULL,"
            "title TEXT NOT NULL DEFAULT '',"
            "description TEXT NOT NULL DEFAULT '',"
            "tags_json TEXT NOT NULL DEFAULT '[]',"
            "source_start_ms INTEGER NOT NULL DEFAULT 0,"
            "source_end_ms INTEGER NOT NULL DEFAULT 0,"
            "duration_ms INTEGER NOT NULL DEFAULT 0,"
            "created_at_ms INTEGER NOT NULL,"
            "downloaded_path TEXT NOT NULL DEFAULT '',"
            "exported_path TEXT NOT NULL DEFAULT '')")));
        QVERIFY(raw.exec(QStringLiteral(
            "INSERT INTO clip_drafts (id, source_id, draft_id, draft_url, title,"
            " duration_ms, created_at_ms, exported_path)"
            " VALUES (1, 1, 'old-draft', 'https://example.invalid/old', '旧草稿',"
            " 4321, 500, '/tmp/old-export.mp4')")));
        // v7 clip_tasks：status CHECK 不含 queued，也没有 options_json。
        QVERIFY(raw.exec(QStringLiteral(
            "CREATE TABLE clip_tasks ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "source_id INTEGER NOT NULL,"
            "title TEXT NOT NULL DEFAULT '',"
            "status TEXT NOT NULL CHECK (status IN ('running','completed','failed')),"
            "step INTEGER NOT NULL DEFAULT 0,"
            "progress INTEGER NOT NULL DEFAULT 0,"
            "message TEXT NOT NULL DEFAULT '',"
            "draft_count INTEGER NOT NULL DEFAULT 0,"
            "created_at_ms INTEGER NOT NULL,"
            "updated_at_ms INTEGER NOT NULL,"
            "finished_at_ms INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(raw.exec(QStringLiteral(
            "INSERT INTO clip_tasks (id, source_id, title, status, step, progress,"
            " message, draft_count, created_at_ms, updated_at_ms)"
            " VALUES (1, 1, '旧任务', 'running', 1, 20, '旧进度', 2, 100, 200)")));
        QVERIFY(raw.exec(QStringLiteral("PRAGMA user_version = 7")));
    }

    {
        MediaRepository repo(dbPath);
        QString error;
        QVERIFY2(repo.open(&error), qPrintable(error));

        // 旧任务数据保留，新列 options_json 为空（标记为旧版本任务）。
        const ClipTask oldTask = repo.clipTask(1, &error);
        QCOMPARE(oldTask.status, ClipTaskStatus::Running);
        QCOMPARE(oldTask.title, QStringLiteral("旧任务"));
        QCOMPARE(oldTask.step, 1);
        QCOMPARE(oldTask.progress, 20);
        QCOMPARE(oldTask.message, QStringLiteral("旧进度"));
        QCOMPARE(oldTask.draftCount, 2);
        QVERIFY(oldTask.optionsJson.isEmpty());
        // 旧草稿归属为 -1，其余字段保持不变。
        const ClipDraft oldDraft = repo.clipDraft(1, &error);
        QCOMPARE(oldDraft.taskId, qint64(-1));
        QCOMPARE(oldDraft.title, QStringLiteral("旧草稿"));
        QCOMPARE(oldDraft.durationMs, qint64(4321));
        QCOMPARE(oldDraft.exportedPath, QStringLiteral("/tmp/old-export.mp4"));

        // 重建后的任务表允许 queued 状态与参数快照。
        const qint64 newTask = repo.createClipTaskWithOptions(
            1, QStringLiteral("新排队任务"), QStringLiteral(R"({"promptLabel":"P"})"),
            ClipTaskStatus::Queued, &error);
        QVERIFY2(newTask > 0, qPrintable(error));
        QCOMPARE(repo.clipTask(newTask, &error).status, ClipTaskStatus::Queued);
        QCOMPARE(repo.clipTask(newTask, &error).optionsJson,
                 QStringLiteral(R"({"promptLabel":"P"})"));
        QVERIFY(repo.markClipTaskRunning(newTask, &error));
        QVERIFY(repo.updateClipTask(newTask, 2, 60, QStringLiteral("新进度"), &error));

        // 新草稿可以记录任务归属并按任务过滤。
        ClipDraft newDraft;
        newDraft.sourceId = 1;
        newDraft.taskId = newTask;
        newDraft.draftId = QStringLiteral("new-draft");
        newDraft.title = QStringLiteral("新草稿");
        newDraft.createdAtMs = 900;
        QVERIFY2(repo.addClipDraft(newDraft, &error) > 0, qPrintable(error));
        const QVector<ClipDraft> taskDrafts = repo.clipDraftsForTask(newTask, &error);
        QCOMPARE(taskDrafts.size(), 1);
        QCOMPARE(taskDrafts.at(0).taskId, newTask);
        QCOMPARE(taskDrafts.at(0).title, QStringLiteral("新草稿"));
        // 旧任务仍可正常结束并保留历史。
        QVERIFY(repo.finishClipTask(1, ClipTaskStatus::Completed,
                                    QStringLiteral("旧任务完成"), &error));
        QCOMPARE(repo.clipTask(1, &error).status, ClipTaskStatus::Completed);
        QCOMPARE(repo.clipTask(1, &error).optionsJson, QString());
        QVERIFY(repo.recoverInterruptedClipTasks(&error));
        QCOMPARE(repo.clipTask(newTask, &error).status, ClipTaskStatus::Failed);
        QCOMPARE(repo.clipTask(newTask, &error).message,
                 QStringLiteral("应用退出时任务未完成。"));
    }

    RawDb raw(dbPath, QStringLiteral("v7-check"));
    QVERIFY(raw.db.open());
    QSqlQuery versionQuery(raw.db);
    QVERIFY(versionQuery.exec(QStringLiteral("PRAGMA user_version")));
    QVERIFY(versionQuery.next());
    QCOMPARE(versionQuery.value(0).toInt(), 9);
    QSqlQuery columns(raw.db);
    QVERIFY(columns.exec(QStringLiteral("PRAGMA table_info(clip_tasks)")));
    bool hasOptions = false;
    while (columns.next()) {
        if (columns.value(1).toString() == QLatin1String("options_json")) {
            hasOptions = true;
        }
    }
    QVERIFY(hasOptions);
    QSqlQuery draftColumns(raw.db);
    QVERIFY(draftColumns.exec(QStringLiteral("PRAGMA table_info(clip_drafts)")));
    bool hasTaskId = false;
    while (draftColumns.next()) {
        if (draftColumns.value(1).toString() == QLatin1String("task_id")) {
            hasTaskId = true;
        }
    }
    QVERIFY(hasTaskId);
    // 重建后的表满足 queued 状态 CHECK 约束。
    QVERIFY(raw.exec(QStringLiteral(
        "INSERT INTO clip_tasks (source_id, title, status, created_at_ms, updated_at_ms,"
        " options_json) VALUES (1, '直接插入排队', 'queued', 1, 1, '')")));
}

void TestLiveMixPersistence::repositoryPromptCrudAndCatalog()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MediaRepository repo(dir.filePath(QStringLiteral("prompts.db")));
    QString error;
    QVERIFY(repo.open(&error));

    QVERIFY(repo.addPrompt(QStringLiteral("   "), QStringLiteral("n"),
                           QStringLiteral("c"), &error) < 0);
    QVERIFY(error.contains(QStringLiteral("名称不能为空")));

    const qint64 first = repo.addPrompt(QStringLiteral("  第一条  "),
                                        QStringLiteral("  备注  "),
                                        QStringLiteral("内容一"), &error);
    QVERIFY(first > 0);
    const qint64 second = repo.addPrompt(QStringLiteral("第二条"), QString(),
                                         QStringLiteral("内容二"), &error);
    QVERIFY(second > first);

    QVector<PromptEntry> prompts = repo.userPrompts(&error);
    QCOMPARE(prompts.size(), 2);
    QCOMPARE(prompts.first().id, second);
    QCOMPARE(prompts.first().summary, QString()); // userPrompts 不填充摘要
    QCOMPARE(prompts.last().id, first);
    QCOMPARE(prompts.last().name, QStringLiteral("第一条"));
    QCOMPARE(prompts.last().note, QStringLiteral("备注"));
    QVERIFY(!prompts.last().builtIn);
    QVERIFY(!prompts.last().editedAt.isEmpty());

    QVERIFY(!repo.updatePrompt(-1, QStringLiteral("x"), QString(), QString(), &error));
    QVERIFY(!repo.updatePrompt(first, QStringLiteral(" "), QString(), QString(), &error));
    QVERIFY(!repo.updatePrompt(99999, QStringLiteral("x"), QString(), QString(), &error));
    QTest::qWait(5);
    QVERIFY(repo.updatePrompt(first, QStringLiteral("改名"), QStringLiteral("新备注"),
                              QStringLiteral("新内容"), &error));
    QCOMPARE(repo.userPrompts(&error).first().id, first);
    QCOMPARE(repo.userPrompts(&error).first().name, QStringLiteral("改名"));

    // PromptCatalog：内置在前、用户在后（按最近编辑倒序），摘要截断到 64 字 + 省略号。
    const QString longContent(80, QChar(0x4E2D));
    QTest::qWait(5);
    QVERIFY(repo.updatePrompt(first, QStringLiteral("改名"), QString(), longContent, &error));
    const QVector<PromptEntry> builtIns = PromptCatalog::builtIns();
    QVERIFY(builtIns.size() >= 1);
    QVERIFY(builtIns.first().builtIn);
    QVERIFY(!builtIns.first().content.isEmpty());

    const QVector<PromptEntry> merged = PromptCatalog::all(&repo, &error);
    QCOMPARE(merged.size(), builtIns.size() + 2);
    for (int i = 0; i < builtIns.size(); ++i) {
        QVERIFY(merged.at(i).builtIn);
    }
    QCOMPARE(merged.at(builtIns.size()).id, first);
    QCOMPARE(merged.at(builtIns.size()).summary,
             QString(64, QChar(0x4E2D)) + QStringLiteral("……"));
    QCOMPARE(merged.last().id, second);

    // 数据库关闭时只返回内置提示词，不报错。
    MediaRepository closedRepo(dir.filePath(QStringLiteral("none.db")));
    QCOMPARE(PromptCatalog::all(&closedRepo, &error).size(), builtIns.size());
    QCOMPARE(PromptCatalog::all(nullptr).size(), builtIns.size());
    QCOMPARE(PromptCatalog::summarize(QStringLiteral("  多个   空白\n字符  ")),
             QStringLiteral("多个 空白 字符"));

    QVERIFY(repo.removePrompt(second, &error));
    QVERIFY(!repo.removePrompt(second, &error));
    QVERIFY(!repo.removePrompt(99999, &error));
    QCOMPARE(repo.userPrompts(&error).size(), 1);
}

void TestLiveMixPersistence::repositoryAsrCacheIsolationAndCorruption()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("asr.db"));
    MediaRepository repo(dbPath);
    QString error;
    QVERIFY(repo.open(&error));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), dir.filePath(QStringLiteral("src.mp4")),
        QString(), ProbeInfo(), &error);
    QVERIFY(sourceId > 0);

    // 不存在的源无法写入缓存（外键约束），避免孤儿缓存。
    QVERIFY(!repo.saveAsrResult(99999, QStringLiteral("fp"),
                                sampleTranscript(QStringLiteral("x")), &error));
    QVERIFY(!error.isEmpty());

    bool found = true;
    error.clear();
    QVERIFY(repo.loadCachedAsr(sourceId, QStringLiteral("fp"), nullptr, &found, &error));
    QVERIFY(!found);
    found = true;
    QVERIFY(repo.hasAsrResult(sourceId, &found, &error));
    QVERIFY(!found);
    found = true;
    QVERIFY(repo.hasAsrResult(99999, &found, &error));
    QVERIFY(!found);
    found = true;
    AsrTranscript missingFull;
    QVERIFY(repo.loadAsrResult(sourceId, &missingFull, &found, &error));
    QVERIFY(!found);
    QVERIFY(missingFull.isEmpty());

    QVERIFY(repo.saveAsrResult(sourceId, QStringLiteral("fp-size-100"),
                               sampleTranscript(QStringLiteral("第一版转写")), &error));
    AsrTranscript loaded;
    found = false;
    QVERIFY(repo.loadCachedAsr(sourceId, QStringLiteral("fp-size-100"), &loaded, &found, &error));
    QVERIFY(found);
    QCOMPARE(loaded.text, QStringLiteral("第一版转写"));
    QCOMPARE(loaded.utterances.size(), 1);
    QCOMPARE(loaded.utterances.first().endMs, qint64(1200));

    // 直播全文导出不校验源文件指纹，始终读取该源最新保存的完整转写稿。
    found = false;
    QVERIFY(repo.hasAsrResult(sourceId, &found, &error));
    QVERIFY(found);
    found = false;
    AsrTranscript full;
    QVERIFY(repo.loadAsrResult(sourceId, &full, &found, &error));
    QVERIFY(found);
    QCOMPARE(full.text, QStringLiteral("第一版转写"));
    QCOMPARE(full.utterances.size(), 1);

    // 源文件指纹变化后缓存失效，不会返回旧结果。
    found = true;
    AsrTranscript stale = sampleTranscript(QStringLiteral("旧值"));
    QVERIFY(repo.loadCachedAsr(sourceId, QStringLiteral("fp-size-200"), &stale, &found, &error));
    QVERIFY(!found);
    QCOMPARE(stale.text, QStringLiteral("旧值"));

    // 同一主键覆盖写入最新指纹。
    QVERIFY(repo.saveAsrResult(sourceId, QStringLiteral("fp-size-200"),
                               sampleTranscript(QStringLiteral("第二版转写")), &error));
    found = false;
    QVERIFY(repo.loadCachedAsr(sourceId, QStringLiteral("fp-size-200"), &loaded, &found, &error));
    QVERIFY(found);
    QCOMPARE(loaded.text, QStringLiteral("第二版转写"));
    found = true;
    QVERIFY(repo.loadCachedAsr(sourceId, QStringLiteral("fp-size-100"), nullptr, &found, &error));
    QVERIFY(!found);

    // 缓存 JSON 损坏时必须当作未命中，而不是把半个对象返回给上层。
    {
        RawDb raw(dbPath, QStringLiteral("corrupt"));
        QVERIFY(raw.db.open());
        QVERIFY(raw.exec(QStringLiteral(
            "UPDATE asr_results SET data_json = '{broken' WHERE source_id = %1")
                               .arg(sourceId)));
    }
    found = true;
    loaded = AsrTranscript();
    QVERIFY(repo.loadCachedAsr(sourceId, QStringLiteral("fp-size-200"), &loaded, &found, &error));
    QVERIFY(!found);
    QVERIFY(loaded.isEmpty());
    found = true;
    full = AsrTranscript();
    QVERIFY(repo.loadAsrResult(sourceId, &full, &found, &error));
    QVERIFY(!found);
    QVERIFY(full.isEmpty());
}

void TestLiveMixPersistence::repositoryAsrChunkCache()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MediaRepository repo(dir.filePath(QStringLiteral("chunks.db")));
    QString error;
    QVERIFY(repo.open(&error));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), dir.filePath(QStringLiteral("src.mp4")),
        QString(), ProbeInfo(), &error);
    const qint64 otherSourceId = repo.importLocalSource(
        QStringLiteral("源2"), dir.filePath(QStringLiteral("src2.mp4")),
        QString(), ProbeInfo(), &error);
    QVERIFY(sourceId > 0 && otherSourceId > 0);

    QVERIFY(!repo.saveAsrChunk(99999, QStringLiteral("key"),
                               sampleTranscript(QStringLiteral("x")), &error));
    QVERIFY(repo.saveAsrChunk(sourceId, QStringLiteral("k1"),
                              sampleTranscript(QStringLiteral("第一片")), &error));
    QVERIFY(repo.saveAsrChunk(sourceId, QStringLiteral("k2"),
                              sampleTranscript(QStringLiteral("第二片")), &error));
    QVERIFY(repo.saveAsrChunk(otherSourceId, QStringLiteral("k1"),
                              sampleTranscript(QStringLiteral("其它源")), &error));

    AsrTranscript transcript;
    bool found = false;
    QVERIFY(repo.loadCachedAsrChunk(sourceId, QStringLiteral("k1"), &transcript, &found, &error));
    QVERIFY(found);
    QCOMPARE(transcript.text, QStringLiteral("第一片"));
    found = false;
    QVERIFY(repo.loadCachedAsrChunk(sourceId, QStringLiteral("k2"), &transcript, &found, &error));
    QVERIFY(found);
    QCOMPARE(transcript.text, QStringLiteral("第二片"));
    found = false;
    QVERIFY(repo.loadCachedAsrChunk(otherSourceId, QStringLiteral("k1"), &transcript, &found, &error));
    QVERIFY(found);
    QCOMPARE(transcript.text, QStringLiteral("其它源"));
    found = true;
    QVERIFY(repo.loadCachedAsrChunk(sourceId, QStringLiteral("missing"), &transcript, &found, &error));
    QVERIFY(!found);

    // 同 key 覆盖更新（失败分片重试后写入新结果）。
    QVERIFY(repo.saveAsrChunk(sourceId, QStringLiteral("k1"),
                              sampleTranscript(QStringLiteral("第一片-重试")), &error));
    found = false;
    QVERIFY(repo.loadCachedAsrChunk(sourceId, QStringLiteral("k1"), &transcript, &found, &error));
    QVERIFY(found);
    QCOMPARE(transcript.text, QStringLiteral("第一片-重试"));

    // 损坏的分片缓存也不能返回半成品。
    {
        RawDb raw(dir.filePath(QStringLiteral("chunks.db")), QStringLiteral("corrupt-chunk"));
        QVERIFY(raw.db.open());
        QVERIFY(raw.exec(QStringLiteral(
            "UPDATE asr_chunks SET data_json = '[]' WHERE cache_key = 'k1' "
            "AND source_id = %1").arg(sourceId)));
    }
    found = true;
    QVERIFY(repo.loadCachedAsrChunk(sourceId, QStringLiteral("k1"), &transcript, &found, &error));
    QVERIFY(!found);
}

void TestLiveMixPersistence::repositoryOldSchemaMigration()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("old.db"));
    {
        RawDb raw(dbPath, QStringLiteral("old-schema"));
        QVERIFY(raw.db.open());
        // 模拟 v2 数据库：clip_drafts 还没有 duration_ms / exported_path 列。
        QVERIFY(raw.exec(QStringLiteral(
            "CREATE TABLE clip_drafts ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "source_id INTEGER NOT NULL,"
            "draft_id TEXT NOT NULL,"
            "draft_url TEXT NOT NULL,"
            "title TEXT NOT NULL DEFAULT '',"
            "description TEXT NOT NULL DEFAULT '',"
            "tags_json TEXT NOT NULL DEFAULT '[]',"
            "source_start_ms INTEGER NOT NULL DEFAULT 0,"
            "source_end_ms INTEGER NOT NULL DEFAULT 0,"
            "created_at_ms INTEGER NOT NULL,"
            "downloaded_path TEXT NOT NULL DEFAULT '')")));
        QVERIFY(raw.exec(QStringLiteral(
            "INSERT INTO clip_drafts (source_id, draft_id, draft_url, title,"
            " source_start_ms, source_end_ms, created_at_ms, downloaded_path)"
            " VALUES (7, 'd1', 'https://example.invalid/d1', '旧草稿',"
            " 1000, 4000, 123456, '')")));
        QVERIFY(raw.exec(QStringLiteral("PRAGMA user_version = 2")));
    }

    MediaRepository repo(dbPath);
    QString error;
    QVERIFY2(repo.open(&error), qPrintable(error));
    const ClipDraft migrated = repo.clipDraft(1, &error);
    QCOMPARE(migrated.id, qint64(1));
    QCOMPARE(migrated.sourceId, qint64(7));
    QCOMPARE(migrated.title, QStringLiteral("旧草稿"));
    QCOMPARE(migrated.durationMs, qint64(3000)); // 由区间长度回填
    QVERIFY(migrated.exportedPath.isEmpty());
    QVERIFY(repo.markDraftExported(1, QStringLiteral("/tmp/out.mp4"), &error));
    QCOMPARE(repo.clipDraft(1, &error).exportedPath, QStringLiteral("/tmp/out.mp4"));

    // 迁移后再次打开应直接通过（user_version 已更新为最新版本）。
    repo.close();
    MediaRepository reopened(dbPath);
    QVERIFY2(reopened.open(&error), qPrintable(error));
    QCOMPARE(reopened.clipDraft(1, &error).durationMs, qint64(3000));
}

void TestLiveMixPersistence::repositoryConcurrentOpenAndPersistence()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("concurrent.db"));
    {
        MediaRepository setup(dbPath);
        QString error;
        QVERIFY(setup.open(&error));
        QVERIFY(setup.importLocalSource(QStringLiteral("初始"),
                                        dir.filePath(QStringLiteral("a.mp4")),
                                        QString(), ProbeInfo(), &error) > 0);
    }

    // 多线程同时以只读查询打开同一数据库：busy_timeout + WAL 下不能失败。
    constexpr int kThreads = 8;
    QVector<int> counts(kThreads, 0);
    QVector<bool> okFlags(kThreads, false);
    QVector<QThread *> threads;
    for (int i = 0; i < kThreads; ++i) {
        QThread *thread = QThread::create([&, i] {
            MediaRepository repo(dbPath);
            QString error;
            if (!repo.open(&error)) {
                return;
            }
            for (int round = 0; round < 10; ++round) {
                QString err;
                const QVector<MediaSource> sources = repo.sources(&err);
                if (!err.isEmpty()) {
                    return;
                }
                counts[i] = sources.size();
            }
            okFlags[i] = true;
            repo.close();
        });
        threads.append(thread);
        thread->start();
    }
    for (QThread *thread : threads) {
        QVERIFY(thread->wait(30000));
        delete thread;
    }
    for (int i = 0; i < kThreads; ++i) {
        QVERIFY2(okFlags.at(i), qPrintable(QStringLiteral("线程 %1 打开/读取失败").arg(i)));
        QCOMPARE(counts.at(i), 1);
    }
}

void TestLiveMixPersistence::repositoryConcurrentReadWrite()
{
    if (!ensureSqliteAvailable()) {
        QSKIP("Qt SQLite 驱动不可用");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("concurrent-rw.db"));
    {
        MediaRepository setup(dbPath);
        QString error;
        QVERIFY2(setup.open(&error), qPrintable(error));
        QVERIFY(setup.importLocalSource(QStringLiteral("初始素材"),
                                        dir.filePath(QStringLiteral("base.mp4")),
                                        QString(), ProbeInfo(), &error) > 0);
    }

    constexpr int kWriters = 4;
    constexpr int kReaders = 4;
    constexpr int kInsertsPerWriter = 5;
    constexpr int kReadRounds = 10;
    QVector<bool> writerOk(kWriters, false);
    QVector<bool> readerOk(kReaders, false);
    QVector<int> insertedIds(kWriters * kInsertsPerWriter, -1);
    QVector<QThread *> threads;

    for (int w = 0; w < kWriters; ++w) {
        QThread *thread = QThread::create([&, w] {
            MediaRepository repo(dbPath);
            QString error;
            if (!repo.open(&error)) {
                return;
            }
            bool ok = true;
            for (int i = 0; i < kInsertsPerWriter; ++i) {
                ProbeInfo probe;
                probe.durationMs = 1000 + i * 100;
                const qint64 id = repo.importLocalSource(
                    QStringLiteral("并发写入-%1-%2").arg(w).arg(i),
                    dir.filePath(QStringLiteral("w%1-%2.mp4").arg(w).arg(i)),
                    QStringLiteral("note"), probe, &error);
                if (id <= 0) {
                    ok = false;
                    break;
                }
                insertedIds[w * kInsertsPerWriter + i] = id;
            }
            writerOk[w] = ok;
            repo.close();
        });
        threads.append(thread);
    }
    for (int r = 0; r < kReaders; ++r) {
        QThread *thread = QThread::create([&, r] {
            MediaRepository repo(dbPath);
            QString error;
            if (!repo.open(&error)) {
                return;
            }
            for (int round = 0; round < kReadRounds; ++round) {
                QString err;
                const QVector<MediaSource> sources = repo.sources(&err);
                if (!err.isEmpty()) {
                    return;
                }
                const MediaSource base = repo.source(1, &err);
                if (!err.isEmpty() || base.id != 1) {
                    return;
                }
            }
            readerOk[r] = true;
            repo.close();
        });
        threads.append(thread);
    }
    for (QThread *thread : threads) {
        thread->start();
    }
    for (QThread *thread : threads) {
        QVERIFY(thread->wait(30000));
        delete thread;
    }
    for (int w = 0; w < kWriters; ++w) {
        QVERIFY2(writerOk.at(w), qPrintable(QStringLiteral("写线程 %1 失败").arg(w)));
    }
    for (int r = 0; r < kReaders; ++r) {
        QVERIFY2(readerOk.at(r), qPrintable(QStringLiteral("读线程 %1 失败").arg(r)));
    }
    const QSet<qint64> uniqueIds(insertedIds.cbegin(), insertedIds.cend());
    QCOMPARE(uniqueIds.size(), kWriters * kInsertsPerWriter);

    MediaRepository verify(dbPath);
    QString error;
    QVERIFY2(verify.open(&error), qPrintable(error));
    const QVector<MediaSource> all = verify.sources(&error);
    QVERIFY(error.isEmpty());
    QCOMPARE(all.size(), 1 + kWriters * kInsertsPerWriter);
    for (const MediaSource &source : all) {
        QVERIFY(!source.title.isEmpty());
        QVERIFY(source.isReady());
    }
}

void TestLiveMixPersistence::recordingServiceRejectsDuplicateUri()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString binDir = dir.filePath(QStringLiteral("bin"));
    QVERIFY(QDir().mkpath(binDir));
#ifdef Q_OS_WIN
    // Windows 无法直接执行 POSIX shell 脚本，使用测试工程编译的最小替身程序。
    const QString helper = QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("fake_ffmpeg.exe"));
    QVERIFY2(QFileInfo::exists(helper), qPrintable(helper));
    for (const QString &name : { QStringLiteral("ffmpeg.exe"), QStringLiteral("ffprobe.exe") }) {
        const QString path = QDir(binDir).filePath(name);
        QVERIFY2(QFile::copy(helper, path), qPrintable(path));
        QVERIFY(QFile::setPermissions(
            path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
#else
    for (const QString &name : { QStringLiteral("ffmpeg"), QStringLiteral("ffprobe") }) {
        const QString path = QDir(binDir).filePath(name);
        QVERIFY(writeFile(path, "#!/bin/sh\nexit 0\n"));
        QVERIFY(QFile::setPermissions(
            path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
#endif
    EnvGuard guard("LIVEMIX_FFMPEG_DIR");
    guard.set(binDir.toUtf8());

    ConfigStore store(dir.filePath(QStringLiteral("config.json")));
    AppConfig cfg = ConfigStore::defaults();
    cfg.storage.recordingDir = dir.filePath(QStringLiteral("recordings"));
    cfg.recording.ffmpegPath.clear();
    store.setConfig(cfg);

    MediaRepository repo(dir.filePath(QStringLiteral("media.db")));
    QString error;
    QVERIFY2(repo.open(&error), qPrintable(error));

    RecordingService service(&store, &repo);

    // 探测中的同地址再次添加：返回已有 pendingId，不发起第二个任务。
    const QString probeUri = QStringLiteral("http://127.0.0.1:9/live/stream.m3u8");
    const RecordingService::StartResult first =
        service.startOnlineRecording(probeUri, QStringLiteral("首次"));
    QVERIFY2(first.ok, qPrintable(first.error));
    QVERIFY(first.pendingId >= 0);
    const RecordingService::StartResult duplicatePending =
        service.startOnlineRecording(probeUri + QStringLiteral("  "),
                                     QStringLiteral("重复"));
    QVERIFY(!duplicatePending.ok);
    QVERIFY(duplicatePending.duplicate);
    QCOMPARE(duplicatePending.pendingId, first.pendingId);
    QVERIFY(duplicatePending.error.contains(QStringLiteral("请勿重复添加")));

    // 不同地址不受影响。
    const RecordingService::StartResult other =
        service.startOnlineRecording(QStringLiteral("http://127.0.0.1:9/live/other.m3u8"));
    QVERIFY2(other.ok, qPrintable(other.error));
    QVERIFY(!other.duplicate);
    QVERIFY(other.pendingId != first.pendingId);

    // 已开始的录制任务同样不允许重复添加。
    const QString rtmpUri = QStringLiteral("rtmp://127.0.0.1:1935/live/demo");
    const RecordingService::StartResult job =
        service.startOnlineRecording(rtmpUri, QStringLiteral("直播"));
    QVERIFY2(job.ok, qPrintable(job.error));
    QVERIFY(job.sourceId >= 0);
    const RecordingService::StartResult duplicateJob =
        service.startOnlineRecording(rtmpUri);
    QVERIFY(!duplicateJob.ok);
    QVERIFY(duplicateJob.duplicate);
    QCOMPARE(duplicateJob.sourceId, job.sourceId);
    QCOMPARE(duplicateJob.pendingId, -1);
    QCOMPARE(repo.sources(&error).size(), 1);
    QVERIFY(error.isEmpty());

    service.stopAllAndWait(3000);
    // 任务结束后同一地址可以再次录制（历史素材不参与去重）。
    const RecordingService::StartResult again = service.startOnlineRecording(rtmpUri);
    QVERIFY2(again.ok, qPrintable(again.error));
    QVERIFY(!again.duplicate);
    QVERIFY(again.sourceId != job.sourceId);
    service.stopAllAndWait(3000);
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    cleanTestStandardPaths();
    TestLiveMixPersistence tc;
    const int status = QTest::qExec(&tc, argc, argv);
    cleanTestStandardPaths();
    return status;
}

#include "tst_livemix_persistence.moc"
