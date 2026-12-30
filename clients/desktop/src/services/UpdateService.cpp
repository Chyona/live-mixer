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
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QLockFile>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSharedPointer>
#include <QThread>
#include <QVBoxLayout>
#include <QWidget>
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
#include <tlhelp32.h>
#elif defined(Q_OS_MACOS)
#include <unistd.h>
#include <signal.h>
#include <cerrno>
#endif

namespace {

constexpr int kCheckTimeoutMs = 15000;
constexpr int kDownloadTimeoutMs = 60000;

// 静默下载失败后的会话内重试间隔与次数。
constexpr int kAutoDownloadRetryDelaysMs[] = {60 * 1000, 5 * 60 * 1000, 15 * 60 * 1000};
constexpr int kMaxAutoDownloadRetries =
    static_cast<int>(sizeof(kAutoDownloadRetryDelaysMs) / sizeof(kAutoDownloadRetryDelaysMs[0]));

// 静默安装尝试次数与失败后的冷却时间，避免安装反复失败时每次启动都打扰用户。
constexpr int kMaxPendingInstallAttempts = 3;
constexpr qint64 kPendingInstallCooldownMs = 60LL * 60 * 1000;
// 安装状态超过该时间且安装进程已不存在时视为异常中断，恢复为待安装状态。
constexpr qint64 kInstallingStaleMs = 15LL * 60 * 1000;
// 重复启动时等待安装完成的提示窗口最长时间。
constexpr qint64 kBlockedSplashMaxWaitMs = 5LL * 60 * 1000;
constexpr qint64 kInstallSplashMinVisibleMs = 800;

// 下次启动安装的待安装更新包元数据，与安装包放在同一目录下。
struct PendingUpdate
{
    QString version;
    QString fileName;
    QString sha256;
    QString url;
    QString platform;
    // downloaded：已下载完成待安装；installing：安装程序/升级脚本已启动。
    QString state = QStringLiteral("downloaded");
    qint64 installerPid = 0;
    qint64 downloadedAt = 0;
    qint64 lastAttemptAt = 0;
    int attempts = 0;
};

QString currentPlatformKey()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows-x64");
#elif defined(Q_OS_MACOS)
    if (QSysInfo::currentCpuArchitecture().startsWith(QStringLiteral("arm"))) {
        return QStringLiteral("macos-arm64");
    }
    return QStringLiteral("macos-x64");
#else
    return QString();
#endif
}

QString packageExtension()
{
#if defined(Q_OS_WIN)
    return QStringLiteral(".exe");
#elif defined(Q_OS_MACOS)
    return QStringLiteral(".dmg");
#else
    return QStringLiteral(".bin");
#endif
}

// 服务端返回的版本号可能自带 v 前缀（如 v2.1.21），应用自身版本号不带前缀。
// 展示前统一去掉前缀，避免拼接「v%1」时出现 vv2.1.21。
QString versionWithoutPrefix(const QString &version)
{
    QString result = version.trimmed();
    if (result.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        result.remove(0, 1);
    }
    return result;
}

QString updatesDirectory()
{
    QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheDir.isEmpty()) {
        cacheDir = QDir::tempPath();
    }
    return QDir(cacheDir).filePath(QStringLiteral("updates"));
}

QString pendingUpdatePath()
{
    return QDir(updatesDirectory()).filePath(QStringLiteral("pending-update.json"));
}

bool isSafePackageFileName(const QString &fileName)
{
    if (fileName.isEmpty() || fileName == QLatin1String(".")
        || fileName == QLatin1String("..") || fileName.contains(QLatin1Char('/'))
        || fileName.contains(QLatin1Char('\\'))) {
        return false;
    }
    return QFileInfo(fileName).fileName() == fileName;
}

QString pendingPackagePath(const PendingUpdate &pending)
{
    return QDir(updatesDirectory()).filePath(pending.fileName);
}

bool readPendingUpdate(PendingUpdate *pending)
{
    QFile file(pendingUpdatePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    const QJsonObject root = document.object();
    // schema 用于后续版本演进时识别格式；未知新格式时不误用旧字段。
    if (root.contains(QStringLiteral("schema"))
        && root.value(QStringLiteral("schema")).toInt(0) != 1) {
        return false;
    }
    PendingUpdate result;
    result.version = root.value(QStringLiteral("version")).toString().trimmed();
    result.fileName = root.value(QStringLiteral("fileName")).toString().trimmed();
    result.sha256 = root.value(QStringLiteral("sha256")).toString().trimmed().toLower();
    result.url = root.value(QStringLiteral("url")).toString().trimmed();
    result.platform = root.value(QStringLiteral("platform")).toString().trimmed();
    result.state = root.value(QStringLiteral("state")).toString().trimmed();
    if (result.state.isEmpty()) {
        result.state = QStringLiteral("downloaded");
    }
    result.installerPid = root.value(QStringLiteral("installerPid")).toInteger(0);
    if (result.installerPid < 0) {
        result.installerPid = 0;
    }
    result.downloadedAt = root.value(QStringLiteral("downloadedAt")).toInteger(0);
    result.lastAttemptAt = root.value(QStringLiteral("lastAttemptAt")).toInteger(0);
    result.attempts = root.value(QStringLiteral("attempts")).toInt(0);
    if (result.version.isEmpty() || !isSafePackageFileName(result.fileName)
        || result.platform.isEmpty() || result.attempts < 0
        || (result.state != QLatin1String("downloaded")
            && result.state != QLatin1String("installing"))) {
        return false;
    }
    if (!result.sha256.isEmpty()) {
        static const QRegularExpression shaPattern(QStringLiteral("^[0-9a-f]{64}$"));
        if (!shaPattern.match(result.sha256).hasMatch()) {
            return false;
        }
    }
    *pending = result;
    return true;
}

bool writePendingUpdate(const PendingUpdate &pending)
{
    if (!QDir().mkpath(updatesDirectory())) {
        return false;
    }
    QJsonObject root;
    root.insert(QStringLiteral("schema"), 1);
    root.insert(QStringLiteral("version"), pending.version);
    root.insert(QStringLiteral("fileName"), pending.fileName);
    root.insert(QStringLiteral("sha256"), pending.sha256);
    root.insert(QStringLiteral("url"), pending.url);
    root.insert(QStringLiteral("platform"), pending.platform);
    root.insert(QStringLiteral("state"), pending.state);
    root.insert(QStringLiteral("installerPid"), pending.installerPid);
    root.insert(QStringLiteral("downloadedAt"), pending.downloadedAt);
    root.insert(QStringLiteral("lastAttemptAt"), pending.lastAttemptAt);
    root.insert(QStringLiteral("attempts"), pending.attempts);

    QSaveFile file(pendingUpdatePath());
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        return false;
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(pendingUpdatePath(), QFile::ReadOwner | QFile::WriteOwner);
#endif
    return true;
}

void removePendingUpdate(bool removePackage)
{
    PendingUpdate pending;
    if (removePackage && readPendingUpdate(&pending) && isSafePackageFileName(pending.fileName)) {
        QFile::remove(pendingPackagePath(pending));
    }
    QFile::remove(pendingUpdatePath());
}

void discardPendingUpdateIfVersion(const QString &version)
{
    PendingUpdate pending;
    if (readPendingUpdate(&pending) && pending.version == version) {
        removePendingUpdate(true);
    }
}

bool computeFileSha256(const QString &path, QString *digest)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        const QByteArray chunk = file.read(1024 * 1024);
        if (chunk.isEmpty() && file.error() != QFileDevice::NoError) {
            return false;
        }
        if (!chunk.isEmpty()) {
            hash.addData(chunk);
        }
    }
    *digest = QString::fromLatin1(hash.result().toHex());
    return true;
}

