// 预置数字人本地缓存实现。

#include "DigitalAvatarCache.h"

#include "DigitalAssetsClient.h"
#include "../api/HttpClient.h"
#include "../media/FfmpegUtils.h"
#include "../services/TelemetryService.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QDebug>

namespace Digital {
namespace AvatarCache {
namespace {

bool isValidAvatarId(const QString &avatarId)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9]{1,32}$"));
    return pattern.match(avatarId).hasMatch();
}

QString metadataPath(const QString &avatarId)
{
    return QDir(directory()).filePath(avatarId + QStringLiteral(".json"));
}

void writeMetadata(const QString &avatarId, qint64 durationMs, int width,
                   int height, qint64 fileSize)
{
    QJsonObject object;
    object.insert(QStringLiteral("duration_ms"), double(durationMs));
    object.insert(QStringLiteral("width"), width);
    object.insert(QStringLiteral("height"), height);
    object.insert(QStringLiteral("file_size"), double(fileSize));
    object.insert(QStringLiteral("downloaded_at"),
                  double(QDateTime::currentMSecsSinceEpoch()));
    const QString path = metadataPath(avatarId);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Failed to open avatar metadata file:" << path
                   << file.errorString();
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("写入数字人缓存元数据失败"),
            QStringLiteral("path=%1; error=%2").arg(path, file.errorString()),
            avatarId, QStringLiteral("avatar_cache"));
        return;
    }
    const QByteArray data = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (file.write(data) != data.size() || !file.commit()) {
        qWarning() << "Failed to commit avatar metadata file:" << path
                   << file.errorString();
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("写入数字人缓存元数据失败"),
            QStringLiteral("path=%1; error=%2").arg(path, file.errorString()),
            avatarId, QStringLiteral("avatar_cache"));
    }
}

} // namespace

QString directory()
{
    QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("digital/avatars"));
}

QString videoPath(const QString &avatarId)
{
    const QString id = avatarId.trimmed();
    if (!isValidAvatarId(id)) {
        return QString();
    }
    return QDir(directory()).filePath(id + QStringLiteral(".mp4"));
}

QString thumbnailPath(const QString &avatarId)
{
    const QString id = avatarId.trimmed();
    if (!isValidAvatarId(id)) {
        return QString();
    }
    return QDir(directory()).filePath(id + QStringLiteral(".jpg"));
}

bool hasVideo(const QString &avatarId)
{
    const QString path = videoPath(avatarId);
    if (path.isEmpty()) {
        return false;
    }
    const QFileInfo info(path);
    return info.isFile() && info.size() > 0;
}

void applyLocalState(DigitalData::DigitalAvatar *avatar)
{
    if (!avatar || avatar->sample || !avatar->preset
        || !hasVideo(avatar->id)) {
        return;
    }
    const QString path = videoPath(avatar->id);
    avatar->filePath = path;

    const qint64 fileSize = QFileInfo(path).size();
    if (fileSize > 0) {
        avatar->size = DigitalData::formatMediaSize(fileSize);
    }

    QFile file(metadataPath(avatar->id));
    if (file.exists() && file.open(QIODevice::ReadOnly)) {
        const QJsonObject object =
            QJsonDocument::fromJson(file.readAll()).object();
        const qint64 durationMs =
            qint64(object.value(QStringLiteral("duration_ms")).toDouble());
        const int width = object.value(QStringLiteral("width")).toInt();
        const int height = object.value(QStringLiteral("height")).toInt();
        if (durationMs > 0) {
            avatar->duration = DigitalData::formatElapsed(durationMs);
        }
        if (width > 0 && height > 0) {
            avatar->resolution = QStringLiteral("%1×%2").arg(width).arg(height);
        }
    }

    const QString thumb = thumbnailPath(avatar->id);
    if (!thumb.isEmpty() && QFileInfo::exists(thumb)) {
        avatar->thumbnailPath = thumb;
    }
}

bool ensureVideo(HttpClient *http, const DigitalData::DigitalAvatar &avatar,
                 QString *localPath, QString *error,
                 const std::function<void(qint64, qint64)> &onProgress,
                 const std::function<bool()> &shouldAbort)
{
    const QString id = avatar.id.trimmed();
    const QString path = videoPath(id);
    if (path.isEmpty()) {
        if (error) {
            *error = QStringLiteral("预置数字人标识无效。");
        }
        return false;
    }
    if (hasVideo(id)) {
        if (localPath) {
            *localPath = path;
        }
        return true;
    }
    if (!http) {
        if (error) {
            *error = QStringLiteral("HTTP 客户端不可用。");
        }
        return false;
    }

    AssetsClient assets(http);
    QString fileUrl;
    QString resolveError;
    if (!assets.resourceUrl(id, &fileUrl, &resolveError)) {
        if (error) {
            *error = QStringLiteral("获取预置数字人视频地址失败：%1")
                         .arg(resolveError);
        }
        return false;
    }

    QString downloadError;
    if (!http->downloadToFile(QUrl(fileUrl), path, &downloadError,
                              30 * 60 * 1000, onProgress, shouldAbort)) {
        if (error) {
            *error = QStringLiteral("下载预置数字人视频失败：%1")
                         .arg(downloadError);
        }
        return false;
    }
    if (!hasVideo(id)) {
        if (error) {
            *error = QStringLiteral("下载的预置数字人视频为空。");
        }
        QFile::remove(path);
        return false;
    }

    qint64 durationMs = 0;
    if (!FfmpegUtils::mediaDurationMs(path, &durationMs) || durationMs <= 0) {
        if (error) {
            *error = QStringLiteral("下载的预置数字人视频无法读取，请重试。");
        }
        QFile::remove(path);
        return false;
    }
    int width = 0;
    int height = 0;
    FfmpegUtils::videoSize(path, &width, &height);
    const qint64 fileSize = QFileInfo(path).size();
    writeMetadata(id, durationMs, width, height, fileSize);

    QString thumbError;
    if (!FfmpegUtils::extractThumbnail(path, 500, thumbnailPath(id), &thumbError)
        && !thumbError.isEmpty()) {
        qWarning() << "Avatar thumbnail extraction failed:" << id << thumbError;
        Telemetry::reportDegraded(
            QStringLiteral("avatar_download"), QStringLiteral("预置数字人封面生成失败"),
            QStringLiteral("avatarId=%1; path=%2; error=%3")
                .arg(id, path, thumbError),
            id, QStringLiteral("thumbnail"));
    }

    if (localPath) {
        *localPath = path;
    }
    return true;
}

} // namespace AvatarCache
} // namespace Digital
