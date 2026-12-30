#pragma once

#include <QString>

// User preferences only. Business records live in MediaRepository/SQLite.
struct ServiceConfig
{
    QString apiUrl = QStringLiteral("https://api.jcaigc.cn/v1");
    QString apiKey;
};

struct StorageConfig
{
    QString recordingDir;
    QString exportDir;
    QString draftDir;
    QString cacheDir;
    int cacheLimitGb = 100;
    bool autoCleanCache = true;
};

struct RecordingConfig
{
    QString format = QStringLiteral("hls");
    QString ffmpegPath;
    int segmentSeconds = 4;
    bool reconnect = true;
    int reconnectDelayMaxSeconds = 5;
    int stopTimeoutMs = 8000;
};

struct AiConfig
{
    QString defaultPrompt = QStringLiteral("默认提示词");
    bool exportSrt = true;
};

struct GeneralConfig
{
    QString theme = QStringLiteral("dark");
    bool launchAtLogin = false;
    bool minimizeToBackground = false;
    bool soundOnComplete = true;
    bool systemNotifications = true;
    // 自动上报任务失败/异常日志（可在设置中关闭）。
    bool errorReporting = true;
};

struct UpdateConfig
{
    // 用户选择「跳过此版本」后不再自动提示该版本。
    QString skippedVersion;
};

// 成片设置：自动包装开关（含中英文双字幕与平台去重）与视频倍速，
// 应用到之后每次一键成片。
struct FinishConfig
{
    bool transitions = true;
    bool effects = true;
    bool filters = true;
    bool stickers = true;
    bool bgm = true;
    bool sfx = true;
    // 中文字幕下方同步展示英文译文，默认关闭。
    bool bilingualSubtitles = false;
    // 平台去重：重新处理成片以降低与源素材的相似度，默认开启。
    bool dedup = true;
    // true：每条成片在 1.0×–1.5× 之间独立随机取速；false：固定为 fixedSpeed。
    bool speedAuto = true;
    double fixedSpeed = 1.0; // 0.5–2.0
    // 一键成片任务同时运行的上限；其余任务自动排队。默认 1（串行）。
    int maxConcurrentTasks = 1; // 1–3
};

struct AppConfig
{
    int version = 1;
    ServiceConfig service;
    StorageConfig storage;
    RecordingConfig recording;
    AiConfig ai;
    FinishConfig finish;
    GeneralConfig general;
    UpdateConfig update;
};

class ConfigStore
{
public:
    explicit ConfigStore(const QString &filePath = QString());

    QString filePath() const { return m_filePath; }
    const AppConfig &config() const { return m_config; }
    void setConfig(const AppConfig &config);

    // Loads config.json, creating it with defaults when missing. On parse
    // failure the in-memory config falls back to defaults and false is returned.
    bool load(QString *error = nullptr);
    bool save(QString *error = nullptr);

    // 草稿输出目录：已配置时原样返回；为空时重新探测剪映草稿根目录，
    // 探测成功会写入内存配置并持久化。仍找不到返回空字符串。
    QString ensureDraftDirectory();

    static QString defaultFilePath();
    static AppConfig defaults();

private:
    static AppConfig normalized(const AppConfig &config);
    QString m_filePath;
    AppConfig m_config;
};
