#include "MediaUtils.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QTextStream>
#include <QThread>

#ifndef Q_OS_WIN
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace MediaUtils {

const QStringList &videoExtensions()
{
    static const QStringList extensions = {
        QStringLiteral("mp4"),  QStringLiteral("mov"),  QStringLiteral("mkv"),
        QStringLiteral("flv"),  QStringLiteral("ts"),   QStringLiteral("m2ts"),
        QStringLiteral("avi"),  QStringLiteral("webm"), QStringLiteral("m4v"),
        QStringLiteral("mpg"),  QStringLiteral("mpeg"), QStringLiteral("wmv"),
        QStringLiteral("3gp"),  QStringLiteral("m3u8"),
    };
    return extensions;
}

bool isSupportedVideoFile(const QString &path)
{
    const QFileInfo info(path);
    return info.isFile() && info.isReadable()
        && videoExtensions().contains(info.suffix().toLower());
}

QString videoFormatHint()
{
    return QStringLiteral("mp4 / mov / mkv / flv / ts / m3u8");
}

QString videoFileFilter()
{
    return QStringLiteral(
        "视频文件 (*.mp4 *.mov *.mkv *.flv *.ts *.m2ts *.avi *.webm *.m4v "
        "*.mpg *.mpeg *.wmv *.3gp *.m3u8)");
}

LocalVideoCheck checkLocalVideoFile(const QString &path)
{
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable()
        || !videoExtensions().contains(info.suffix().toLower())) {
        return LocalVideoCheck::Unsupported;
    }
    if (info.size() > kMaxLocalVideoBytes) {
        return LocalVideoCheck::TooLarge;
    }
    return LocalVideoCheck::Ok;
}

QString formatDuration(qint64 milliseconds)
{
    const qint64 totalSeconds = qMax<qint64>(0, milliseconds) / 1000;
    const qint64 hours = totalSeconds / 3600;
    const qint64 minutes = (totalSeconds % 3600) / 60;
    const qint64 seconds = totalSeconds % 60;

    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hours)
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(seconds, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
}

QString formatByteSize(qint64 bytes)
{
    constexpr double kKb = 1024.0;
    constexpr double kMb = kKb * 1024.0;
    constexpr double kGb = kMb * 1024.0;
    if (bytes <= 0) {
        return QStringLiteral("0 B");
    }
    if (bytes >= kGb) {
        return QStringLiteral("%1 GB").arg(bytes / kGb, 0, 'f', 2);
    }
    if (bytes >= kMb) {
        return QStringLiteral("%1 MB").arg(bytes / kMb, 0, 'f', 1);
    }
    return QStringLiteral("%1 KB")
        .arg(qMax<double>(1.0, bytes / kKb), 0, 'f', 0);
}

bool isWithinDirectory(const QString &root, const QString &path)
{
    const QString cleanRoot = QDir::cleanPath(root);
    const QString cleanPath = QDir::cleanPath(path);
    if (cleanRoot.isEmpty() || cleanPath.isEmpty()) {
        return false;
    }
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    if (cleanPath.compare(cleanRoot, cs) == 0) {
        return true;
    }
    const QString prefix =
        cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : cleanRoot + QLatin1Char('/');
    return cleanPath.startsWith(prefix, cs);
}

qint64 directorySize(const QString &path)
{
    const QFileInfo rootInfo(path);
    if (!rootInfo.exists()) {
        return 0;
    }
    if (rootInfo.isFile()) {
        return rootInfo.size();
    }

    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        total += info.size();
    }
    return total;
}

qint64 hlsPlaylistDurationMs(const QString &playlistPath)
{
    QFile file(playlistPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return 0;
    }

    double totalSeconds = 0.0;
    QTextStream stream(&file);
    while (!stream.atEnd()) {
        const QString line = stream.readLine().trimmed();
        if (!line.startsWith(QLatin1String("#EXTINF:"))) {
            continue;
        }
        const QString value = line.mid(8).section(QLatin1Char(','), 0, 0).trimmed();
        bool ok = false;
        const double seconds = value.toDouble(&ok);
        if (ok && seconds > 0.0) {
            totalSeconds += seconds;
        }
    }
    return static_cast<qint64>(totalSeconds * 1000.0 + 0.5);
}

QString sanitizeFileComponent(const QString &value, int maxLength)
{
    QString result;
    result.reserve(value.size());
    for (const QChar ch : value) {
        if (ch.category() == QChar::Other_Control
            || QStringLiteral("/\\:*?\"<>|%").contains(ch)) {
            result.append(QLatin1Char('_'));
        } else {
            result.append(ch);
        }
    }
    result = result.simplified();
    while (result.startsWith(QLatin1Char('.'))) {
        result.remove(0, 1);
    }
    if (result.isEmpty()) {
        result = QStringLiteral("recording");
    }
    return result.left(qMax(1, maxLength));
}

bool ensureDirectory(const QString &path)
{
    if (path.trimmed().isEmpty()) {
        return false;
    }
    // QDir::mkpath 并发创建共享父目录时在 Windows 上存在竞态：失败可能发生在
    // 中间父目录，此时叶子目录尚未创建，仅检查叶子 isDir() 不足以恢复。
    // 进程内用互斥锁串行化所有目录创建，并保留短重试兜底跨进程竞争。
    static QMutex mutex;
    QMutexLocker locker(&mutex);
    const QString clean = QDir::cleanPath(path);
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (QDir().mkpath(clean) || QFileInfo(clean).isDir()) {
            return true;
        }
        QThread::msleep(10);
    }
    return false;
}

ReadAccess probeReadAccess(const QString &path)
{
    if (path.isEmpty()) {
        return ReadAccess::NotFound;
    }
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        return ReadAccess::NotFound;
    }
#ifdef Q_OS_WIN
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        file.close();
        return ReadAccess::Readable;
    }
    return file.error() == QFileDevice::PermissionsError ? ReadAccess::PermissionDenied
                                                         : ReadAccess::Failed;
#else
    const QByteArray encoded = QFile::encodeName(path);
    const int fd = ::open(encoded.constData(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        ::close(fd);
        return ReadAccess::Readable;
    }
    if (errno == EPERM || errno == EACCES) {
        return ReadAccess::PermissionDenied;
    }
    if (errno == ENOENT || errno == ENOTDIR) {
        return ReadAccess::NotFound;
    }
    return ReadAccess::Failed;
#endif
}

bool isPermissionErrorMessage(const QString &message)
{
    const QString text = message.toLower();
    return text.contains(QLatin1String("operation not permitted"))
        || text.contains(QLatin1String("permission denied"))
        || text.contains(QLatin1String("access denied"))
        || text.contains(QLatin1String("not authorized"))
        || text.contains(QStringLiteral("拒绝访问"))
        || text.contains(QStringLiteral("权限不足"))
        || text.contains(QStringLiteral("无权限"))
        || text.contains(QStringLiteral("不允许"));
}

} // namespace MediaUtils