bool isProcessAlive(qint64 pid)
{
    if (pid <= 0) {
        return false;
    }
#if defined(Q_OS_WIN)
    HANDLE handle =
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!handle) {
        return GetLastError() != ERROR_INVALID_PARAMETER;
    }
    DWORD exitCode = 0;
    const bool alive = GetExitCodeProcess(handle, &exitCode) && exitCode == STILL_ACTIVE;
    CloseHandle(handle);
    return alive;
#elif defined(Q_OS_MACOS)
    if (::kill(static_cast<pid_t>(pid), 0) == 0) {
        return true;
    }
    return errno == EPERM;
#else
    return false;
#endif
}

bool isPendingInstalling(const PendingUpdate &pending, qint64 now)
{
    if (pending.state != QLatin1String("installing")) {
        return false;
    }
    if (pending.lastAttemptAt > 0 && now >= pending.lastAttemptAt
        && now - pending.lastAttemptAt >= kInstallingStaleMs) {
        return false;
    }
    if (pending.installerPid > 0) {
        return isProcessAlive(pending.installerPid);
    }
    return true;
}

bool hasOtherRunningInstance()
{
#if defined(Q_OS_WIN)
    const DWORD self = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID != self
                && QString::fromWCharArray(entry.szExeFile).compare(
                       QStringLiteral("LiveMixStudio.exe"), Qt::CaseInsensitive)
                    == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
#elif defined(Q_OS_MACOS)
    QProcess process;
    process.start(QStringLiteral("/usr/bin/pgrep"),
                  {QStringLiteral("-x"), QStringLiteral("LiveMixStudio")});
    if (!process.waitForStarted(1000) || !process.waitForFinished(1000)) {
        process.kill();
        process.waitForFinished(500);
        return false;
    }
    const qint64 self = QCoreApplication::applicationPid();
    const QStringList lines =
        QString::fromLatin1(process.readAllStandardOutput())
            .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const qint64 pid = line.trimmed().toLongLong();
        if (pid > 0 && pid != self) {
            return true;
        }
    }
    return false;
#else
    return false;
#endif
}

void recordPendingInstallerPid(qint64 pid)
{
    if (pid <= 0) {
        return;
    }
    PendingUpdate pending;
    if (readPendingUpdate(&pending) && pending.state == QLatin1String("installing")) {
        pending.installerPid = pid;
        writePendingUpdate(pending);
    }
}

void pumpUiEvents(int ms)
{
    const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + qMax(0, ms);
    while (true) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (QDateTime::currentMSecsSinceEpoch() >= deadline) {
            break;
        }
        QThread::msleep(15);
    }
}

// 启动安装更新时的轻量提示窗口，避免安装/准备期间没有任何可见反馈。
class UpdateSplash
{
public:
    UpdateSplash(const QString &title, const QString &detail)
    {
        m_widget = new QWidget(nullptr, Qt::SplashScreen | Qt::FramelessWindowHint
                                            | Qt::WindowStaysOnTopHint);
        m_widget->setAttribute(Qt::WA_QuitOnClose, false);
        m_widget->setObjectName(QStringLiteral("updateSplash"));
        m_widget->setFixedSize(360, 104);
        m_widget->setStyleSheet(QStringLiteral(
            "QWidget#updateSplash { background-color: #202124; border: 1px solid #3c4043; "
            "border-radius: 12px; }"
            "QLabel { color: #e8eaed; background: transparent; }"
            "QProgressBar { background-color: #3c4043; border: none; border-radius: 2px; }"
            "QProgressBar::chunk { background-color: #8ab4f8; border-radius: 2px; }"));

        auto *layout = new QVBoxLayout(m_widget);
        layout->setContentsMargins(22, 18, 22, 18);
        layout->setSpacing(6);
        auto *titleLabel = new QLabel(title, m_widget);
        titleLabel->setStyleSheet(
            QStringLiteral("font-size: 15px; font-weight: 600; color: #e8eaed;"));
        auto *detailLabel = new QLabel(detail, m_widget);
        detailLabel->setStyleSheet(QStringLiteral("font-size: 12px; color: #9aa0a6;"));
        auto *bar = new QProgressBar(m_widget);
        bar->setRange(0, 0);
        bar->setTextVisible(false);
        bar->setFixedHeight(4);
        layout->addWidget(titleLabel);
        layout->addWidget(detailLabel);
        layout->addSpacing(4);
        layout->addWidget(bar);

        if (const QScreen *screen = QGuiApplication::primaryScreen()) {
            const QRect area = screen->availableGeometry();
            m_widget->move(area.center().x() - m_widget->width() / 2,
                           area.center().y() - m_widget->height() / 2);
        }
    }

    ~UpdateSplash()
    {
        if (m_widget) {
            m_widget->close();
            delete m_widget;
            m_widget = nullptr;
        }
    }

    UpdateSplash(const UpdateSplash &) = delete;
    UpdateSplash &operator=(const UpdateSplash &) = delete;

    void show()
    {
        m_widget->show();
        m_widget->raise();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    }

private:
    QWidget *m_widget = nullptr;
};

void showInstallInProgressSplash()
{
    UpdateSplash splash(QStringLiteral("正在安装更新，请稍候…"),
                        QStringLiteral("安装完成后会自动启动新版本，请勿重复启动"));
    splash.show();
#if defined(Q_OS_MACOS)
    const qint64 start = QDateTime::currentMSecsSinceEpoch();
    const qint64 minUntil = start + kInstallSplashMinVisibleMs;
    const qint64 deadline = start + kBlockedSplashMaxWaitMs;
    while (true) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now >= deadline) {
            break;
        }
        PendingUpdate pending;
        const bool inProgress =
            readPendingUpdate(&pending) && isPendingInstalling(pending, now);
        if (now >= minUntil && !inProgress) {
            break;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(30);
    }
#else
    // Windows 安装器会在目录切换前等待所有 LiveMixStudio.exe 退出，
    // 重复启动的提示窗口只短暂展示，避免长时间占用进程。
    pumpUiEvents(1200);
#endif
}

// 自动升级最终失败时的兜底提示：显式给出官网地址，用户可手动下载并安装最新包。
void showManualDownloadFallbackDialog()
{
    auto *box = new QMessageBox(
        QMessageBox::Warning, QStringLiteral("更新失败"),
        QStringLiteral("自动更新失败，请前往官网 %1 下载并安装最新版本安装包。")
            .arg(Brand::downloadPage()),
        QMessageBox::NoButton, nullptr);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setWindowModality(Qt::ApplicationModal);
    box->setWindowFlag(Qt::WindowStaysOnTopHint, true);
    QPushButton *downloadButton = box->addButton(QStringLiteral("前往官网下载"),
                                                 QMessageBox::AcceptRole);
    QPushButton *closeButton = box->addButton(QStringLiteral("关闭"),
                                              QMessageBox::RejectRole);
    QObject::connect(downloadButton, &QPushButton::clicked, [] {
        QDesktopServices::openUrl(QUrl(Brand::downloadPage()));
    });
    box->setDefaultButton(closeButton);
    box->show();
    box->raise();
    box->activateWindow();
}

