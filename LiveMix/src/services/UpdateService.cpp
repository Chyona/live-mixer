#include "UpdateService.h"

#include "../core/AppConfig.h"
#include "../core/Brand.h"
#include "../core/ClientIdentity.h"
#include "../core/CrashHandler.h"
#include "../core/ServiceEndpoints.h"
#include "BackendConnectivity.h"
#include "TelemetryService.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSharedPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <QVersionNumber>
#include <QDebug>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#elif defined(Q_OS_MACOS)
#include <unistd.h>
#endif

namespace {

constexpr int kCheckTimeoutMs = 15000;
constexpr int kDownloadTimeoutMs = 60000;

QString currentVersion()
{
    return QCoreApplication::applicationVersion();
}

QNetworkRequest apiRequest(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiveMixStudio/%1").arg(currentVersion()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(kCheckTimeoutMs);
    return request;
}

QString safeFileName(QString value)
{
    static const QRegularExpression invalid(QStringLiteral("[^A-Za-z0-9._-]"));
    value.replace(invalid, QStringLiteral("_"));
    return value.isEmpty() ? QStringLiteral("update") : value;
}

#if defined(Q_OS_MACOS)
QString shellQuote(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + escaped + QLatin1Char('\'');
}

// 经 macdeployqt 打包的正式 App 同时带有 Qt 框架与平台插件。
// 开发构建（链接开发机 Qt）缺少这些目录，不能自动覆盖安装，否则会混入两套 Qt。
bool isPackagedAppBundle(const QString &appPath)
{
    const QString contents = QDir(appPath).filePath(QStringLiteral("Contents"));
    return QFileInfo::exists(
               QDir(contents).filePath(QStringLiteral("Frameworks/QtCore.framework/Versions/A/QtCore")))
        && QFileInfo::exists(
               QDir(contents).filePath(QStringLiteral("PlugIns/platforms/libqcocoa.dylib")));
}
#endif

#if defined(Q_OS_WIN)
QString powerShellQuote(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
    return escaped;
}

bool runProcessAndWait(QProcess &process, const QString &program, const QStringList &arguments,
                       QString *error)
{
    process.start(program, arguments);
    if (!process.waitForStarted(5000)) {
        *error = QStringLiteral("%1 启动失败：%2").arg(program, process.errorString());
        return false;
    }
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished(3000);
        *error = QStringLiteral("%1 执行超时").arg(program);
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        QString detail = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
        if (detail.isEmpty()) {
            detail = QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
        }
        if (detail.isEmpty()) {
            detail = QStringLiteral("退出码 %1").arg(process.exitCode());
        }
        *error = detail;
        return false;
    }
    return true;
}

// 服务端 Windows 资产可能是 NSIS 安装程序本身，也可能是包含安装程序的 zip 压缩包。
// 这里统一解压 zip 并返回其中 setup 可执行文件的路径。
bool extractWindowsInstaller(const QString &zipPath, const QString &destDir, QString *exePath,
                             QString *error)
{
    QDir dest(destDir);
    if (dest.exists() && !dest.removeRecursively()) {
        *error = QStringLiteral("无法清理旧的解压目录");
        return false;
    }
    if (!QDir().mkpath(destDir)) {
        *error = QStringLiteral("无法创建解压目录");
        return false;
    }

    QString tarError = QStringLiteral("未找到 tar");
    bool extracted = false;
    const QString tar = QStandardPaths::findExecutable(QStringLiteral("tar"));
    if (!tar.isEmpty()) {
        QProcess process;
        extracted = runProcessAndWait(
            process, tar,
            {QStringLiteral("-xf"), zipPath, QStringLiteral("-C"), destDir}, &tarError);
    }
    if (!extracted) {
        QString powerShell = QStandardPaths::findExecutable(QStringLiteral("powershell"));
        if (powerShell.isEmpty()) {
            powerShell = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
        }
        if (powerShell.isEmpty()) {
            *error = QStringLiteral("解压失败：%1").arg(tarError);
            return false;
        }
        QProcess process;
        const QString script =
            QStringLiteral("Expand-Archive -LiteralPath '%1' -DestinationPath '%2' -Force")
                .arg(powerShellQuote(QDir::toNativeSeparators(zipPath)),
                     powerShellQuote(QDir::toNativeSeparators(destDir)));
        QString powerShellError;
        if (!runProcessAndWait(
                process, powerShell,
                {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                 QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                 QStringLiteral("-Command"), script},
                &powerShellError)) {
            *error = QStringLiteral("解压失败：%1；%2").arg(tarError, powerShellError);
            return false;
        }
    }

    QString fallback;
    QDirIterator it(destDir, QStringList{QStringLiteral("*.exe")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString candidate = it.next();
        if (candidate.contains(QStringLiteral("setup"), Qt::CaseInsensitive)) {
            *exePath = candidate;
            return true;
        }
        if (fallback.isEmpty()) {
            fallback = candidate;
        }
    }
    if (fallback.isEmpty()) {
        *error = QStringLiteral("压缩包中未找到安装程序");
        return false;
    }
    *exePath = fallback;
    return true;
}
#endif

} // namespace

