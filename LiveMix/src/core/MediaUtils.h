#pragma once

#include <QString>
#include <QtGlobal>

namespace MediaUtils {

// Formats milliseconds as MM:SS, or H:MM:SS when the duration reaches an hour.
QString formatDuration(qint64 milliseconds);

// Formats a byte count as KB / MB / GB, matching the download UI.
QString formatByteSize(qint64 bytes);

// True when path is root itself or lives inside root.
bool isWithinDirectory(const QString &root, const QString &path);

// Sums regular files recursively. Returns 0 when the path is missing.
qint64 directorySize(const QString &path);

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
