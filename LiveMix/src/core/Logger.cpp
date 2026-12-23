#include "Logger.h"

#include <QCoreApplication>
#include <QByteArray>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QStringList>
#include <QtGlobal>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <utility>

#include <cstdint>

namespace {

constexpr int kMaxLogFiles = 30;
constexpr int kMaxMemoryLogBytes = 128 * 1024;
constexpr int kMaxMemoryLogLines = 1500;

QMutex g_mutex;
QFile g_file;
QDate g_fileDate; // Date the current file targets; set even when opening fails.
bool g_openFailed = false;
qint64 g_lastOpenAttemptMs = 0;
bool g_installed = false;
QString g_logDir;
std::deque<QString> g_recentLines;
int g_recentBytes = 0;
std::function<void(const QString &)> g_fatalHook;
constexpr qint64 kOpenRetryIntervalMs = 60 * 1000;

const char *levelName(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:
        return "DEBUG";
    case QtInfoMsg:
        return "INFO";
    case QtWarningMsg:
        return "WARN";
    case QtCriticalMsg:
        return "ERROR";
    case QtFatalMsg:
        return "FATAL";
    }
    return "INFO";
}

QString appLogFolderName()
{
    const QString name = QCoreApplication::applicationName().trimmed();
    return name.isEmpty() ? QStringLiteral("LiveMix Studio") : name;
}

QString logDirectoryPath()
{
    const QString overrideDir = qEnvironmentVariable("LIVEMIX_LOG_DIR").trimmed();
    if (!overrideDir.isEmpty()) {
        return QDir::cleanPath(overrideDir);
    }

#if defined(Q_OS_MACOS)
    // Apple's convention for per-user application log files. The bundle itself
    // is often read-only, so never write inside it.
    const QString home = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
    if (!home.isEmpty()) {
        return QDir(home).filePath(QStringLiteral("Library/Logs/") + appLogFolderName());
    }
#elif defined(Q_OS_WIN)
    // The installer targets Program Files, which is read-only for normal runs.
    const QString appData =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!appData.isEmpty()) {
        return QDir(appData).filePath(QStringLiteral("logs"));
    }
#endif

    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("logs"));
}

QString logFilePathForDate(const QDate &date)
{
    return QDir(g_logDir).filePath(date.toString(QStringLiteral("yyyy-MM-dd"))
                                   + QStringLiteral(".log"));
}

QByteArray formatLine(const QDateTime &time, QtMsgType type,
                      const QMessageLogContext &context, const QString &message)
{
    QString line = time.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    line += QStringLiteral(" [");
    line += QLatin1String(levelName(type));
    line += QStringLiteral("] ");

    if (context.category && qstrcmp(context.category, "default") != 0) {
        line += QLatin1Char('[');
        line += QString::fromUtf8(context.category);
        line += QStringLiteral("] ");
    }

    line += message;
    if (context.file && *context.file) {
        line += QStringLiteral(" (");
        line += QString::fromUtf8(context.file);
        line += QLatin1Char(':');
        line += QString::number(context.line);
        line += QLatin1Char(')');
    }
    line += QLatin1Char('\n');
    return line.toUtf8();
}

// 截取 text 的 UTF-8 前缀，长度不超过 maxBytes 且不截断多字节字符。
QString utf8Prefix(const QString &text, int maxBytes)
{
    const QByteArray utf8 = text.toUtf8();
    if (utf8.size() <= maxBytes) {
        return text;
    }
    int cut = maxBytes;
    // 若截断点落在续字节（10xxxxxx）上，回退到完整字符边界。
    while (cut > 0 && (static_cast<unsigned char>(utf8.at(cut)) & 0xC0) == 0x80) {
        --cut;
    }
    return QString::fromUtf8(utf8.constData(), cut);
}

// Keeps the newest kMaxLogFiles date-named files, deleting older ones.
// Caller must hold g_mutex.
void pruneOldLogFilesLocked()
{
    const QDir dir(g_logDir);
    if (!dir.exists()) {
        return;
    }

    QStringList fileNames;
    const QFileInfoList entries =
        dir.entryInfoList({QStringLiteral("*.log")}, QDir::Files, QDir::NoSort);
    for (const QFileInfo &entry : entries) {
        if (QDate::fromString(entry.completeBaseName(), QStringLiteral("yyyy-MM-dd")).isValid()) {
            fileNames.append(entry.fileName());
        }
    }
    std::sort(fileNames.begin(), fileNames.end());

    while (fileNames.size() > kMaxLogFiles) {
        QFile::remove(dir.filePath(fileNames.takeFirst()));
    }
}

