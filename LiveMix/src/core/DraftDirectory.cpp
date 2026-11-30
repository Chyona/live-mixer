#include "DraftDirectory.h"

#include <QDir>
#include <QFileInfo>
#include <QStringList>

namespace {

constexpr char kDraftRootDirName[] = "com.lveditor.draft";

// 剪映默认草稿根目录相对用户主目录的路径。
QString draftRootRelativePath()
{
#ifdef Q_OS_WIN
    return QStringLiteral(
        "AppData/Local/JianyingPro/User Data/Projects/com.lveditor.draft");
#elif defined(Q_OS_MACOS)
    return QStringLiteral(
        "Movies/JianyingPro/User Data/Projects/com.lveditor.draft");
#else
    return QString();
#endif
}

QStringList candidateDraftRoots()
{
    QStringList candidates;
    const QString suffix = draftRootRelativePath();
    if (suffix.isEmpty()) {
        return candidates;
    }

    const QString homeCandidate = QDir(QDir::homePath()).filePath(suffix);
    candidates.append(homeCandidate);

#ifdef Q_OS_WIN
    // 与 capcut-mate 一致：扫描系统盘 Users 下的其它账户目录，
    // 兼容不同账户安装/运行剪映的情况。
    QString systemDrive = qEnvironmentVariable("SystemDrive").trimmed();
    if (systemDrive.isEmpty()) {
        systemDrive = QStringLiteral("C:");
    }
    const QDir usersDir(QDir::cleanPath(
        systemDrive + QStringLiteral("/Users")));
    const QStringList users =
        usersDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &user : users) {
        candidates.append(QDir(usersDir.filePath(user)).filePath(suffix));
    }
#endif

    return candidates;
}

} // namespace

namespace DraftDirectory {

QString defaultDraftRootHint()
{
    const QString suffix = draftRootRelativePath();
    if (suffix.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QDir(QDir::homePath()).filePath(suffix));
}

bool hasJianyingDraftMarkers(const QString &dir)
{
    if (dir.trimmed().isEmpty()) {
        return false;
    }
    const QDir root(dir);
    if (QFileInfo(root.filePath(QStringLiteral("root_meta_info.json"))).isFile()) {
        return true;
    }
    return QFileInfo(root.filePath(QStringLiteral(".recycle_bin"))).isDir();
}

bool isConfirmedJianyingDraftRoot(const QString &dir)
{
    if (dir.trimmed().isEmpty()) {
        return false;
    }
    const QFileInfo info(dir);
    if (!info.isDir() || !info.isReadable() || !info.isWritable()) {
        return false;
    }
    return hasJianyingDraftMarkers(dir);
}

QString detectJianyingDraftRoot()
{
    const QStringList candidates = candidateDraftRoots();
    for (const QString &candidate : candidates) {
        if (isConfirmedJianyingDraftRoot(candidate)) {
            return QDir::cleanPath(candidate);
        }
    }
    return QString();
}

QString resolveJianyingDraftRoot(const QString &selectedDir)
{
    if (selectedDir.trimmed().isEmpty()) {
        return QString();
    }
    const QString selected = QDir::cleanPath(selectedDir);
    if (hasJianyingDraftMarkers(selected)) {
        return selected;
    }

    // 选中的是草稿根目录的某一级上级。
    QStringList nestedCandidates;
    nestedCandidates.append(
        QDir(selected).filePath(QString::fromLatin1(kDraftRootDirName)));
    nestedCandidates.append(
        QDir(selected).filePath(QStringLiteral("Projects/%1")
                                    .arg(QString::fromLatin1(kDraftRootDirName))));
    nestedCandidates.append(
        QDir(selected).filePath(QStringLiteral("User Data/Projects/%1")
                                    .arg(QString::fromLatin1(kDraftRootDirName))));
    nestedCandidates.append(
        QDir(selected).filePath(QStringLiteral("JianyingPro/User Data/Projects/%1")
                                    .arg(QString::fromLatin1(kDraftRootDirName))));
    const QString suffix = draftRootRelativePath();
    if (!suffix.isEmpty()) {
        nestedCandidates.append(QDir(selected).filePath(suffix));
    }
    for (const QString &candidate : nestedCandidates) {
        if (hasJianyingDraftMarkers(candidate)) {
            return QDir::cleanPath(candidate);
        }
    }

    // 选中的是草稿根目录内部（例如某份草稿文件夹）。
    QString current = QFileInfo(selected).absolutePath();
    for (int depth = 0; depth < 4; ++depth) {
        if (hasJianyingDraftMarkers(current)) {
            return QDir::cleanPath(current);
        }
        const QString parent = QFileInfo(current).absolutePath();
        if (parent == current) {
            break;
        }
        current = parent;
    }

    return QString();
}

} // namespace DraftDirectory