UpdateService &UpdateService::instance()
{
    static UpdateService *service = new UpdateService();
    return *service;
}

UpdateService::UpdateService(QObject *parent)
    : QObject(parent)
{
    m_network = new QNetworkAccessManager(this);
    connect(&BackendConnectivity::instance(), &BackendConnectivity::wentOnline, this, [this] {
        if (!m_pendingAutoCheck || m_checking) {
            return;
        }
        m_pendingAutoCheck = false;
        QObject *parentObject = m_pendingAutoCheckParent.data();
        m_pendingAutoCheckParent.clear();
        if (!parentObject) {
            return;
        }
        check(false, static_cast<QWidget *>(parentObject));
    });
}

void UpdateService::setConfigStore(ConfigStore *configStore)
{
    m_config = configStore;
}

bool UpdateService::isNewerVersion(const QString &remote, const QString &current) const
{
    QString remoteRaw = remote.trimmed();
    QString currentRaw = current.trimmed();
    if (remoteRaw.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        remoteRaw.remove(0, 1);
    }
    if (currentRaw.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        currentRaw.remove(0, 1);
    }

    qsizetype remoteSuffixIndex = 0;
    qsizetype currentSuffixIndex = 0;
    const QVersionNumber remoteVersion = QVersionNumber::fromString(remoteRaw, &remoteSuffixIndex);
    const QVersionNumber currentVersionNumber =
        QVersionNumber::fromString(currentRaw, &currentSuffixIndex);
    if (remoteVersion.isNull() || currentVersionNumber.isNull()) {
        return false;
    }

    const int cmp = QVersionNumber::compare(remoteVersion, currentVersionNumber);
    if (cmp != 0) {
        return cmp > 0;
    }

    const bool remotePrerelease = remoteSuffixIndex < remoteRaw.size()
        && remoteRaw.at(remoteSuffixIndex) == QLatin1Char('-');
    const bool currentPrerelease = currentSuffixIndex < currentRaw.size()
        && currentRaw.at(currentSuffixIndex) == QLatin1Char('-');
    if (!remotePrerelease && currentPrerelease) {
        return true;
    }
    if (remotePrerelease && !currentPrerelease) {
        return false;
    }
    if (remotePrerelease && currentPrerelease) {
        return remoteRaw.mid(remoteSuffixIndex) > currentRaw.mid(currentSuffixIndex);
    }
    return false;
}

bool UpdateService::selectPlatformAsset(const QJsonObject &data, UpdateInfo *info) const
{
    QString urlKey;
    QString shaKey;
#if defined(Q_OS_WIN)
    urlKey = QStringLiteral("windowsX64Url");
    shaKey = QStringLiteral("windowsX64Sha256");
#elif defined(Q_OS_MACOS)
    if (QSysInfo::currentCpuArchitecture().startsWith(QStringLiteral("arm"))) {
        urlKey = QStringLiteral("macosAppleUrl");
        shaKey = QStringLiteral("macosAppleSha256");
    } else {
        urlKey = QStringLiteral("macosIntelUrl");
        shaKey = QStringLiteral("macosIntelSha256");
    }
#else
    Q_UNUSED(data);
    Q_UNUSED(info);
    return false;
#endif
    const QString rawUrl = data.value(urlKey).toString().trimmed();
    const QString sha = data.value(shaKey).toString().trimmed().toLower();
    const QUrl url(rawUrl);
    static const QRegularExpression shaPattern(QStringLiteral("^[0-9a-f]{64}$"));
    if (!url.isValid() || (url.scheme() != QLatin1String("http")
                           && url.scheme() != QLatin1String("https"))) {
        return false;
    }
    // SHA256 为选填项：留空时跳过下载后的完整性校验。
    if (!sha.isEmpty() && !shaPattern.match(sha).hasMatch()) {
        return false;
    }
    info->url = url.toString();
    info->sha256 = sha;
    return true;
}