#if defined(Q_OS_WIN)
// 安装握手事件名必须与 LiveMixStudio.nsi 中的 SWAP_READY_EVENT / SWAP_FAILED_EVENT
// 保持一致，后续版本继续沿用，以便平滑升级。
constexpr wchar_t kUpdateSwapReadyEventName[] = L"LiveMixStudioUpdateSwapReady";
constexpr wchar_t kUpdateSwapFailedEventName[] = L"LiveMixStudioUpdateSwapFailed";
constexpr qint64 kWindowsInstallerWaitTimeoutMs = 15LL * 60 * 1000;

// Windows 新版安装器先把文件解压到暂存目录，准备完成后再通过命名事件通知当前进程退出并切换目录。
// 等待期间保持提示窗口并处理事件循环，用户在更新完成前重复双击会由单实例保护拦截。
class WindowsUpdateHandshake
{
public:
    enum class WaitResult
    {
        Ready,
        Failed,
        Exited,
        TimedOut,
    };

    WindowsUpdateHandshake()
    {
        m_ready = CreateEventW(nullptr, TRUE, FALSE, kUpdateSwapReadyEventName);
        m_failed = CreateEventW(nullptr, TRUE, FALSE, kUpdateSwapFailedEventName);
        if (m_ready) {
            ResetEvent(m_ready);
        }
        if (m_failed) {
            ResetEvent(m_failed);
        }
        if (!m_ready || !m_failed) {
            close();
        }
    }

    ~WindowsUpdateHandshake() { close(); }

    WindowsUpdateHandshake(const WindowsUpdateHandshake &) = delete;
    WindowsUpdateHandshake &operator=(const WindowsUpdateHandshake &) = delete;

    bool isValid() const { return m_ready && m_failed; }

    WaitResult waitForInstaller(qint64 installerPid, qint64 timeoutMs) const
    {
        if (!isValid()) {
            return WaitResult::TimedOut;
        }
        HANDLE handles[2] = {m_ready, m_failed};
        const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + timeoutMs;
        while (true) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            DWORD wait = WaitForMultipleObjects(2, handles, FALSE, 0);
            if (wait == WAIT_OBJECT_0) {
                return WaitResult::Ready;
            }
            if (wait == WAIT_OBJECT_0 + 1) {
                return WaitResult::Failed;
            }
            if (installerPid > 0 && !isProcessAlive(installerPid)) {
                // 安装器可能在退出前刚发出结果事件，再检查一次避免误判。
                wait = WaitForMultipleObjects(2, handles, FALSE, 0);
                if (wait == WAIT_OBJECT_0) {
                    return WaitResult::Ready;
                }
                if (wait == WAIT_OBJECT_0 + 1) {
                    return WaitResult::Failed;
                }
                return WaitResult::Exited;
            }
            if (QDateTime::currentMSecsSinceEpoch() >= deadline) {
                return WaitResult::TimedOut;
            }
            QThread::msleep(30);
        }
    }

private:
    void close()
    {
        if (m_ready) {
            CloseHandle(m_ready);
            m_ready = nullptr;
        }
        if (m_failed) {
            CloseHandle(m_failed);
            m_failed = nullptr;
        }
    }

    HANDLE m_ready = nullptr;
    HANDLE m_failed = nullptr;
};
#endif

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

