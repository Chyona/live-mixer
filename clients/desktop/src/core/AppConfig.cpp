#include "AppConfig.h"
#include "../services/TelemetryService.h"

#include "DraftDirectory.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

constexpr int kConfigVersion = 6;

// 旧版本的默认缓存上限；升级到 v2 时把仍为该值的配置迁移到新的 100GB 默认。
constexpr int kLegacyCacheLimitGb = 10;

// v4 及更早版本的剪映草稿默认输出目录。v5 起改为自动探测剪映草稿根目录，
// 升级时把这个旧默认值视为「未配置」，重新探测。
QString legacyDraftDirectory()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath();
    }
    return QDir::cleanPath(QDir(dir).filePath(QStringLiteral("LiveMix/CapDraft")));
}

QString moviesDirectory()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath();
    }
    return dir;
}

QString cacheDirectory()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (dir.isEmpty()) {
        dir = QDir(QDir::tempPath()).filePath(QStringLiteral("LiveMix"));
    }
    return dir;
}

// 配置里没有草稿目录时，按平台规则自动探测剪映草稿根目录。
// 找不到时保持为空，导出草稿时再引导用户配置。
bool detectDraftDirectoryIfPossible(AppConfig *config)
{
    if (!config->storage.draftDir.trimmed().isEmpty()) {
        return false;
    }
    const QString detected = DraftDirectory::detectJianyingDraftRoot();
    if (detected.isEmpty()) {
        return false;
    }
    config->storage.draftDir = detected;
    return true;
}

QString stringValue(const QJsonObject &object, const QString &key, const QString &fallback)
{
    const QJsonValue value = object.value(key);
    if (!value.isString()) {
        return fallback;
    }
    const QString text = value.toString().trimmed();
    return text.isEmpty() ? fallback : text;
}

// Like stringValue but preserves an explicitly empty string, which is valid
// for optional values such as the API key.
QString rawStringValue(const QJsonObject &object, const QString &key,
                       const QString &fallback)
{
    const QJsonValue value = object.value(key);
    return value.isString() ? value.toString().trimmed() : fallback;
}

QString pathValue(const QJsonObject &object, const QString &key, const QString &fallback)
{
    const QJsonValue value = object.value(key);
    if (!value.isString() || value.toString().trimmed().isEmpty()) {
        return fallback;
    }
    return QDir::cleanPath(value.toString().trimmed());
}

int intValue(const QJsonObject &object, const QString &key, int fallback)
{
    const QJsonValue value = object.value(key);
    return value.isDouble() ? value.toInt(fallback) : fallback;
}

bool boolValue(const QJsonObject &object, const QString &key, bool fallback)
{
    const QJsonValue value = object.value(key);
    return value.isBool() ? value.toBool() : fallback;
}

double doubleValue(const QJsonObject &object, const QString &key, double fallback)
{
    const QJsonValue value = object.value(key);
    return value.isDouble() ? value.toDouble(fallback) : fallback;
}