void UpdateService::check(bool userInitiated, QWidget *parent)
{
    BackendConnectivity &connectivity = BackendConnectivity::instance();
    connectivity.start();
    if (!connectivity.isOnline()) {
        if (userInitiated) {
            if (parent) {
                promptCheckFailure(QStringLiteral("当前网络不可用"), parent);
            }
            return;
        }
        // 断网或服务端不可用：不发起任何请求，待网络恢复后由 wentOnline 补做。
        m_pendingAutoCheck = true;
        m_pendingAutoCheckParent = parent;
        return;
    }
    if (m_checking) {
        if (userInitiated && parent) {
            QMessageBox::information(parent, QStringLiteral("检查更新"),
                                     QStringLiteral("正在检查更新，请稍候…"));
        }
        return;
    }
    m_checking = true;

    QUrl url = ServiceEndpoints::backendApiUrl(
        QStringLiteral("/openapi/webui/v1/client-versions/latest"));
    // 携带设备指纹，服务端据此匹配灰度版本；缺失时只能看到全量版本。
    const QString fingerprint = ClientIdentity::fingerprint();
    if (!fingerprint.isEmpty()) {
        QUrlQuery query(url);
        query.addQueryItem(QStringLiteral("fingerprint"), fingerprint);
        url.setQuery(query);
    }
    QPointer<QWidget> parentGuard(parent);
    QNetworkReply *reply = m_network->get(apiRequest(url));
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, userInitiated, parentGuard] {
                handleCheckReply(reply, userInitiated, parentGuard.data());
            });
}

void UpdateService::handleCheckReply(QNetworkReply *reply, bool userInitiated, QWidget *parent)
{
    m_checking = false;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QNetworkReply::NetworkError networkErrorCode = reply->error();
    const QString networkError = reply->errorString();
    const bool unreachable = BackendConnectivity::isUnreachableReply(reply);
    reply->deleteLater();

    auto failCheck = [this, userInitiated, parent](const QString &reason,
                                                  bool backendUnreachable,
                                                  const QString &detail = QString()) {
        if (backendUnreachable) {
            if (!userInitiated) {
                // 断网或服务端不可用：静默等待网络恢复后重新检查，不弹窗、不上报。
                m_pendingAutoCheck = true;
                m_pendingAutoCheckParent = parent;
                return;
            }
            // 用户主动检查失败：直接提示；断网期间不上报任何内容。
            if (parent) {
                promptCheckFailure(reason, parent);
            }
            return;
        }
        // 服务器可达但返回异常：入队上报，仅用户主动检查时提示。
        reportFailure(QStringLiteral("检查更新失败"),
                      detail.isEmpty() ? reason : detail);
        if (!userInitiated || !parent) {
            return;
        }
        promptCheckFailure(reason, parent);
    };

    if (status == 404) {
        BackendConnectivity::instance().reportReachable();
        if (userInitiated && parent) {
            QMessageBox::information(
                parent, QStringLiteral("检查更新"),
                QStringLiteral("当前已是最新版本（v%1）。").arg(currentVersion()));
        }
        return;
    }
    if (networkErrorCode != QNetworkReply::NoError || status != 200) {
        if (unreachable) {
            BackendConnectivity::instance().reportUnreachable();
        } else {
            BackendConnectivity::instance().reportReachable();
        }
        QString reason;
        if (status != 0 && status != 200) {
            reason = QStringLiteral("服务端暂不可用（HTTP %1）").arg(status);
        } else if (networkErrorCode == QNetworkReply::TimeoutError) {
            reason = QStringLiteral("连接更新服务超时");
        } else if (networkErrorCode == QNetworkReply::HostNotFoundError) {
            reason = QStringLiteral("无法解析更新服务器地址");
        } else if (networkErrorCode == QNetworkReply::ConnectionRefusedError) {
            reason = QStringLiteral("无法连接更新服务器");
        } else if (networkErrorCode == QNetworkReply::RemoteHostClosedError) {
            reason = QStringLiteral("更新服务器中断了连接");
        } else if (networkError.contains(QStringLiteral("TLS initialization failed"),
                                         Qt::CaseInsensitive)
                   || networkError.contains(QStringLiteral("TLS backend"), Qt::CaseInsensitive)) {
            reason = QStringLiteral("安全连接组件初始化失败");
        } else {
            reason = networkError.isEmpty() ? QStringLiteral("网络异常") : networkError;
        }
        failCheck(reason, unreachable,
                  QStringLiteral("status=%1; networkError=%2; errorString=%3; url=%4")
                      .arg(status)
                      .arg(static_cast<int>(networkErrorCode))
                      .arg(networkError)
                      .arg(ServiceEndpoints::backendApiUrl(
                               QStringLiteral("/openapi/webui/v1/client-versions/latest"))
                               .toString()));
        return;
    }
    BackendConnectivity::instance().reportReachable();

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    const QJsonObject root = document.object();
    if (!document.isObject() || root.value(QStringLiteral("code")).toInt(-1) != 0) {
        failCheck(QStringLiteral("服务端返回异常"), false,
                  QStringLiteral("status=%1; parseError=%2; code=%3; body=%4")
                      .arg(status)
                      .arg(parseError.errorString())
                      .arg(root.value(QStringLiteral("code")).toInt(-1))
                      .arg(QString::fromUtf8(body.left(500))));
        return;
    }
    const QJsonObject data = root.value(QStringLiteral("data")).toObject();
    const QString remoteVersion = data.value(QStringLiteral("version")).toString().trimmed();
    if (remoteVersion.isEmpty()) {
        failCheck(QStringLiteral("缺少版本信息"), false,
                  QStringLiteral("status=%1; body=%2")
                      .arg(status)
                      .arg(QString::fromUtf8(body.left(500))));
        return;
    }

    if (!isNewerVersion(remoteVersion, currentVersion())) {
        if (userInitiated && parent) {
            QMessageBox::information(
                parent, QStringLiteral("检查更新"),
                QStringLiteral("当前已是最新版本（v%1）。").arg(currentVersion()));
        }
        return;
    }

    if (!userInitiated && m_config
        && m_config->config().update.skippedVersion == remoteVersion) {
        return;
    }

    UpdateInfo info;
    info.version = remoteVersion;
    info.releaseNotes = data.value(QStringLiteral("releaseNotes")).toString().trimmed();
    if (!selectPlatformAsset(data, &info)) {
        // 无法自动升级（缺少当前平台安装包或校验信息）时，无论自动检查还是
        // 手动检查，都要提示用户前往官网手动下载。
        reportFailure(
            QStringLiteral("检查更新失败：当前平台缺少可用安装包或下载配置有误"),
            QStringLiteral("remoteVersion=%1; platform=%2; osArch=%3; data=%4")
                .arg(remoteVersion, QSysInfo::productType(),
                     QSysInfo::currentCpuArchitecture(),
                     QString::fromUtf8(
                         QJsonDocument(data).toJson(QJsonDocument::Compact).left(500))));
        if (!parent) {
            return;
        }
        promptManualDownload(remoteVersion, parent);
        return;
    }

    if (!parent) {
        return;
    }
    promptUpdate(info, parent);
}