// 升级助手被强杀或断电时可能遗留完整的新/旧应用副本、更新脚本目录与挂载点，
// 启动时统一清理，避免长期占用磁盘或残留挂载的 dmg。
void cleanupStaleMacUpdateResiduals()
{
    QDir dir(QCoreApplication::applicationDirPath());
    QString appPath;
    for (int i = 0; i < 6; ++i) {
        if (dir.dirName().endsWith(QStringLiteral(".app"))) {
            appPath = dir.absolutePath();
            break;
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    if (!appPath.isEmpty()) {
        QDir(appPath + QStringLiteral(".updating")).removeRecursively();
        QDir(appPath + QStringLiteral(".old")).removeRecursively();
    }

    const QDir tmpDir(QStringLiteral("/tmp"));
    const QFileInfoList entries = tmpDir.entryInfoList(
        {QStringLiteral("livemix-update-*"), QStringLiteral("livemix-mount-*")},
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::NoSort);
    for (const QFileInfo &entry : entries) {
        const QString path = entry.absoluteFilePath();
        if (entry.fileName().startsWith(QStringLiteral("livemix-mount-"))) {
            QProcess detach;
            detach.start(QStringLiteral("/usr/bin/hdiutil"),
                         {QStringLiteral("detach"), path, QStringLiteral("-force")});
            if (detach.waitForStarted(1000)) {
                detach.waitForFinished(3000);
            }
        }
        QDir(path).removeRecursively();
    }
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
    m_autoRetryTimer = new QTimer(this);
    m_autoRetryTimer->setSingleShot(true);
    connect(m_autoRetryTimer, &QTimer::timeout, this, [this] {
        if (m_autoRetryInfo.version.isEmpty()) {
            return;
        }
        startAutoDownload(m_autoRetryInfo);
    });
    connect(&BackendConnectivity::instance(), &BackendConnectivity::wentOnline, this, [this] {
        if (!m_pendingAutoCheck || m_checking) {
            return;
        }
        m_pendingAutoCheck = false;
        QObject *parentObject = m_pendingAutoCheckParent.data();
        m_pendingAutoCheckParent.clear();
        check(false, static_cast<QWidget *>(parentObject));
    });
}

void UpdateService::setConfigStore(ConfigStore *configStore)
{
    m_config = configStore;
}

bool UpdateService::hasPendingUpdate() const
{
    return QFileInfo::exists(pendingUpdatePath());
}

QString UpdateService::pendingUpdateVersion() const
{
    PendingUpdate pending;
    if (!readPendingUpdate(&pending)) {
        return QString();
    }
    // 其他平台的残留包或已升级到的版本不应提示“新版本已准备好”。
    if (pending.platform != currentPlatformKey()
        || !isNewerVersion(pending.version, currentVersion())) {
        return QString();
    }
    return pending.version;
}

bool UpdateService::installPendingUpdate()
{
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
    return false;
#else
    if (!hasPendingUpdate()) {
        return false;
    }
    const QString updatesDir = updatesDirectory();
    QLockFile lock(QDir(updatesDir).filePath(QStringLiteral("install.lock")));
    if (!lock.tryLock(0)) {
        // 另一个实例正在检查/准备安装；重复点击启动时给出提示并退出，
        // 不打开旧版本窗口，也不重复触发安装。
        qInfo() << "Another instance is handling pending update; showing progress and exiting";
        showInstallInProgressSplash();
        return true;
    }

    PendingUpdate pending;
    if (!readPendingUpdate(&pending)) {
        qWarning() << "Ignoring invalid pending update metadata:" << pendingUpdatePath();
        QFile::remove(pendingUpdatePath());
        return false;
    }

    const QString platform = currentPlatformKey();
    if (platform.isEmpty() || pending.platform != platform) {
        qWarning() << "Discarding pending update for other platform:" << pending.platform
                   << "current:" << platform;
        removePendingUpdate(true);
        return false;
    }
    if (!isNewerVersion(pending.version, currentVersion())) {
        // 已通过其他方式升级到该版本或更高版本，清理残留安装包。
        qInfo() << "Discarding pending update" << pending.version
                << "; current version is" << currentVersion();
        removePendingUpdate(true);
        return false;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (pending.state == QLatin1String("installing")) {
        if (isPendingInstalling(pending, now)) {
            // 上次启动已拉起安装程序/升级脚本且仍在运行：等待安装结束，
            // 避免重复点击时打开旧版本或并发安装。
            lock.unlock();
            qInfo() << "Pending update is already installing; waiting for completion";
            showInstallInProgressSplash();
            return true;
        }
        qWarning() << "Recovering abandoned pending update install; version"
                   << pending.version;
        pending.state = QStringLiteral("downloaded");
        pending.installerPid = 0;
        writePendingUpdate(pending);
    }

    if (pending.attempts >= kMaxPendingInstallAttempts) {
        reportFailure(QStringLiteral("自动更新多次安装失败，已放弃该更新包"),
                      QStringLiteral("version=%1; attempts=%2; lastAttemptAt=%3")
                          .arg(pending.version)
                          .arg(pending.attempts)
                          .arg(pending.lastAttemptAt));
        removePendingUpdate(true);
        showManualDownloadFallbackDialog();
        return false;
    }

    if (pending.attempts > 0 && pending.lastAttemptAt > 0
        && now >= pending.lastAttemptAt
        && now - pending.lastAttemptAt < kPendingInstallCooldownMs) {
        // 上次安装失败或用户取消了授权：冷却期内不再打扰，继续启动当前版本。
        qInfo() << "Skipping pending update install during retry cooldown; version"
                << pending.version;
        return false;
    }

    if (hasOtherRunningInstance()) {
        // 已有旧版本实例在运行：Windows 安装器需要等待所有实例退出才能覆盖文件，
        // 此时直接安装会卡住或失败。本次先正常启动，等用户关闭旧实例后再安装。
        qInfo() << "Another LiveMix Studio instance is running; deferring pending update install";
        return false;
    }

    // 从校验安装包开始就显示轻量提示窗口，覆盖哈希校验与安装准备阶段。
    UpdateSplash splash(QStringLiteral("正在安装更新 v%1…")
                            .arg(versionWithoutPrefix(pending.version)),
                        QStringLiteral("正在准备安装，完成后将自动启动新版本"));
    splash.show();
    const qint64 splashShownAt = QDateTime::currentMSecsSinceEpoch();

    const QString filePath = pendingPackagePath(pending);
    const QFileInfo packageInfo(filePath);
    if (!packageInfo.isFile() || packageInfo.size() <= 0) {
        reportFailure(QStringLiteral("待安装更新包不存在或为空"),
                      QStringLiteral("path=%1; version=%2").arg(filePath, pending.version));
        removePendingUpdate(false);
        return false;
    }
    if (!pending.sha256.isEmpty()) {
        QString digest;
        if (!computeFileSha256(filePath, &digest)) {
            reportFailure(QStringLiteral("待安装更新包读取失败，无法校验完整性"),
                          QStringLiteral("path=%1; version=%2").arg(filePath, pending.version));
            removePendingUpdate(true);
            return false;
        }
        if (digest.compare(pending.sha256, Qt::CaseInsensitive) != 0) {
            reportFailure(QStringLiteral("待安装更新包校验失败，SHA256 不匹配"),
                          QStringLiteral("path=%1; expected=%2; actual=%3")
                              .arg(filePath, pending.sha256, digest));
            removePendingUpdate(true);
            return false;
        }
    }

    // 启动安装前先记录为 installing 状态、尝试次数与时间：
    // 重复启动的实例据此等待而不会打开旧版本，安装失败后也会进入冷却期。
    pending.state = QStringLiteral("installing");
    pending.installerPid = 0;
    pending.attempts += 1;
    pending.lastAttemptAt = now;
    if (!writePendingUpdate(pending)) {
        reportFailure(QStringLiteral("记录待安装更新状态失败"),
                      QStringLiteral("path=%1; version=%2")
                          .arg(pendingUpdatePath(), pending.version));
        return false;
    }

    UpdateInfo info;
    info.version = pending.version;
    info.url = pending.url;
    info.sha256 = pending.sha256;
    qint64 startedPid = 0;
#if defined(Q_OS_WIN)
    WindowsUpdateHandshake handshake;
#endif
    const InstallOutcome outcome = beginInstall(info, filePath, nullptr, true, &startedPid);
    if (outcome == InstallOutcome::Started) {
        if (startedPid > 0) {
            recordPendingInstallerPid(startedPid);
        }
#if defined(Q_OS_WIN)
        // 新版安装器会先解压到暂存目录再通知进程退出切换；等待期间保持提示窗口不退出。
        if (handshake.isValid() && startedPid > 0) {
            const WindowsUpdateHandshake::WaitResult waitResult =
                handshake.waitForInstaller(startedPid, kWindowsInstallerWaitTimeoutMs);
            if (waitResult == WindowsUpdateHandshake::WaitResult::Ready) {
                qInfo() << "Update installer is ready to swap; exiting for installation:"
                        << pending.version;
                return true;
            }
            auto finishFailedAttempt = [&] {
                pending.state = QStringLiteral("downloaded");
                pending.installerPid = 0;
                if (pending.attempts >= kMaxPendingInstallAttempts) {
                    reportFailure(QStringLiteral("自动更新多次安装失败，已放弃该更新包"),
                                  QStringLiteral("version=%1; attempts=%2")
                                      .arg(pending.version)
                                      .arg(pending.attempts));
                    removePendingUpdate(true);
                } else {
                    writePendingUpdate(pending);
                }
            };
            if (waitResult == WindowsUpdateHandshake::WaitResult::Failed) {
                qWarning() << "Update installer reported failure before swap; version"
                           << pending.version;
                // 安装器已直接弹出官网手动下载兜底提示，此处恢复状态后继续启动当前版本。
                finishFailedAttempt();
                return false;
            }
            const bool timedOut =
                waitResult == WindowsUpdateHandshake::WaitResult::TimedOut;
            const QString reason =
                timedOut ? QStringLiteral("安装程序超时未完成")
                         : QStringLiteral("安装程序异常退出");
            reportFailure(QStringLiteral("自动更新：%1").arg(reason),
                          QStringLiteral("version=%1; installerPid=%2")
                              .arg(pending.version)
                              .arg(startedPid));
            finishFailedAttempt();
            // 安装器未给出任何提示即失败或超时：由客户端兜底引导手动下载最新包。
            showManualDownloadFallbackDialog();
            return false;
        }
#endif
        const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - splashShownAt;
        if (elapsed < kInstallSplashMinVisibleMs) {
            pumpUiEvents(static_cast<int>(kInstallSplashMinVisibleMs - elapsed));
        }
        qInfo() << "Starting pending update install:" << pending.version << filePath;
        return true;
    }
    if (outcome == InstallOutcome::Failed) {
        removePendingUpdate(true);
        return false;
    }
    // Deferred（如取消授权或准备失败）：恢复为待安装状态，冷却期后下次启动再试。
    pending.state = QStringLiteral("downloaded");
    pending.installerPid = 0;
    writePendingUpdate(pending);
    return false;
#endif
}

void UpdateService::cleanupOrphanedUpdateFiles()
{
    const QString updatesDir = updatesDirectory();
    if (!QDir(updatesDir).exists() || hasOtherRunningInstance()) {
        return;
    }
    QLockFile lock(QDir(updatesDir).filePath(QStringLiteral("install.lock")));
    if (!lock.tryLock(0)) {
        // 另一个实例正在准备/执行安装，避免误删正在使用的文件。
        return;
    }

    // 只有待安装元数据有效时才保留其指向的安装包；元数据损坏/非法时
    // 一并清理，对应的安装包按孤儿文件处理。
    PendingUpdate pending;
    const bool pendingValid =
        readPendingUpdate(&pending) && isSafePackageFileName(pending.fileName);
    if (!pendingValid && QFileInfo::exists(pendingUpdatePath())) {
        QFile::remove(pendingUpdatePath());
    }
    const QString keepFileName = pendingValid ? pending.fileName : QString();

    const QDir dir(updatesDir);
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
        QDir::NoSort);
    for (const QFileInfo &entry : entries) {
        const QString name = entry.fileName();
        if (name == QLatin1String("pending-update.json")
            || name == QLatin1String("install.lock") || name == keepFileName) {
            continue;
        }
        // 只处理升级流程产生的已知文件，避免误删意外放入该目录的其它文件。
        const bool package = name.startsWith(QStringLiteral("LiveMixStudio-"))
            && (name.endsWith(QStringLiteral(".exe")) || name.endsWith(QStringLiteral(".dmg"))
                || name.endsWith(QStringLiteral(".bin"))
                || name.endsWith(QStringLiteral(".zip")));
        const bool part = name.endsWith(QStringLiteral(".part"));
        const bool extracted = entry.isDir() && name == QLatin1String("extracted");
        const bool status = name == QLatin1String("install-status.txt")
            || name == QLatin1String("install-status.txt.tmp");
        if (!package && !part && !extracted && !status) {
            continue;
        }
        if (entry.isDir()) {
            QDir(entry.absoluteFilePath()).removeRecursively();
        } else {
            QFile::remove(entry.absoluteFilePath());
        }
    }
#if defined(Q_OS_MACOS)
    cleanupStaleMacUpdateResiduals();
#endif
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

    UpdateInfo info;
    info.version = remoteVersion;
    info.releaseNotes = data.value(QStringLiteral("releaseNotes")).toString().trimmed();

    auto reportMissingAsset = [this, &data, remoteVersion] {
        reportFailure(
            QStringLiteral("检查更新失败：当前平台缺少可用安装包或下载配置有误"),
            QStringLiteral("remoteVersion=%1; platform=%2; osArch=%3; data=%4")
                .arg(remoteVersion, QSysInfo::productType(),
                     QSysInfo::currentCpuArchitecture(),
                     QString::fromUtf8(
                         QJsonDocument(data).toJson(QJsonDocument::Compact).left(500))));
    };

    if (!userInitiated) {
        if (m_config && m_config->config().update.skippedVersion == remoteVersion) {
            return;
        }
        if (!selectPlatformAsset(data, &info)) {
            // 自动检查保持静默：仅上报，不弹出打扰用户的提示。
            reportMissingAsset();
            return;
        }
        // 新发现版本：静默下载，成功后写入待安装状态，下次启动自动安装。
        m_autoRetryCount = 0;
        startAutoDownload(info);
        return;
    }

    if (!selectPlatformAsset(data, &info)) {
        // 手动检查保持原有提示：引导用户前往官网手动下载。
        reportMissingAsset();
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
                    QStringLiteral("发现新版本 v%1，但当前平台缺少可用的安装包或下载地址配置有误，"
                                   "无法自动升级。\n\n请前往官网 %2 下载并安装最新版本安装包。")
                        .arg(versionWithoutPrefix(version), Brand::downloadPage()),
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
    if (clicked == skipButton) {
        discardPendingUpdateIfVersion(version);
        emit pendingUpdateChanged();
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
                                   "可前往官网 %2 下载并安装最新版本安装包升级。")
                        .arg(reason, Brand::downloadPage()),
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
                    QStringLiteral("发现新版本 v%1（当前 v%2）\n\n%3")
                        .arg(versionWithoutPrefix(info.version),
                             versionWithoutPrefix(currentVersion()), notes),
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
        discardPendingUpdateIfVersion(info.version);
        emit pendingUpdateChanged();
    }
    Q_UNUSED(laterButton);
}

void UpdateService::startDownload(const UpdateInfo &info, QWidget *parent)
{
    if (m_downloadReply) {
        return;
    }
    // 手动下载优先：中止后台静默下载，并清理旧版本的待安装状态。
    cancelAutoDownload();
    removePendingUpdate(true);
    emit pendingUpdateChanged();

    const QString updatesDir = updatesDirectory();
    QDir().mkpath(updatesDir);
    const QString extension = packageExtension();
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

    auto *progress = new QProgressDialog(
        QStringLiteral("正在下载更新 v%1…").arg(versionWithoutPrefix(info.version)),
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
                beginInstall(info, filePath, parent, false);
            });
}

void UpdateService::startAutoDownload(const UpdateInfo &info)
{
    if (info.url.isEmpty() || !isNewerVersion(info.version, currentVersion())) {
        return;
    }
    if (m_downloadReply) {
        // 手动下载正在进行，以后台重试的方式稍后再处理。
        scheduleAutoDownloadRetry(info);
        return;
    }
    if (m_autoDownloadReply) {
        if (m_autoDownloadInfo.version == info.version
            && m_autoDownloadInfo.url == info.url
            && m_autoDownloadInfo.sha256 == info.sha256) {
            return;
        }
        cancelAutoDownload();
    }

    const QString platform = currentPlatformKey();
    if (platform.isEmpty()) {
        return;
    }

    PendingUpdate existingPending;
    if (readPendingUpdate(&existingPending) && existingPending.platform == platform) {
        const QFileInfo pendingFile(pendingPackagePath(existingPending));
        if (existingPending.version == info.version && pendingFile.isFile()
            && pendingFile.size() > 0) {
            // 该版本已完整下载并通过校验，无需重复下载。
            qInfo() << "Update package already downloaded for version" << info.version;
            m_autoRetryTimer->stop();
            m_autoRetryInfo = UpdateInfo();
            m_autoRetryCount = 0;
            return;
        }
        if (isNewerVersion(existingPending.version, info.version)) {
            // 本地已有更高版本的待安装包（如服务端回退），保留更高版本。
            qInfo() << "Keeping newer pending update" << existingPending.version;
            return;
        }
    }

    const QString updatesDir = updatesDirectory();
    if (!QDir().mkpath(updatesDir)) {
        const QString message = QStringLiteral("自动更新：无法创建更新目录");
        reportFailure(message, updatesDir);
        scheduleAutoDownloadRetry(info);
        return;
    }
    // 清理异常退出遗留的半成品下载文件。
    const QDir dir(updatesDir);
    const QStringList staleParts =
        dir.entryList({QStringLiteral("*.part")}, QDir::Files | QDir::NoSymLinks);
    for (const QString &name : staleParts) {
        QFile::remove(dir.filePath(name));
    }

    const QString fileName = QStringLiteral("LiveMixStudio-%1-setup%2")
                                 .arg(safeFileName(info.version), packageExtension());
    const QString finalPath = dir.filePath(fileName);
    const QString partPath = finalPath + QStringLiteral(".part");
    QFile::remove(partPath);

    auto *file = new QFile(partPath);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString error = file->errorString();
        delete file;
        const QString message = QStringLiteral("自动更新：无法写入更新文件");
        reportFailure(message, QStringLiteral("path=%1; error=%2").arg(partPath, error));
        scheduleAutoDownloadRetry(info);
        return;
    }

    m_autoHash.reset();
    m_autoDownloadInfo = info;
    m_autoDownloadFile = file;
    m_autoDownloadPartPath = partPath;
    m_autoDownloadFinalPath = finalPath;
    m_autoRetryTimer->stop();
    const int downloadId = ++m_autoDownloadId;

    QNetworkRequest request(QUrl(info.url));
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiveMixStudio/%1").arg(currentVersion()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(kDownloadTimeoutMs);

    QNetworkReply *reply = m_network->get(request);
    m_autoDownloadReply = reply;
    auto writeError = QSharedPointer<QString>::create();
    connect(reply, &QNetworkReply::readyRead, this,
            [this, reply, file, writeError, downloadId] {
                if (downloadId != m_autoDownloadId || reply != m_autoDownloadReply) {
                    return;
                }
                const QByteArray chunk = reply->readAll();
                if (chunk.isEmpty()) {
                    return;
                }
                m_autoHash.addData(chunk);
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
            [this, reply, file, info, partPath, finalPath, writeError, downloadId] {
                if (downloadId != m_autoDownloadId || reply != m_autoDownloadReply) {
                    return;
                }
                const int status =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const bool networkOk = reply->error() == QNetworkReply::NoError;
                const QString errorString = reply->errorString();
                const qint64 expectedSize =
                    reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
                if (!file->flush() && writeError->isEmpty()) {
                    *writeError = file->errorString().isEmpty()
                        ? QStringLiteral("刷新文件失败")
                        : file->errorString();
                }
                file->close();
                delete file;
                m_autoDownloadReply = nullptr;
                m_autoDownloadFile = nullptr;
                m_autoDownloadPartPath.clear();
                m_autoDownloadFinalPath.clear();
                reply->deleteLater();

                auto failAutoDownload = [this, info](const QString &message,
                                                     const QString &detail) {
                    reportFailure(message, detail);
                    scheduleAutoDownloadRetry(info);
                };

                if (!writeError->isEmpty()) {
                    QFile::remove(partPath);
                    const QString message = QStringLiteral("自动更新：更新包写入本地失败");
                    failAutoDownload(message,
                                     QStringLiteral("path=%1; error=%2")
                                         .arg(partPath, *writeError));
                    return;
                }
                if (!networkOk || status != 200) {
                    QFile::remove(partPath);
                    const QString message =
                        QStringLiteral("自动更新：更新包下载失败（HTTP %1）").arg(status);
                    failAutoDownload(message,
                                     QStringLiteral("url=%1; status=%2; error=%3")
                                         .arg(info.url)
                                         .arg(status)
                                         .arg(errorString));
                    return;
                }
                const QString digest = QString::fromLatin1(m_autoHash.result().toHex());
                if (!info.sha256.isEmpty()
                    && digest.compare(info.sha256, Qt::CaseInsensitive) != 0) {
                    QFile::remove(partPath);
                    failAutoDownload(QStringLiteral("自动更新：更新包校验失败，SHA256 不匹配"),
                                     QStringLiteral("expected=%1 actual=%2")
                                         .arg(info.sha256, digest));
                    return;
                }
                const QFileInfo partInfo(partPath);
                if (!partInfo.isFile() || partInfo.size() <= 0) {
                    QFile::remove(partPath);
                    failAutoDownload(QStringLiteral("自动更新：下载的更新包为空"),
                                     QStringLiteral("path=%1; version=%2")
                                         .arg(partPath, info.version));
                    return;
                }
                if (expectedSize > 0 && partInfo.size() != expectedSize) {
                    QFile::remove(partPath);
                    failAutoDownload(QStringLiteral("自动更新：更新包下载不完整"),
                                     QStringLiteral("path=%1; expectedSize=%2; actualSize=%3")
                                         .arg(partPath)
                                         .arg(expectedSize)
                                         .arg(partInfo.size()));
                    return;
                }

                QFile::remove(finalPath);
                if (!QFile::rename(partPath, finalPath)) {
                    QFile::remove(partPath);
                    failAutoDownload(QStringLiteral("自动更新：保存更新包失败"),
                                     QStringLiteral("from=%1; to=%2")
                                         .arg(partPath, finalPath));
                    return;
                }

                PendingUpdate oldPending;
                const bool hadOldPending = readPendingUpdate(&oldPending);
                PendingUpdate pending;
                pending.version = info.version;
                pending.fileName = QFileInfo(finalPath).fileName();
                pending.sha256 = info.sha256.trimmed().toLower();
                pending.url = info.url;
                pending.platform = currentPlatformKey();
                pending.downloadedAt = QDateTime::currentMSecsSinceEpoch();
                if (!writePendingUpdate(pending)) {
                    QFile::remove(finalPath);
                    failAutoDownload(QStringLiteral("自动更新：保存待安装状态失败"),
                                     QStringLiteral("path=%1").arg(pendingUpdatePath()));
                    return;
                }
                if (hadOldPending && oldPending.fileName != pending.fileName
                    && isSafePackageFileName(oldPending.fileName)) {
                    QFile::remove(pendingPackagePath(oldPending));
                }
                m_autoRetryTimer->stop();
                m_autoRetryInfo = UpdateInfo();
                m_autoRetryCount = 0;
                qInfo() << "Update package downloaded for version" << info.version
                        << "; it will be installed on next launch";
                emit pendingUpdateChanged();
            });
}

void UpdateService::cancelAutoDownload()
{
    ++m_autoDownloadId;
    if (m_autoDownloadReply) {
        QNetworkReply *reply = m_autoDownloadReply.data();
        m_autoDownloadReply = nullptr;
        QObject::disconnect(reply, nullptr, this, nullptr);
        reply->abort();
        reply->deleteLater();
    }
    if (m_autoDownloadFile) {
        m_autoDownloadFile->close();
        delete m_autoDownloadFile;
        m_autoDownloadFile = nullptr;
    }
    if (!m_autoDownloadPartPath.isEmpty()) {
        QFile::remove(m_autoDownloadPartPath);
    }
    m_autoDownloadPartPath.clear();
    m_autoDownloadFinalPath.clear();
    m_autoDownloadInfo = UpdateInfo();
    if (m_autoRetryTimer) {
        m_autoRetryTimer->stop();
    }
    m_autoRetryInfo = UpdateInfo();
    m_autoRetryCount = 0;
}

void UpdateService::scheduleAutoDownloadRetry(const UpdateInfo &info)
{
    if (info.version.isEmpty() || m_autoRetryCount >= kMaxAutoDownloadRetries
        || !m_autoRetryTimer) {
        return;
    }
    const int index = qMin(m_autoRetryCount, kMaxAutoDownloadRetries - 1);
    m_autoRetryCount += 1;
    m_autoRetryInfo = info;
    m_autoRetryTimer->start(kAutoDownloadRetryDelaysMs[index]);
}

UpdateService::InstallOutcome UpdateService::beginInstall(const UpdateInfo &info,
                                                          const QString &filePath, QWidget *parent,
                                                          bool silent, qint64 *startedPid)
{
    if (startedPid) {
        *startedPid = 0;
    }
#if defined(Q_OS_WIN)
    Q_UNUSED(info);
    QWidget *dialogParent = silent ? nullptr : parent;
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
        if (!silent) {
            QGuiApplication::setOverrideCursor(Qt::WaitCursor);
        }
        const bool extracted = extractWindowsInstaller(filePath, extractDir, &exePath, &error);
        if (!silent) {
            QGuiApplication::restoreOverrideCursor();
        }
        if (!extracted) {
            QFile::remove(filePath);
            QDir(extractDir).removeRecursively();
            const QString message = QStringLiteral("解压更新包失败");
            failUpdate(dialogParent, message, error,
                       QStringLiteral("%1：%2").arg(message, error));
            return InstallOutcome::Failed;
        }
        installerPath = exePath;
    } else if (!magic.startsWith(QByteArrayLiteral("MZ"))) {
        QFile::remove(filePath);
        const QString message = QStringLiteral("更新包格式无法识别");
        failUpdate(dialogParent, message, filePath, message);
        return InstallOutcome::Failed;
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
            if (!silent) {
                QMessageBox::information(parent, QStringLiteral("已取消升级"),
                                         QStringLiteral("已取消系统权限确认，当前版本未更新。"));
            }
            return InstallOutcome::Deferred;
        }
        const QString message = QStringLiteral("启动安装程序失败（错误码 %1）").arg(error);
        failUpdate(dialogParent, message, installerPath, message);
        return InstallOutcome::Deferred;
    }
    if (sei.hProcess) {
        if (startedPid) {
            *startedPid = static_cast<qint64>(GetProcessId(sei.hProcess));
        }
        CloseHandle(sei.hProcess);
    }
    if (silent && startedPid && *startedPid > 0) {
        recordPendingInstallerPid(*startedPid);
    }
    qInfo() << "Starting silent update installer" << installerPath;
    if (!silent) {
        QTimer::singleShot(300, [] { QCoreApplication::quit(); });
    }
    return InstallOutcome::Started;