QJsonObject toJson(const AppConfig &config)
{
    QJsonObject service;
    service.insert(QStringLiteral("apiUrl"), config.service.apiUrl);
    service.insert(QStringLiteral("apiKey"), config.service.apiKey);

    QJsonObject storage;
    storage.insert(QStringLiteral("recordingDir"), config.storage.recordingDir);
    storage.insert(QStringLiteral("exportDir"), config.storage.exportDir);
    storage.insert(QStringLiteral("draftDir"), config.storage.draftDir);
    storage.insert(QStringLiteral("cacheDir"), config.storage.cacheDir);
    storage.insert(QStringLiteral("cacheLimitGb"), config.storage.cacheLimitGb);
    storage.insert(QStringLiteral("autoCleanCache"), config.storage.autoCleanCache);

    QJsonObject recording;
    recording.insert(QStringLiteral("format"), config.recording.format);
    recording.insert(QStringLiteral("ffmpegPath"), config.recording.ffmpegPath);
    recording.insert(QStringLiteral("segmentSeconds"), config.recording.segmentSeconds);
    recording.insert(QStringLiteral("reconnect"), config.recording.reconnect);
    recording.insert(QStringLiteral("reconnectDelayMaxSeconds"),
                     config.recording.reconnectDelayMaxSeconds);
    recording.insert(QStringLiteral("stopTimeoutMs"), config.recording.stopTimeoutMs);

    QJsonObject ai;
    ai.insert(QStringLiteral("defaultPrompt"), config.ai.defaultPrompt);
    ai.insert(QStringLiteral("exportSrt"), config.ai.exportSrt);

    QJsonObject finish;
    finish.insert(QStringLiteral("transitions"), config.finish.transitions);
    finish.insert(QStringLiteral("effects"), config.finish.effects);
    finish.insert(QStringLiteral("filters"), config.finish.filters);
    finish.insert(QStringLiteral("stickers"), config.finish.stickers);
    finish.insert(QStringLiteral("bgm"), config.finish.bgm);
    finish.insert(QStringLiteral("sfx"), config.finish.sfx);
    finish.insert(QStringLiteral("bilingualSubtitles"),
                  config.finish.bilingualSubtitles);
    finish.insert(QStringLiteral("dedup"), config.finish.dedup);
    finish.insert(QStringLiteral("speedAuto"), config.finish.speedAuto);
    finish.insert(QStringLiteral("fixedSpeed"), config.finish.fixedSpeed);
    finish.insert(QStringLiteral("maxConcurrentTasks"),
                  config.finish.maxConcurrentTasks);

    QJsonObject general;
    general.insert(QStringLiteral("theme"), config.general.theme);
    general.insert(QStringLiteral("launchAtLogin"), config.general.launchAtLogin);
    general.insert(QStringLiteral("minimizeToBackground"),
                   config.general.minimizeToBackground);
    general.insert(QStringLiteral("soundOnComplete"), config.general.soundOnComplete);
    general.insert(QStringLiteral("systemNotifications"),
                   config.general.systemNotifications);
    general.insert(QStringLiteral("errorReporting"), config.general.errorReporting);

    QJsonObject update;
    update.insert(QStringLiteral("skippedVersion"), config.update.skippedVersion);

    QJsonObject root;
    root.insert(QStringLiteral("version"), config.version);
    root.insert(QStringLiteral("service"), service);
    root.insert(QStringLiteral("storage"), storage);
    root.insert(QStringLiteral("recording"), recording);
    root.insert(QStringLiteral("ai"), ai);
    root.insert(QStringLiteral("finish"), finish);
    root.insert(QStringLiteral("general"), general);
    root.insert(QStringLiteral("update"), update);
    return root;
}

} // namespace

ConfigStore::ConfigStore(const QString &filePath)
    : m_filePath(filePath.isEmpty() ? defaultFilePath() : QDir::cleanPath(filePath))
    , m_config(defaults())
{
}

QString ConfigStore::defaultFilePath()
{
    const QString overridePath = qEnvironmentVariable("LIVEMIX_CONFIG_PATH").trimmed();
    if (!overridePath.isEmpty()) {
        return QDir::cleanPath(overridePath);
    }
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("config.json"));
}

AppConfig ConfigStore::defaults()
{
    AppConfig config;
    const QString movies = moviesDirectory();
    config.storage.recordingDir = QDir(movies).filePath(QStringLiteral("LiveMix/Recordings"));
    config.storage.exportDir = QDir(movies).filePath(QStringLiteral("LiveMix/Exports"));
    // 剪映草稿目录不写死默认值：启动时自动探测剪映草稿根目录，
    // 未找到时保持为空，导出草稿时引导用户配置。
    config.storage.draftDir.clear();
    config.storage.cacheDir = cacheDirectory();
    return config;
}