void UpdateService::promptManualDownload(const QString &version, QWidget *parent)
{
    if (!parent) {
        return;
    }
    QMessageBox box(QMessageBox::Information, QStringLiteral("发现新版本"),
                    QStringLiteral("发现新版本 %1，但当前平台缺少可用的安装包或下载地址配置有误，"
                                   "无法自动升级。\n\n请前往官网手动下载新版本安装包。")
                        .arg(version),
                    QMessageBox::NoButton, parent);
    QPushButton *downloadButton = box.addButton(QStringLiteral("前往官网下载"),
                                               QMessageBox::AcceptRole);
    QPushButton *laterButton = box.addButton(QStringLiteral("稍后"),
                                             QMessageBox::RejectRole);
    QPushButton *skipButton = box.addButton(QStringLiteral("跳过此版本"),
                                            QMessageBox::DestructiveRole);
    box.setDefaultButton(downloadButton);
    box.exec();

    const QAbstractButton *clicked = box.clickedButton();
    if (clicked == downloadButton) {
        QDesktopServices::openUrl(QUrl(Brand::downloadPage()));
    } else if (clicked == skipButton && m_config) {
        AppConfig config = m_config->config();
        config.update.skippedVersion = version;
        m_config->setConfig(config);
        m_config->save();
    }
    Q_UNUSED(laterButton);
}

void UpdateService::promptCheckFailure(const QString &reason, QWidget *parent)
{
    if (!parent) {
        return;
    }
    QMessageBox box(QMessageBox::Warning, QStringLiteral("检查更新"),
                    QStringLiteral("检查更新失败：%1\n\n暂时无法获取最新版本信息，"
                                   "可前往官网手动下载最新版本安装包升级。")
                        .arg(reason),
                    QMessageBox::NoButton, parent);
    QPushButton *downloadButton = box.addButton(QStringLiteral("前往官网下载"),
                                               QMessageBox::AcceptRole);
    QPushButton *closeButton = box.addButton(QStringLiteral("关闭"),
                                             QMessageBox::RejectRole);
    Q_UNUSED(closeButton);
    box.setDefaultButton(downloadButton);
    box.exec();
    if (box.clickedButton() == downloadButton) {
        QDesktopServices::openUrl(QUrl(Brand::downloadPage()));
    }
}

