#pragma once

#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace MediaUtils {

// 本地视频导入（源视频库页面、添加弹窗与批量导入共用）。
constexpr qint64 kMaxLocalVideoBytes = 10LL * 1024 * 1024 * 1024;

const QStringList &videoExtensions();
bool isSupportedVideoFile(const QString &path);
QString videoFormatHint();
QString videoFileFilter();

enum class LocalVideoCheck
{
    Ok,
    // 不存在、不是普通文件、不可读或扩展名不受支持。
    Unsupported,
    // 格式受支持，但超过单文件体积上限。
    TooLarge,
};

LocalVideoCheck checkLocalVideoFile(const QString &path);

// Formats milliseconds as MM:SS, or H:MM:SS when the duration reaches an hour.
QString formatDuration(qint64 milliseconds);

// Formats a byte count as KB / MB / GB, matching the download UI.
QString formatByteSize(qint64 bytes);

// True when path is root itself or lives inside root.
bool isWithinDirectory(const QString &root, const QString &path);

// Sums regular files recursively. Returns 0 when the path is missing.
qint64 directorySize(const QString &path);

// 并发安全地递归创建目录。Windows 上多个线程同时对同一尚未创建的共享父目录
// 调用 QDir::mkpath 可能竞争失败（返回 false），这里在进程内串行化并做短重试。
bool ensureDirectory(const QString &path);

// Sums #EXTINF durations in an HLS playlist. Returns 0 when unavailable.
qint64 hlsPlaylistDurationMs(const QString &playlistPath);

// Produces a filesystem-safe single path component, capped at maxLength.
QString sanitizeFileComponent(const QString &value, int maxLength = 48);

enum class ReadAccess
{
    Readable,
    // macOS TCC 拒绝（EPERM/EACCES），常见于其他应用的容器目录或受保护文件夹。
    PermissionDenied,
    NotFound,
    Failed,
};

// 在调用线程对文件做一次只读打开探测并立即关闭，不读取内容。
// 必须在界面线程、响应用户操作时调用：macOS 对受保护位置的首次访问会在这里
// 由系统弹出授权确认并阻塞到用户选择。
ReadAccess probeReadAccess(const QString &path);

// 媒体后端（Qt Multimedia / ffmpeg）错误文本是否表示文件系统权限被拒绝。
bool isPermissionErrorMessage(const QString &message);

} // namespace MediaUtils