AppConfig ConfigStore::normalized(const AppConfig &config)
{
    AppConfig result = config;
    const AppConfig fallback = defaults();

    result.version = kConfigVersion;
    if (result.storage.recordingDir.trimmed().isEmpty()) {
        result.storage.recordingDir = fallback.storage.recordingDir;
    }
    if (result.storage.exportDir.trimmed().isEmpty()) {
        result.storage.exportDir = fallback.storage.exportDir;
    }
    if (result.storage.cacheDir.trimmed().isEmpty()) {
        result.storage.cacheDir = fallback.storage.cacheDir;
    }
    result.storage.recordingDir = QDir::cleanPath(result.storage.recordingDir);
    result.storage.exportDir = QDir::cleanPath(result.storage.exportDir);
    // 空字符串表示「尚未找到剪映草稿目录」，清理路径时不能写成 "."。
    if (result.storage.draftDir.trimmed().isEmpty()) {
        result.storage.draftDir.clear();
    } else {
        result.storage.draftDir = QDir::cleanPath(result.storage.draftDir);
    }
    result.storage.cacheDir = QDir::cleanPath(result.storage.cacheDir);
    result.storage.cacheLimitGb = qBound(1, result.storage.cacheLimitGb, 1000);

    if (result.recording.format != QLatin1String("hls")) {
        result.recording.format = QStringLiteral("hls");
    }
    result.recording.segmentSeconds = qBound(1, result.recording.segmentSeconds, 30);
    result.recording.reconnectDelayMaxSeconds =
        qBound(1, result.recording.reconnectDelayMaxSeconds, 30);
    result.recording.stopTimeoutMs = qBound(1000, result.recording.stopTimeoutMs, 60000);
    result.recording.ffmpegPath = result.recording.ffmpegPath.trimmed();

    result.service.apiUrl = result.service.apiUrl.trimmed();
    result.service.apiKey = result.service.apiKey.trimmed();

    result.ai.defaultPrompt = result.ai.defaultPrompt.trimmed();
    if (result.ai.defaultPrompt.isEmpty()) {
        result.ai.defaultPrompt = fallback.ai.defaultPrompt;
    }

    result.finish.fixedSpeed = qBound(0.5, result.finish.fixedSpeed, 2.0);
    result.finish.maxConcurrentTasks =
        qBound(1, result.finish.maxConcurrentTasks, 3);

    if (result.general.theme != QLatin1String("system")) {
        result.general.theme = QStringLiteral("dark");
    }
    result.update.skippedVersion = result.update.skippedVersion.trimmed();
    return result;
}

void ConfigStore::setConfig(const AppConfig &config)
{
    m_config = normalized(config);
}