void UpdateService::promptUpdate(const UpdateInfo &info, QWidget *parent)
{
    const QString notes = info.releaseNotes.isEmpty()
        ? QStringLiteral("暂无更新说明")
        : info.releaseNotes;
    QMessageBox box(QMessageBox::Question, QStringLiteral("发现新版本"),
                    QStringLiteral("发现新版本 %1（当前 v%2）\n\n%3")
                        .arg(info.version, currentVersion(), notes),
                    QMessageBox::NoButton, parent);
    QPushButton *updateButton = box.addButton(QStringLiteral("立即更新"),
                                              QMessageBox::AcceptRole);
    QPushButton *laterButton = box.addButton(QStringLiteral("稍后"),
                                             QMessageBox::RejectRole);
    QPushButton *skipButton = box.addButton(QStringLiteral("跳过此版本"),
                                            QMessageBox::DestructiveRole);
    box.setDefaultButton(updateButton);
    box.exec();

    const QAbstractButton *clicked = box.clickedButton();
    if (clicked == updateButton) {
        startDownload(info, parent);
    } else if (clicked == skipButton) {
        if (m_config) {
            AppConfig config = m_config->config();
            config.update.skippedVersion = info.version;
            m_config->setConfig(config);
            m_config->save();
        }
    }
    Q_UNUSED(laterButton);
}

void UpdateService::startDownload(const UpdateInfo &info, QWidget *parent)
{
    if (m_downloadReply) {
        return;
    }

    QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheDir.isEmpty()) {
        cacheDir = QDir::tempPath();
    }
    const QString updatesDir = QDir(cacheDir).filePath(QStringLiteral("updates"));
    QDir().mkpath(updatesDir);

#if defined(Q_OS_WIN)
    const QString extension = QStringLiteral(".exe");
#elif defined(Q_OS_MACOS)
    const QString extension = QStringLiteral(".dmg");
#else
    const QString extension = QStringLiteral(".bin");
#endif
    const QString fileName = QStringLiteral("LiveMixStudio-%1-setup%2")
                                 .arg(safeFileName(info.version), extension);
    const QString filePath = QDir(updatesDir).filePath(fileName);
    QFile::remove(filePath);

    auto *file = new QFile(filePath);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString error = file->errorString();
        delete file;
        failUpdate(parent, QStringLiteral("无法写入更新文件"), error,
                   QStringLiteral("无法写入更新文件：%1").arg(error));
        return;
    }

    m_downloadCancelled = false;
    m_hash.reset();

    auto *progress = new QProgressDialog(QStringLiteral("正在下载更新 %1…").arg(info.version),
                                         QStringLiteral("取消"), 0, 100, parent);
    progress->setWindowTitle(QStringLiteral("软件更新"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    progress->setValue(0);
    m_progress = progress;

    QNetworkRequest request(QUrl(info.url));
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiveMixStudio/%1").arg(currentVersion()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(kDownloadTimeoutMs);

    QNetworkReply *reply = m_network->get(request);
    m_downloadReply = reply;
    auto writeError = QSharedPointer<QString>::create();
    const QPointer<QNetworkReply> replyGuard(reply);
    const QPointer<QProgressDialog> progressGuard(progress);
    const QPointer<QWidget> parentGuard(parent);
    connect(progress, &QProgressDialog::canceled, this, [this, replyGuard] {
        m_downloadCancelled = true;
        if (replyGuard) {
            replyGuard->abort();
        }
    });

    connect(reply, &QNetworkReply::downloadProgress, this,
            [progressGuard](qint64 received, qint64 total) {
                if (!progressGuard) {
                    return;
                }
                if (total > 0) {
                    progressGuard->setRange(0, 100);
                    progressGuard->setValue(static_cast<int>(received * 100 / total));
                } else {
                    progressGuard->setRange(0, 0);
                }
            });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, file, writeError] {
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty()) {
            return;
        }
        m_hash.addData(chunk);
        if (file->write(chunk) != chunk.size()) {
            if (writeError->isEmpty()) {
                *writeError = file->errorString().isEmpty()
                    ? QStringLiteral("写入字节数不匹配")
                    : file->errorString();
            }
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, file, filePath, info, progressGuard, parentGuard, writeError] {
                const bool cancelled = m_downloadCancelled;
                const int status =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const bool networkOk = reply->error() == QNetworkReply::NoError;
                const QString errorString = reply->errorString();
                file->flush();
                file->close();
                delete file;
                if (m_progress == progressGuard) {
                    m_progress = nullptr;
                }
                if (progressGuard) {
                    progressGuard->close();
                    progressGuard->deleteLater();
                }
                m_downloadReply = nullptr;
                reply->deleteLater();

                QWidget *parent = parentGuard.data();
                if (cancelled) {
                    QFile::remove(filePath);
                    return;
                }
                if (!writeError->isEmpty()) {
                    QFile::remove(filePath);
                    const QString message = QStringLiteral("更新包写入本地失败");
                    failUpdate(parent, message,
                               QStringLiteral("path=%1; error=%2").arg(filePath, *writeError),
                               QStringLiteral("%1：%2").arg(message, *writeError));
                    return;
                }
                if (!networkOk || status != 200) {
                    QFile::remove(filePath);
                    const QString message = QStringLiteral("更新包下载失败（HTTP %1）")
                                                .arg(status);
                    failUpdate(parent, message,
                               QStringLiteral("url=%1; status=%2; error=%3")
                                   .arg(info.url).arg(status).arg(errorString),
                               QStringLiteral("%1：%2").arg(message, errorString));
                    return;
                }
                const QString digest = QString::fromLatin1(m_hash.result().toHex());
                if (!info.sha256.isEmpty()
                    && digest.compare(info.sha256, Qt::CaseInsensitive) != 0) {
                    QFile::remove(filePath);
                    const QString message = QStringLiteral("更新包校验失败，SHA256 不匹配");
                    failUpdate(parent, message,
                               QStringLiteral("expected=%1 actual=%2")
                                   .arg(info.sha256, digest),
                               QStringLiteral("下载的安装包未通过完整性校验，"
                                              "已删除文件。请稍后重试。"));
                    return;
                }
                beginInstall(info, filePath, parent);
            });
}

