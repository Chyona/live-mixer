#include "ClientIdentity.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUuid>
#include <QDebug>
#include <QMutex>
#include <QMutexLocker>

namespace {

QString deviceIdFilePath()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("device_id"));
}

bool isValidFingerprint(const QString &value)
{
    if (value.size() < 8 || value.size() > 64) {
        return false;
    }
    for (const QChar ch : value) {
        const ushort c = ch.unicode();
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
            || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

} // namespace

namespace ClientIdentity {

QString fingerprint()
{
    static QMutex mutex;
    static QString cached;
    QMutexLocker locker(&mutex);
    if (!cached.isEmpty()) {
        return cached;
    }

    const QString path = deviceIdFilePath();
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        const QString existing = QString::fromUtf8(file.readAll()).trimmed();
        file.close();
        if (isValidFingerprint(existing)) {
            cached = existing;
            return cached;
        }
    }

    const QString generated = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QFileInfo info(path);
    QDir().mkpath(info.absolutePath());
    QSaveFile save(path);
    if (save.open(QIODevice::WriteOnly)) {
        save.write(generated.toUtf8());
        save.write("\n");
        if (!save.commit()) {
            qWarning() << "Unable to persist device fingerprint:" << save.errorString();
        } else {
#ifndef Q_OS_WIN
            QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
#endif
        }
    } else {
        qWarning() << "Unable to open device fingerprint file:" << save.errorString();
    }
    cached = generated;
    return cached;
}

} // namespace ClientIdentity

namespace ClientInfo {

OsInfo collect()
{
    OsInfo info;
#if defined(Q_OS_WIN)
    info.platform = QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    info.platform = QStringLiteral("macos");
#else
    info.platform = QSysInfo::productType().toLower();
#endif
    info.osName = QSysInfo::prettyProductName();
    info.osVersion = QSysInfo::productVersion();
    info.osArch = QSysInfo::currentCpuArchitecture();
    return info;
}

} // namespace ClientInfo