bool ConfigStore::load(QString *error)
{
    m_config = defaults();

    const QFileInfo info(m_filePath);
    QDir().mkpath(info.absolutePath());

    QFile file(m_filePath);
    if (!file.exists()) {
        // 首次启动：先尝试自动识别剪映草稿目录，找不到就保持为空。
        detectDraftDirectoryIfPossible(&m_config);
        return save(error);
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("无法读取配置文件：%1").arg(file.errorString());
        }
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) {
            *error = QStringLiteral("配置文件格式错误：%1").arg(parseError.errorString());
        }
        return false;
    }

    const QJsonObject root = document.object();
    // 缺失 version 的旧配置按 v1 处理。
    const int fileVersion = root.value(QStringLiteral("version")).toInt(1);
    const QJsonObject service = root.value(QStringLiteral("service")).toObject();
    const QJsonObject storage = root.value(QStringLiteral("storage")).toObject();
    const QJsonObject recording = root.value(QStringLiteral("recording")).toObject();
    const QJsonObject ai = root.value(QStringLiteral("ai")).toObject();
    const QJsonObject finish = root.value(QStringLiteral("finish")).toObject();
    const QJsonObject general = root.value(QStringLiteral("general")).toObject();
    const QJsonObject update = root.value(QStringLiteral("update")).toObject();

    AppConfig loaded = defaults();
    loaded.storage.recordingDir =
        pathValue(storage, QStringLiteral("recordingDir"), loaded.storage.recordingDir);
    loaded.storage.exportDir =
        pathValue(storage, QStringLiteral("exportDir"), loaded.storage.exportDir);
    loaded.storage.draftDir =
        pathValue(storage, QStringLiteral("draftDir"), loaded.storage.draftDir);
    // v5 起默认草稿目录改为自动探测剪映草稿根目录。旧版本写入的
    // LiveMix/CapDraft 是当时的默认值，升级时视为未配置并重新探测。
    if (fileVersion < 5 && !loaded.storage.draftDir.trimmed().isEmpty()
        && QDir::cleanPath(loaded.storage.draftDir) == legacyDraftDirectory()) {
        loaded.storage.draftDir.clear();
    }
    loaded.storage.cacheDir =
        pathValue(storage, QStringLiteral("cacheDir"), loaded.storage.cacheDir);
    loaded.storage.cacheLimitGb =
        intValue(storage, QStringLiteral("cacheLimitGb"), loaded.storage.cacheLimitGb);
    // v2 起默认缓存上限提高到 100GB。只迁移仍保留旧默认值的配置，
    // 用户手动改过的数值保持不变。
    if (fileVersion < 2 && loaded.storage.cacheLimitGb == kLegacyCacheLimitGb) {
        loaded.storage.cacheLimitGb = AppConfig{}.storage.cacheLimitGb;
    }
    loaded.storage.autoCleanCache =
        boolValue(storage, QStringLiteral("autoCleanCache"), loaded.storage.autoCleanCache);

    loaded.recording.format =
        stringValue(recording, QStringLiteral("format"), loaded.recording.format);
    loaded.recording.ffmpegPath =
        stringValue(recording, QStringLiteral("ffmpegPath"), QString());
    loaded.recording.segmentSeconds =
        intValue(recording, QStringLiteral("segmentSeconds"), loaded.recording.segmentSeconds);
    loaded.recording.reconnect =
        boolValue(recording, QStringLiteral("reconnect"), loaded.recording.reconnect);
    loaded.recording.reconnectDelayMaxSeconds =
        intValue(recording, QStringLiteral("reconnectDelayMaxSeconds"),
                 loaded.recording.reconnectDelayMaxSeconds);
    loaded.recording.stopTimeoutMs =
        intValue(recording, QStringLiteral("stopTimeoutMs"), loaded.recording.stopTimeoutMs);

    loaded.service.apiUrl =
        rawStringValue(service, QStringLiteral("apiUrl"), loaded.service.apiUrl);
    loaded.service.apiKey =
        rawStringValue(service, QStringLiteral("apiKey"), loaded.service.apiKey);

    loaded.ai.defaultPrompt =
        stringValue(ai, QStringLiteral("defaultPrompt"), loaded.ai.defaultPrompt);
    loaded.ai.exportSrt =
        boolValue(ai, QStringLiteral("exportSrt"), loaded.ai.exportSrt);

    loaded.finish.transitions =
        boolValue(finish, QStringLiteral("transitions"), loaded.finish.transitions);
    loaded.finish.effects =
        boolValue(finish, QStringLiteral("effects"), loaded.finish.effects);
    loaded.finish.filters =
        boolValue(finish, QStringLiteral("filters"), loaded.finish.filters);
    loaded.finish.stickers =
        boolValue(finish, QStringLiteral("stickers"), loaded.finish.stickers);
    loaded.finish.bgm = boolValue(finish, QStringLiteral("bgm"), loaded.finish.bgm);
    loaded.finish.sfx = boolValue(finish, QStringLiteral("sfx"), loaded.finish.sfx);
    loaded.finish.bilingualSubtitles =
        boolValue(finish, QStringLiteral("bilingualSubtitles"),
                  loaded.finish.bilingualSubtitles);
    loaded.finish.dedup =
        boolValue(finish, QStringLiteral("dedup"), loaded.finish.dedup);
    loaded.finish.speedAuto =
        boolValue(finish, QStringLiteral("speedAuto"), loaded.finish.speedAuto);
    loaded.finish.fixedSpeed =
        doubleValue(finish, QStringLiteral("fixedSpeed"), loaded.finish.fixedSpeed);
    loaded.finish.maxConcurrentTasks = intValue(
        finish, QStringLiteral("maxConcurrentTasks"),
        loaded.finish.maxConcurrentTasks);

    loaded.general.theme =
        stringValue(general, QStringLiteral("theme"), loaded.general.theme);
    loaded.general.launchAtLogin =
        boolValue(general, QStringLiteral("launchAtLogin"), loaded.general.launchAtLogin);
    loaded.general.minimizeToBackground = boolValue(
        general, QStringLiteral("minimizeToBackground"), loaded.general.minimizeToBackground);
    // v4 起「关闭窗口时最小化到后台」默认关闭。旧配置里的 true 来自旧默认值，
    // 升级时统一迁移为关闭，确保点击关闭按钮默认直接退出应用。
    if (fileVersion < 4) {
        loaded.general.minimizeToBackground = false;
    }
    loaded.general.soundOnComplete = boolValue(
        general, QStringLiteral("soundOnComplete"), loaded.general.soundOnComplete);
    loaded.general.systemNotifications = boolValue(
        general, QStringLiteral("systemNotifications"), loaded.general.systemNotifications);
    loaded.general.errorReporting = boolValue(
        general, QStringLiteral("errorReporting"), loaded.general.errorReporting);
    loaded.update.skippedVersion = stringValue(
        update, QStringLiteral("skippedVersion"), loaded.update.skippedVersion);

    m_config = normalized(loaded);
    if (detectDraftDirectoryIfPossible(&m_config)) {
        // 自动识别结果立即落盘；探测失败则保持为空，导出时再引导配置。
        QString saveError;
        if (!save(&saveError)) {
            qWarning() << "Failed to persist auto-detected draft directory:" << saveError;
            Telemetry::reportRuntimeError(
                QStringLiteral("persistence"), QStringLiteral("保存草稿目录配置失败"),
                QStringLiteral("path=%1; error=%2").arg(m_filePath, saveError),
                QString(), QStringLiteral("save_config"));
        }
    }
    return true;
}