void UpdateService::beginInstall(const UpdateInfo &info, const QString &filePath, QWidget *parent)
{
#if defined(Q_OS_WIN)
    Q_UNUSED(info);
    QString installerPath = filePath;
    QByteArray magic;
    {
        QFile package(filePath);
        if (package.open(QIODevice::ReadOnly)) {
            magic = package.read(4);
        }
    }
    if (magic.startsWith(QByteArrayLiteral("PK\x03\x04"))
        || magic.startsWith(QByteArrayLiteral("PK\x05\x06"))) {
        const QString extractDir =
            QDir(QFileInfo(filePath).absolutePath()).filePath(QStringLiteral("extracted"));
        QString exePath;
        QString error;
        QGuiApplication::setOverrideCursor(Qt::WaitCursor);
        const bool extracted = extractWindowsInstaller(filePath, extractDir, &exePath, &error);
        QGuiApplication::restoreOverrideCursor();
        if (!extracted) {
            QFile::remove(filePath);
            const QString message = QStringLiteral("解压更新包失败");
            failUpdate(parent, message, error,
                       QStringLiteral("%1：%2").arg(message, error));
            return;
        }
        installerPath = exePath;
    } else if (!magic.startsWith(QByteArrayLiteral("MZ"))) {
        QFile::remove(filePath);
        const QString message = QStringLiteral("更新包格式无法识别");
        failUpdate(parent, message, filePath, message);
        return;
    }
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    sei.lpFile = reinterpret_cast<LPCWSTR>(installerPath.utf16());
    sei.lpParameters = L"/S";
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        const DWORD error = GetLastError();
        if (error == ERROR_CANCELLED) {
            QMessageBox::information(parent, QStringLiteral("已取消升级"),
                                     QStringLiteral("已取消系统权限确认，当前版本未更新。"));
            return;
        }
        const QString message = QStringLiteral("启动安装程序失败（错误码 %1）").arg(error);
        failUpdate(parent, message, installerPath, message);
        return;
    }
    if (sei.hProcess) {
        CloseHandle(sei.hProcess);
    }
    qInfo() << "Starting silent update installer" << installerPath;
    QTimer::singleShot(300, [] { QCoreApplication::quit(); });