#elif defined(Q_OS_MACOS)
    QWidget *dialogParent = silent ? nullptr : parent;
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
        if (!silent) {
            QMessageBox::information(
                parent, QStringLiteral("无法自动安装"),
                QStringLiteral("当前运行环境不是 .app 应用包，无法自动覆盖安装。"
                               "请前往官网 %1 下载并安装最新版本安装包。")
                    .arg(Brand::downloadPage()));
            QDesktopServices::openUrl(QUrl(Brand::downloadPage()));
        }
        return InstallOutcome::Failed;
    }
    if (!isPackagedAppBundle(appPath)) {
        reportFailure(QStringLiteral("当前为开发构建，不支持自动覆盖安装"),
                      QStringLiteral("appPath=%1; version=%2").arg(appPath, info.version));
        if (!silent) {
            QMessageBox::information(
                parent, QStringLiteral("无法自动安装"),
                QStringLiteral("当前为开发构建，不支持自动覆盖安装。"
                               "请前往官网 %1 下载并安装最新版本安装包。")
                    .arg(Brand::downloadPage()));
            QDesktopServices::openUrl(QUrl(Brand::downloadPage()));
        }
        return InstallOutcome::Failed;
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
        failUpdate(dialogParent, message, updateDir, message);
        return InstallOutcome::Deferred;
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

    // 静默启动安装且应用目录可写时：先在旧版本仍显示提示窗口期间完成
    // 挂载、校验与复制（prepare），旧进程退出后只做快速替换，缩短无界面空窗期。
    const bool parentWritable = QFileInfo(QFileInfo(appPath).absolutePath()).isWritable();
    if (silent && parentWritable) {
        const QString preparePath = QDir(updateDir).filePath(QStringLiteral("prepare.sh"));
        const QString finalizePath = QDir(updateDir).filePath(QStringLiteral("finalize.sh"));
        const QString statusPath =
            QDir(updatesDirectory()).filePath(QStringLiteral("install-status.txt"));
        QFile::remove(statusPath);

        const QString prepareScript = QStringLiteral(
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
            "rm -rf \"$APP.updating\"\n"
            "/usr/bin/ditto \"$SRC\" \"$APP.updating\" || exit 4\n"
            "/usr/bin/xattr -dr com.apple.quarantine \"$APP.updating\" >/dev/null 2>&1 || true\n"
            "exit 0\n")
                                    .arg(shellQuote(updateDir), shellQuote(filePath),
                                         shellQuote(appPath), shellQuote(mountPath),
                                         shellQuote(expectedVersion));
        const QString finalizeScript = QStringLiteral(
            "#!/bin/sh\n"
            "APP=%1\n"
            "rm -rf \"$APP.old\"\n"
            "mv \"$APP\" \"$APP.old\" || { rm -rf \"$APP.updating\"; exit 5; }\n"
            "mv \"$APP.updating\" \"$APP\" || { mv \"$APP.old\" \"$APP\"; exit 6; }\n"
            "rm -rf \"$APP.old\"\n"
            "exit 0\n")
                                           .arg(shellQuote(appPath));
        const QString silentLaunchScript = QStringLiteral(
            "#!/bin/sh\n"
            "PID=%1\n"
            "APP=%2\n"
            "PREPARE=%3\n"
            "FINALIZE=%4\n"
            "UPDATEDIR=%5\n"
            "STATUS=%6\n"
            "PENDING=%7\n"
            "FAILFILE=%8\n"
            "write_status() {\n"
            "  printf '%s\\n' \"$1\" > \"$STATUS.tmp\" 2>/dev/null || return 0\n"
            "  /bin/mv \"$STATUS.tmp\" \"$STATUS\" >/dev/null 2>&1 || true\n"
            "}\n"
            "fallback() {\n"
            "  CODE=\"${1:-1}\"\n"
            "  printf 'kind=update_helper\\nexitCode=%s\\nmessage=update helper script failed\\n' \"$CODE\" > \"$FAILFILE\" 2>/dev/null\n"
            "  if [ ! -d \"$APP\" ] && [ -d \"$APP.old\" ]; then\n"
            "    /bin/mv \"$APP.old\" \"$APP\" >/dev/null 2>&1\n"
            "  fi\n"
            "  /bin/rm -rf \"$APP.updating\" >/dev/null 2>&1\n"
            "  /usr/bin/open -n \"$APP\" >/dev/null 2>&1\n"
            "  /bin/rm -rf \"$UPDATEDIR\" >/dev/null 2>&1\n"
            "  exit 1\n"
            "}\n"
            "write_status preparing\n"
            "/bin/sh \"$PREPARE\"\n"
            "CODE=$?\n"
            "if [ \"$CODE\" -ne 0 ]; then\n"
            "  write_status \"failed:$CODE\"\n"
            "  /bin/rm -rf \"$APP.updating\" >/dev/null 2>&1\n"
            "  if ! /bin/kill -0 \"$PID\" 2>/dev/null; then\n"
            "    /usr/bin/open -n \"$APP\" >/dev/null 2>&1\n"
            "  fi\n"
            "  /bin/rm -rf \"$UPDATEDIR\" >/dev/null 2>&1\n"
            "  exit 1\n"
            "fi\n"
            "write_status ready\n"
            "while /bin/kill -0 \"$PID\" 2>/dev/null; do /bin/sleep 0.1; done\n"
            "PARENT=$(/usr/bin/dirname \"$APP\")\n"
            "if [ -w \"$PARENT\" ]; then\n"
            "  /bin/sh \"$FINALIZE\" || fallback $?\n"
            "else\n"
            "  /usr/bin/osascript -e \"do shell script \\\"/bin/sh $FINALIZE\\\" "
            "with administrator privileges\" || fallback $?\n"
            "fi\n"
            "/bin/rm -f \"$STATUS\" >/dev/null 2>&1\n"
            "/usr/bin/open -n \"$APP\"\n"
            "/bin/rm -rf \"$UPDATEDIR\" >/dev/null 2>&1\n"
            "exit 0\n")
                                               .arg(QString::number(getpid()), shellQuote(appPath),
                                                    shellQuote(preparePath),
                                                    shellQuote(finalizePath),
                                                    shellQuote(updateDir), shellQuote(statusPath),
                                                    shellQuote(pendingUpdatePath()),
                                                    shellQuote(helperFailPath));

        QString scriptError;
        if (!writeScript(preparePath, prepareScript, &scriptError)
            || !writeScript(finalizePath, finalizeScript, &scriptError)
            || !writeScript(launchPath, silentLaunchScript, &scriptError)) {
            QFile::remove(preparePath);
            QFile::remove(finalizePath);
            QFile::remove(launchPath);
            QDir(updateDir).removeRecursively();
            const QString message = QStringLiteral("写入更新脚本失败");
            failUpdate(dialogParent, message,
                       scriptError.isEmpty() ? updateDir : scriptError, message);
            return InstallOutcome::Deferred;
        }

        qint64 helperPid = 0;
        if (!QProcess::startDetached(QStringLiteral("/bin/sh"), {launchPath}, QString(),
                                     &helperPid)) {
            QFile::remove(preparePath);
            QFile::remove(finalizePath);
            QFile::remove(launchPath);
            QDir(updateDir).removeRecursively();
            const QString message = QStringLiteral("启动更新脚本失败");
            failUpdate(dialogParent, message,
                       QStringLiteral("script=%1; error=startDetached failed").arg(launchPath),
                       message);
            return InstallOutcome::Deferred;
        }
        if (startedPid) {
            *startedPid = helperPid;
        }
        if (helperPid > 0) {
            recordPendingInstallerPid(helperPid);
        }
        qInfo() << "Starting macOS update prepare helper" << launchPath;

        auto readStatus = [&statusPath]() {
            QFile statusFile(statusPath);
            if (!statusFile.open(QIODevice::ReadOnly)) {
                return QString();
            }
            return QString::fromUtf8(statusFile.readAll()).trimmed();
        };
        const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + 180000;
        while (true) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            const QString status = readStatus();
            if (status == QLatin1String("ready")) {
                QFile::remove(statusPath);
                return InstallOutcome::Started;
            }
            if (status.startsWith(QLatin1String("failed"))) {
                QFile::remove(statusPath);
                reportFailure(QStringLiteral("自动更新：准备安装包失败"),
                              QStringLiteral("status=%1; version=%2; path=%3")
                                  .arg(status, info.version, filePath));
                QDir(updateDir).removeRecursively();
                return InstallOutcome::Deferred;
            }
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            if (helperPid > 0 && !isProcessAlive(helperPid)) {
                // 再读一次，避免 helper 写完状态后立即退出的竞态。
                const QString finalStatus = readStatus();
                if (finalStatus == QLatin1String("ready")) {
                    QFile::remove(statusPath);
                    return InstallOutcome::Started;
                }
                QFile::remove(statusPath);
                reportFailure(
                    QStringLiteral("自动更新：准备安装包失败"),
                    QStringLiteral("helper exited unexpectedly; status=%1; version=%2; path=%3")
                        .arg(finalStatus, info.version, filePath));
                QDir(updateDir).removeRecursively();
                return InstallOutcome::Deferred;
            }
            if (now >= deadline) {
                if (helperPid > 0) {
                    ::kill(static_cast<pid_t>(helperPid), SIGTERM);
                }
                QFile::remove(statusPath);
                reportFailure(QStringLiteral("自动更新：准备安装包超时"),
                              QStringLiteral("version=%1; path=%2")
                                  .arg(info.version, filePath));
                QDir(updateDir).removeRecursively();
                return InstallOutcome::Deferred;
            }
            QThread::msleep(25);
        }
    }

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
        "SILENT=%7\n"
        "PENDING=%8\n"
        "fallback() {\n"
        "  CODE=\"${1:-1}\"\n"
        "  printf 'kind=update_helper\\nexitCode=%s\\nmessage=update helper script failed\\n' \"$CODE\" > \"$FAILFILE\" 2>/dev/null\n"
        "  if [ ! -d \"$APP\" ] && [ -d \"$APP.old\" ]; then\n"
        "    /bin/mv \"$APP.old\" \"$APP\" >/dev/null 2>&1\n"
        "  fi\n"
        "  /bin/rm -rf \"$APP.updating\" >/dev/null 2>&1\n"
        "  if [ \"$SILENT\" = \"1\" ]; then\n"
        "    /usr/bin/open -n \"$APP\" >/dev/null 2>&1\n"
        "  else\n"
        "    /usr/bin/open \"$APP\" >/dev/null 2>&1\n"
        "  fi\n"
        "  if [ \"$SILENT\" = \"0\" ]; then\n"
        "    ( /usr/bin/osascript -e 'display dialog \"自动升级失败，已恢复并重新打开旧版本。"
        "请前往官网 %5 下载并安装最新版本安装包。\" buttons {\"知道了\"} "
        "default button 1 with title \"LiveMix Studio\"' >/dev/null 2>&1 & )\n"
        "  fi\n"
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
        "if [ \"$SILENT\" = \"1\" ]; then\n"
        "  /usr/bin/open -n \"$APP\"\n"
        "else\n"
        "  /usr/bin/open \"$APP\"\n"
        "fi\n"
        "/bin/rm -rf \"$UPDATEDIR\" >/dev/null 2>&1\n"
        "exit 0\n")
                                      .arg(QString::number(getpid()), shellQuote(appPath),
                                           shellQuote(installPath), shellQuote(updateDir),
                                           Brand::downloadPage(),
                                           shellQuote(helperFailPath),
                                           silent ? QStringLiteral("1") : QStringLiteral("0"),
                                           shellQuote(pendingUpdatePath()));

    QString scriptError;
    if (!writeScript(installPath, installScript, &scriptError)
        || !writeScript(launchPath, launchScript, &scriptError)) {
        QFile::remove(installPath);
        QFile::remove(launchPath);
        QDir(updateDir).removeRecursively();
        const QString message = QStringLiteral("写入更新脚本失败");
        failUpdate(dialogParent, message,
                   scriptError.isEmpty() ? updateDir : scriptError, message);
        return InstallOutcome::Deferred;
    }

    qint64 helperPid = 0;
    if (!QProcess::startDetached(QStringLiteral("/bin/sh"), {launchPath}, QString(),
                                 &helperPid)) {
        QFile::remove(installPath);
        QFile::remove(launchPath);
        QDir(updateDir).removeRecursively();
        const QString message = QStringLiteral("启动更新脚本失败");
        failUpdate(dialogParent, message,
                   QStringLiteral("script=%1; error=startDetached failed").arg(launchPath),
                   message);
        return InstallOutcome::Deferred;
    }
    if (startedPid) {
        *startedPid = helperPid;
    }
    if (silent && helperPid > 0) {
        recordPendingInstallerPid(helperPid);
    }
    qInfo() << "Starting macOS update helper" << launchPath;
    if (!silent) {
        QTimer::singleShot(200, [] { QCoreApplication::quit(); });
    }
    return InstallOutcome::Started;
#else
    Q_UNUSED(info);
    Q_UNUSED(filePath);
    Q_UNUSED(parent);
    Q_UNUSED(silent);
    Q_UNUSED(startedPid);
    return InstallOutcome::Failed;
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
        showManualDownloadFallbackDialog();
        return;
    }
    QMessageBox box(QMessageBox::Warning, QStringLiteral("更新失败"),
                    QStringLiteral("%1\n\n自动更新失败，请前往官网 %2 下载并安装最新版本安装包。")
                        .arg(displayMessage, Brand::downloadPage()),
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