bool ConfigStore::save(QString *error)
{
    m_config = normalized(m_config);

    const QFileInfo info(m_filePath);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error) {
            *error = QStringLiteral("无法创建配置目录：%1").arg(info.absolutePath());
        }
        return false;
    }

    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("无法写入配置文件：%1").arg(file.errorString());
        }
        return false;
    }
    const QByteArray payload =
        QJsonDocument(toJson(m_config)).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        if (error) {
            *error = QStringLiteral("写入配置文件失败：%1").arg(file.errorString());
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("保存配置文件失败：%1").arg(file.errorString());
        }
        return false;
    }
#ifndef Q_OS_WIN
    // The JSON may contain an API key; keep it private to the current user.
    QFile::setPermissions(m_filePath, QFile::ReadOwner | QFile::WriteOwner);
#endif
    return true;
}

QString ConfigStore::ensureDraftDirectory()
{
    const QString current = m_config.storage.draftDir.trimmed();
    if (!current.isEmpty()) {
        return QDir::cleanPath(current);
    }
    if (!detectDraftDirectoryIfPossible(&m_config)) {
        return QString();
    }
    QString saveError;
    if (!save(&saveError)) {
        qWarning() << "Failed to persist detected draft directory:" << saveError;
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("保存草稿目录配置失败"),
            QStringLiteral("path=%1; error=%2").arg(m_filePath, saveError),
            QString(), QStringLiteral("save_config"));
    }
    return m_config.storage.draftDir;
}