// Caller must hold g_mutex.
bool openLogFileLocked(const QDate &date)
{
    g_fileDate = date;
    if (g_file.isOpen()) {
        g_file.close();
    }
    if (!QDir().mkpath(g_logDir)) {
        return false;
    }
    g_file.setFileName(logFilePathForDate(date));
    if (!g_file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return false;
    }
    pruneOldLogFilesLocked();
    return true;
}

void messageHandler(QtMsgType type, const QMessageLogContext &context,
                    const QString &message)
{
    const QDateTime now = QDateTime::currentDateTime();
    const QByteArray line = formatLine(now, type, context, message);
    const QString lineText = QString::fromUtf8(line);

    {
        QMutexLocker locker(&g_mutex);
        g_recentLines.push_back(lineText);
        g_recentBytes += lineText.size();
        while ((g_recentBytes > kMaxMemoryLogBytes
                || static_cast<int>(g_recentLines.size()) > kMaxMemoryLogLines)
               && g_recentLines.size() > 1) {
            g_recentBytes -= g_recentLines.front().size();
            g_recentLines.pop_front();
        }
    }

    {
        QMutexLocker locker(&g_mutex);
        const QDate today = now.date();
        if (g_fileDate != today) {
            // Date rolled over: close yesterday's file so it is reopened below.
            if (g_file.isOpen()) {
                g_file.close();
            }
            g_fileDate = today;
            g_openFailed = false;
            g_lastOpenAttemptMs = 0;
        }
        const qint64 nowMs = now.toMSecsSinceEpoch();
        if (!g_file.isOpen() && !g_openFailed) {
            g_lastOpenAttemptMs = nowMs;
            if (!openLogFileLocked(today)) {
                g_openFailed = true;
            }
        } else if (!g_file.isOpen() && g_openFailed
                   && nowMs - g_lastOpenAttemptMs >= kOpenRetryIntervalMs) {
            // 日志目录可能因磁盘/权限临时不可写，定期重新尝试以免整段会话丢失日志。
            g_lastOpenAttemptMs = nowMs;
            if (openLogFileLocked(today)) {
                g_openFailed = false;
            }
        }
        if (g_file.isOpen()) {
            const qint64 written = g_file.write(line);
            if (written != line.size() || !g_file.flush()) {
                // 磁盘满或文件被占用：关闭文件，稍后重试，避免静默丢失后续日志。
                g_file.close();
                g_openFailed = true;
                g_lastOpenAttemptMs = now.toMSecsSinceEpoch();
            }
        }
    }

    // Mirror to stderr so logs stay visible when launched from a terminal.
    std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stderr);
    std::fflush(stderr);

    if (type == QtFatalMsg) {
        std::function<void(const QString &)> hook;
        {
            QMutexLocker locker(&g_mutex);
            hook = g_fatalHook;
        }
        if (hook) {
            hook(message);
        }
    }
}

} // namespace

bool Logger::install()
{
    QMutexLocker locker(&g_mutex);
    if (g_installed) {
        return !g_openFailed;
    }

    g_logDir = logDirectoryPath();
    g_fileDate = QDate::currentDate();
    g_openFailed = !openLogFileLocked(g_fileDate);
    g_installed = true;
    qInstallMessageHandler(messageHandler);

    return !g_openFailed;
}

QString Logger::logDirectory()
{
    QMutexLocker locker(&g_mutex);
    return g_logDir;
}

void Logger::setFatalHook(std::function<void(const QString &message)> hook)
{
    QMutexLocker locker(&g_mutex);
    g_fatalHook = std::move(hook);
}

QString Logger::recentLog(int maxBytes)
{
    if (maxBytes <= 0) {
        return QString();
    }
    QMutexLocker locker(&g_mutex);
    QString result;
    int bytes = 0;
    for (auto it = g_recentLines.rbegin(); it != g_recentLines.rend(); ++it) {
        // maxBytes 指 UTF-8 字节数：中文按 3 字节计算，避免上报时超出服务端限制。
        const int lineBytes = it->toUtf8().size();
        if (bytes + lineBytes > maxBytes) {
            if (result.isEmpty()) {
                result = utf8Prefix(*it, maxBytes);
            }
            break;
        }
        result.prepend(*it);
        bytes += lineBytes;
    }
    return result;
}