#elif defined(Q_OS_MACOS)
    QString appPath;
    QDir dir(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 6; ++i) {
        if (dir.dirName().endsWith(QStringLiteral(".app"))) {
            appPath = dir.absolutePath();
            break;
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    if (appPath.isEmpty()) {
        reportFailure(QStringLiteral("当前运行环境不是 .app 应用包，无法自动安装"),
                      QStringLiteral("exePath=%1; version=%2")
                          .arg(QCoreApplication::applicationFilePath(), info.version));
        QMessageBox::information(
            parent, QStringLiteral("无法自动安装"),
            QStringLiteral("当前运行环境不是 .app 应用包，无法自动覆盖安装。"
                           "请在浏览器中打开官网手动下载安装包。"));
        QDesktopServices::openUrl(QUrl(Brand::downloadPage()));
        return;
    }
    if (!isPackagedAppBundle(appPath)) {
        reportFailure(QStringLiteral("当前为开发构建，不支持自动覆盖安装"),
                      QStringLiteral("appPath=%1; version=%2").arg(appPath, info.version));
        QMessageBox::information(
            parent, QStringLiteral("无法自动安装"),
            QStringLiteral("当前为开发构建，不支持自动覆盖安装。"
                           "请在浏览器中打开官网手动下载安装包。"));
        QDesktopServices::openUrl(QUrl(Brand::downloadPage()));
        return;
    }

    QString expectedVersion = info.version.trimmed();
    if (expectedVersion.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        expectedVersion.remove(0, 1);
    }

    const QString updateDir =
        QDir(QStringLiteral("/tmp")).filePath(QStringLiteral("livemix-update-%1")
                                                  .arg(QUuid::createUuid().toString(
                                                      QUuid::WithoutBraces)));
    if (!QDir().mkpath(updateDir)) {
        const QString message = QStringLiteral("无法创建更新临时目录");
        failUpdate(parent, message, updateDir, message);
        return;
    }

    const QString mountPath =
        QDir(QStringLiteral("/tmp")).filePath(QStringLiteral("livemix-mount-%1")
                                                  .arg(QUuid::createUuid().toString(
                                                      QUuid::WithoutBraces)));
    const QString installPath = QDir(updateDir).filePath(QStringLiteral("install.sh"));
    const QString launchPath = QDir(updateDir).filePath(QStringLiteral("launch.sh"));
    QString helperFailDir = CrashHandler::crashDirectory();
    if (helperFailDir.isEmpty()) {
        helperFailDir =
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    }
    QDir().mkpath(helperFailDir);
    const QString helperFailPath =
        QDir(helperFailDir).filePath(QStringLiteral("crash-update-helper.txt"));

    const QString installScript = QStringLiteral(
        "#!/bin/sh\n"
        "UPDATEDIR=%1\n"
        "DMG=%2\n"
        "APP=%3\n"
        "MOUNT=%4\n"
        "EXPECTED=%5\n"
        "cleanup() {\n"
        "  /usr/bin/hdiutil detach \"$MOUNT\" -quiet >/dev/null 2>&1 || "
        "/usr/bin/hdiutil detach \"$MOUNT\" -force >/dev/null 2>&1\n"
        "  rmdir \"$MOUNT\" >/dev/null 2>&1\n"
        "}\n"
        "trap cleanup EXIT\n"
        "/usr/bin/hdiutil verify \"$DMG\" >/dev/null 2>&1 || exit 7\n"
        "mkdir -p \"$MOUNT\" || exit 1\n"
        "/usr/bin/hdiutil attach \"$DMG\" -nobrowse -noautoopen -mountpoint \"$MOUNT\" "
        ">/dev/null 2>&1 || exit 2\n"
        "SRC=\"\"\n"
        "for candidate in \"$MOUNT\"/*.app; do\n"
        "  if [ -d \"$candidate\" ]; then SRC=\"$candidate\"; break; fi\n"
        "done\n"
        "[ -n \"$SRC\" ] || exit 3\n"
        "ACTUAL=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "
        "\"$SRC/Contents/Info.plist\" 2>/dev/null)\n"
        "[ \"$ACTUAL\" = \"$EXPECTED\" ] || exit 8\n"
        "/usr/bin/codesign --verify --deep --strict \"$SRC\" >/dev/null 2>&1 || exit 9\n"
        "rm -rf \"$APP.updating\" \"$APP.old\"\n"
        "/usr/bin/ditto \"$SRC\" \"$APP.updating\" || exit 4\n"
        "/usr/bin/xattr -dr com.apple.quarantine \"$APP.updating\" >/dev/null 2>&1 || true\n"
        "mv \"$APP\" \"$APP.old\" || { rm -rf \"$APP.updating\"; exit 5; }\n"
        "mv \"$APP.updating\" \"$APP\" || { mv \"$APP.old\" \"$APP\"; exit 6; }\n"
        "rm -rf \"$APP.old\"\n"
        "exit 0\n")
                                .arg(shellQuote(updateDir), shellQuote(filePath),
                                     shellQuote(appPath), shellQuote(mountPath),
                                     shellQuote(expectedVersion));
    const QString launchScript = QStringLiteral(
        "#!/bin/sh\n"
        "PID=%1\n"
        "APP=%2\n"
        "INSTALL=%3\n"
        "UPDATEDIR=%4\n"
        "FAILFILE=%6\n"
        "fallback() {\n"
        "  CODE=\"${1:-1}\"\n"
        "  printf 'kind=update_helper\\nexitCode=%s\\nmessage=update helper script failed\\n' \"$CODE\" > \"$FAILFILE\" 2>/dev/null\n"
        "  if [ ! -d \"$APP\" ] && [ -d \"$APP.old\" ]; then\n"
        "    /bin/mv \"$APP.old\" \"$APP\" >/dev/null 2>&1\n"
        "  fi\n"
        "  /bin/rm -rf \"$APP.updating\" >/dev/null 2>&1\n"
        "  /usr/bin/open \"$APP\" >/dev/null 2>&1\n"
        "  ( /usr/bin/osascript -e 'display dialog \"自动升级失败，已恢复并重新打开旧版本。"
        "请前往 %5 手动下载新版本。\" buttons {\"知道了\"} "
        "default button 1 with title \"LiveMix Studio\"' >/dev/null 2>&1 & )\n"
        "  /bin/rm -rf \"$UPDATEDIR\" >/dev/null 2>&1\n"
        "  exit 1\n"
        "}\n"
        "while kill -0 \"$PID\" 2>/dev/null; do /bin/sleep 0.2; done\n"
        "PARENT=$(/usr/bin/dirname \"$APP\")\n"
        "if [ -w \"$PARENT\" ]; then\n"
        "  /bin/sh \"$INSTALL\" || fallback $?\n"
        "else\n"
        "  /usr/bin/osascript -e \"do shell script \\\"/bin/sh $INSTALL\\\" "
        "with administrator privileges\" || fallback $?\n"
        "fi\n"
        "/usr/bin/open \"$APP\"\n"
        "/bin/rm -rf \"$UPDATEDIR\" >/dev/null 2>&1\n"
        "exit 0\n")
                                      .arg(QString::number(getpid()), shellQuote(appPath),
                                           shellQuote(installPath), shellQuote(updateDir),
                                           Brand::downloadPage(),
                                           shellQuote(helperFailPath));

    auto writeScript = [](const QString &path, const QString &content,
                          QString *errorText) -> bool {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (errorText) {
                *errorText = QStringLiteral("path=%1; error=%2")
                                 .arg(path, file.errorString());
            }
            return false;
        }
        const QByteArray data = content.toUtf8();
        if (file.write(data) != data.size()) {
            if (errorText) {
                *errorText = QStringLiteral("path=%1; write=%2; error=%3")
                                 .arg(path)
                                 .arg(data.size())
                                 .arg(file.errorString());
            }
            return false;
        }
        file.close();
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        return true;
    };
    QString scriptError;
    if (!writeScript(installPath, installScript, &scriptError)
        || !writeScript(launchPath, launchScript, &scriptError)) {
        QFile::remove(installPath);
        QFile::remove(launchPath);
        QDir(updateDir).removeRecursively();
        const QString message = QStringLiteral("写入更新脚本失败");
        failUpdate(parent, message,
                   scriptError.isEmpty() ? updateDir : scriptError, message);
        return;
    }

    if (!QProcess::startDetached(QStringLiteral("/bin/sh"), {launchPath})) {
        QFile::remove(installPath);
        QFile::remove(launchPath);
        QDir(updateDir).removeRecursively();
        const QString message = QStringLiteral("启动更新脚本失败");
        failUpdate(parent, message,
                   QStringLiteral("script=%1; error=startDetached failed").arg(launchPath),
                   message);
        return;
    }
    qInfo() << "Starting macOS update helper" << launchPath;
    QTimer::singleShot(200, [] { QCoreApplication::quit(); });
#else
    Q_UNUSED(info);
    Q_UNUSED(filePath);
    Q_UNUSED(parent);
#endif
}

void UpdateService::reportFailure(const QString &message, const QString &detail)
{
    Telemetry::reportUpdateFailure(message, detail);
}

void UpdateService::failUpdate(QWidget *parent, const QString &reportMessage,
                               const QString &detail, const QString &displayMessage)
{
    // 先上报再弹窗：即使用户不关闭弹窗或直接退出，错误也已经进入发送队列。
    reportFailure(reportMessage, detail);
    if (!parent) {
        return;
    }
    QMessageBox box(QMessageBox::Warning, QStringLiteral("更新失败"),
                    QStringLiteral("%1\n\n可以前往官网手动下载新版本安装包。")
                        .arg(displayMessage),
                    QMessageBox::NoButton, parent);
    QPushButton *manualButton = box.addButton(QStringLiteral("前往官网下载"),
                                              QMessageBox::AcceptRole);
    QPushButton *closeButton = box.addButton(QStringLiteral("关闭"),
                                             QMessageBox::RejectRole);
    box.setDefaultButton(closeButton);
    box.exec();
    if (box.clickedButton() == manualButton) {
        QDesktopServices::openUrl(QUrl(Brand::downloadPage()));
    }
}
