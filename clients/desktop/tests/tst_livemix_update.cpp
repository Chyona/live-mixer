// LiveMix 客户端自动升级可靠性测试（Qt Test，offscreen）。
//
// 覆盖：静默检查新版本 → 下载 → SHA256 校验 → 待安装状态落盘；同版本 / 旧版本 /
// 预发布版本 / 跳过版本不下载；SHA 不匹配、HTTP 错误、截断下载不落待安装；
// 非法版本响应与缺少平台安装包；待安装元数据损坏、平台不匹配、版本已升级、
// 多次失败放弃、安装包缺失 / 被篡改等安装前校验。
// 所有请求只发往本地 mock-service-plane（版本检查与更新包下载路由）。

#include <QtTest>
#include <QAbstractButton>
#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLockFile>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QVariant>
#include <QVector>
#include <QWidget>

#include <functional>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

#include "core/AppConfig.h"
#include "services/BackendConnectivity.h"
#include "services/UpdateService.h"

#include "TestIdentity.h"

namespace {


QString mockUrl()
{
    return qEnvironmentVariable("MOCK_URL").trimmed();
}

struct AdminResponse
{
    int status = 0;
    QByteArray body;
    QJsonObject json;
};

AdminResponse adminCall(const QString &method, const QString &path,
                        const QJsonObject &payload = QJsonObject())
{
    AdminResponse result;
    const QString base = mockUrl();
    if (base.isEmpty()) {
        return result;
    }
    QNetworkAccessManager manager;
    QNetworkRequest request(QUrl(base + path));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    QNetworkReply *reply = nullptr;
    if (method == QLatin1String("GET")) {
        reply = manager.get(request);
    } else if (method == QLatin1String("DELETE")) {
        reply = manager.sendCustomRequest(request, "DELETE");
    } else {
        const QByteArray body = payload.isEmpty()
            ? QByteArray("{}")
            : QJsonDocument(payload).toJson(QJsonDocument::Compact);
        reply = manager.post(request, body);
    }
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (reply->isRunning()) {
        loop.exec();
    }
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.body = reply->readAll();
    result.json = QJsonDocument::fromJson(result.body).object();
    reply->deleteLater();
    return result;
}

QJsonArray ledger()
{
    const AdminResponse response = adminCall(QStringLiteral("GET"),
                                             QStringLiteral("/__admin/requests"));
    return response.json.value(QStringLiteral("requests")).toArray();
}

int ledgerCount(const QString &path)
{
    int count = 0;
    for (const QJsonValue &value : ledger()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("path")).toString() == path) {
            ++count;
        }
    }
    return count;
}

int latestCount()
{
    return ledgerCount(QStringLiteral("/openapi/webui/v1/client-versions/latest"));
}

int downloadCount()
{
    int count = 0;
    for (const QJsonValue &value : ledger()) {
        if (value.toObject().value(QStringLiteral("path")).toString()
            .startsWith(QLatin1String("/downloads/"))) {
            ++count;
        }
    }
    return count;
}

QJsonObject latestRequestRecord()
{
    QJsonObject last;
    for (const QJsonValue &value : ledger()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("path")).toString()
            == QLatin1String("/openapi/webui/v1/client-versions/latest")) {
            last = record;
        }
    }
    return last;
}

bool waitForCondition(const std::function<bool()> &predicate, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(25);
    }
    return predicate();
}

void addFault(const QJsonObject &fault)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/faults"), fault);
    QCOMPARE(response.status, 200);
}

void clearFaults()
{
    const AdminResponse response = adminCall(QStringLiteral("DELETE"),
                                             QStringLiteral("/__admin/faults"));
    QCOMPARE(response.status, 200);
}

void setMockConfig(const QJsonObject &patch)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/config"), patch);
    QCOMPARE(response.status, 200);
}

QString updatesDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("updates"));
}

QString pendingUpdatePath()
{
    return QDir(updatesDir()).filePath(QStringLiteral("pending-update.json"));
}

QJsonObject readPending()
{
    QFile file(pendingUpdatePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool writeTextFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(data) == data.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

QString sha256Hex(const QByteArray &data)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QString currentPlatformKey()
{
#ifdef Q_OS_WIN
    return QStringLiteral("windows-x64");
#elif defined(Q_OS_MACOS)
    return QSysInfo::currentCpuArchitecture().startsWith(QStringLiteral("arm"))
        ? QStringLiteral("macos-arm64")
        : QStringLiteral("macos-x64");
#else
    return QString();
#endif
}

QString packageExtension()
{
#ifdef Q_OS_WIN
    return QStringLiteral(".exe");
#elif defined(Q_OS_MACOS)
    return QStringLiteral(".dmg");
#else
    return QStringLiteral(".bin");
#endif
}

QStringList partFiles()
{
    return QDir(updatesDir()).entryList({QStringLiteral("*.part")}, QDir::Files);
}

QJsonObject pendingMetadata(const QString &version, const QString &fileName,
                            const QString &sha256,
                            const QString &state = QStringLiteral("downloaded"),
                            int attempts = 0, qint64 installerPid = 0,
                            qint64 lastAttemptAt = 0)
{
    QJsonObject pending{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("version"), version},
        {QStringLiteral("fileName"), fileName},
        {QStringLiteral("sha256"), sha256},
        {QStringLiteral("url"), QStringLiteral("http://127.0.0.1/x")},
        {QStringLiteral("platform"), currentPlatformKey()},
        {QStringLiteral("state"), state},
        {QStringLiteral("installerPid"), installerPid},
        {QStringLiteral("downloadedAt"), QDateTime::currentMSecsSinceEpoch()},
        {QStringLiteral("lastAttemptAt"), lastAttemptAt},
        {QStringLiteral("attempts"), attempts},
    };
    return pending;
}

// 上报队列目录：Telemetry::reportUpdateFailure 会将上报落盘等待发送。
QString pendingReportsDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("pending_reports"));
}

QVector<QJsonObject> queuedReports()
{
    QVector<QJsonObject> reports;
    const QDir dir(pendingReportsDir());
    const QFileInfoList files =
        dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files);
    for (const QFileInfo &info : files) {
        const QJsonDocument document = QJsonDocument::fromJson(readFile(info.absoluteFilePath()));
        if (document.isObject()) {
            reports.append(document.object());
        }
    }
    return reports;
}

QString reportDetailText(const QJsonObject &report)
{
    const QByteArray compressed =
        QByteArray::fromBase64(report.value(QStringLiteral("logCompressed")).toString().toLatin1());
    if (compressed.isEmpty()) {
        return QString();
    }
    return QString::fromUtf8(qUncompress(compressed));
}

bool hasQueuedReport(const QString &messagePart, const QString &detailPart = QString())
{
    for (const QJsonObject &report : queuedReports()) {
        if (!report.value(QStringLiteral("message")).toString().contains(messagePart)) {
            continue;
        }
        if (detailPart.isEmpty() || reportDetailText(report).contains(detailPart)) {
            return true;
        }
    }
    return false;
}

void clearQueuedReports()
{
    QDir(pendingReportsDir()).removeRecursively();
}

QMessageBox *visibleMessageBox(const QString &titlePart = QString())
{
    for (QWidget *widget : QApplication::allWidgets()) {
        auto *box = qobject_cast<QMessageBox *>(widget);
        if (!box || !box->isVisible()) {
            continue;
        }
        if (!titlePart.isEmpty() && !box->windowTitle().contains(titlePart)) {
            continue;
        }
        return box;
    }
    return nullptr;
}

QStringList messageBoxButtonTexts(QMessageBox *box)
{
    QStringList texts;
    for (QAbstractButton *button : box->buttons()) {
        QString text = button->text();
        text.remove(QLatin1Char('&'));
        texts.append(text);
    }
    return texts;
}

bool clickMessageBoxButton(QMessageBox *box, const QString &textPart)
{
    for (QAbstractButton *button : box->buttons()) {
        QString text = button->text();
        text.remove(QLatin1Char('&'));
        if (text.contains(textPart)) {
            button->click();
            return true;
        }
    }
    return false;
}

QProgressDialog *visibleProgressDialog()
{
    for (QWidget *widget : QApplication::allWidgets()) {
        auto *dialog = qobject_cast<QProgressDialog *>(widget);
        if (dialog && dialog->isVisible()) {
            return dialog;
        }
    }
    return nullptr;
}

// 模拟用户点击进度弹窗的取消按钮（QProgressDialog::cancel() 在部分 Qt 版本不会发出 canceled 信号）。
bool clickProgressCancelButton(QProgressDialog *dialog)
{
    if (!dialog) {
        return false;
    }
    for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
        QString text = button->text();
        text.remove(QLatin1Char('&'));
        if (text.contains(QStringLiteral("取消"))) {
            button->click();
            return true;
        }
    }
    return false;
}

// 关闭遗留的非阻塞提示框（如兜底弹窗）并处理延迟删除，避免用例失败后影响后续用例。
void closeStrayDialogs()
{
    const QWidgetList widgets = QApplication::allWidgets();
    for (QWidget *widget : widgets) {
        auto *box = qobject_cast<QMessageBox *>(widget);
        if (box && box->isVisible()) {
            if (!clickMessageBoxButton(box, QStringLiteral("关闭"))) {
                box->close();
            }
        }
        auto *progress = qobject_cast<QProgressDialog *>(widget);
        if (progress && progress->isVisible()) {
            if (!clickProgressCancelButton(progress)) {
                progress->close();
            }
        }
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

struct DialogCapture
{
    QString title;
    QString text;
    QStringList buttons;
    QString defaultButton;
    bool seen = false;
    bool clicked = false;
};

// 泵事件等待模态 QMessageBox 出现，记录其标题/正文/按钮并点击指定按钮（含异步网络触发的弹窗）。
DialogCapture interactWithMessageBox(const QString &buttonText,
                                     const std::function<void()> &trigger,
                                     int timeoutMs = 15000)
{
    DialogCapture capture;
    QElapsedTimer elapsed;
    elapsed.start();
    bool handled = false;
    bool timedOut = false;
    auto handleVisible = [&]() -> bool {
        if (handled) {
            return true;
        }
        QMessageBox *box = visibleMessageBox();
        if (!box) {
            return false;
        }
        handled = true;
        capture.seen = true;
        capture.title = box->windowTitle();
        capture.text = box->text();
        capture.buttons = messageBoxButtonTexts(box);
        if (QAbstractButton *defaultButton = box->defaultButton()) {
            capture.defaultButton = defaultButton->text();
            capture.defaultButton.remove(QLatin1Char('&'));
        }
        capture.clicked = clickMessageBoxButton(box, buttonText);
        if (!capture.clicked) {
            box->close();
        }
        return true;
    };
    QTimer poller;
    poller.setInterval(15);
    QObject::connect(&poller, &QTimer::timeout, [&] {
        if (handleVisible()) {
            return;
        }
        if (elapsed.elapsed() > timeoutMs) {
            timedOut = true;
            poller.stop();
            if (QWidget *modal = QApplication::activeModalWidget()) {
                modal->close();
            }
        }
    });
    poller.start();
    trigger();
    while (!handled && !timedOut && elapsed.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (handleVisible()) {
            break;
        }
        QTest::qWait(10);
    }
    poller.stop();
    if (!handled) {
        if (QWidget *modal = QApplication::activeModalWidget()) {
            modal->close();
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return capture;
}

#ifdef Q_OS_WIN
constexpr wchar_t kTestSwapReadyEventName[] = L"LiveMixStudioUpdateSwapReady";
constexpr wchar_t kTestSwapFailedEventName[] = L"LiveMixStudioUpdateSwapFailed";
// 安装器握手事件名是进程级全局命名对象：串行化所有会触达安装握手/进程检测的用例，
// 兼容 run-soak.sh 并行执行多个测试 worker。
constexpr wchar_t kTestInstallerMutexName[] = L"LiveMixTestsUpdateInstallerHandshake";

bool isCurrentProcessElevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &elevation,
                                        sizeof(elevation), &size)
        != FALSE;
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

bool isPidAlive(qint64 pid)
{
    if (pid <= 0) {
        return false;
    }
    HANDLE handle =
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!handle) {
        return GetLastError() != ERROR_INVALID_PARAMETER;
    }
    DWORD exitCode = 0;
    const bool alive = GetExitCodeProcess(handle, &exitCode) != FALSE
        && exitCode == STILL_ACTIVE;
    CloseHandle(handle);
    return alive;
}

bool terminatePid(qint64 pid)
{
    if (pid <= 0) {
        return false;
    }
    HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (!handle) {
        return false;
    }
    const BOOL ok = TerminateProcess(handle, 1);
    CloseHandle(handle);
    return ok != FALSE;
}

bool signalNamedEvent(const wchar_t *name)
{
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, name);
    if (!event) {
        return false;
    }
    const BOOL ok = SetEvent(event);
    CloseHandle(event);
    return ok != FALSE;
}

bool otherLiveMixStudioProcessRunning()
{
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
                && QString::fromWCharArray(entry.szExeFile)
                           .compare(QStringLiteral("LiveMixStudio.exe"),
                                    Qt::CaseInsensitive)
                    == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

class NamedMutexLock
{
public:
    explicit NamedMutexLock(const wchar_t *name, int timeoutMs = 240000)
    {
        m_handle = CreateMutexW(nullptr, FALSE, name);
        if (!m_handle) {
            return;
        }
        const DWORD wait = WaitForSingleObject(m_handle, static_cast<DWORD>(timeoutMs));
        if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
            m_locked = true;
        }
    }
    ~NamedMutexLock()
    {
        if (m_handle) {
            if (m_locked) {
                ReleaseMutex(m_handle);
            }
            CloseHandle(m_handle);
        }
    }
    NamedMutexLock(const NamedMutexLock &) = delete;
    NamedMutexLock &operator=(const NamedMutexLock &) = delete;
    bool locked() const { return m_locked; }

private:
    HANDLE m_handle = nullptr;
    bool m_locked = false;
};

// 托管的测试子进程：离开作用域时自动结束，避免失败用例遗留进程。
class ManagedProcess
{
public:
    ManagedProcess(const QString &program, const QStringList &arguments)
    {
        m_process.start(program, arguments);
    }
    ~ManagedProcess() { stop(); }
    ManagedProcess(const ManagedProcess &) = delete;
    ManagedProcess &operator=(const ManagedProcess &) = delete;
    bool waitStarted(int timeoutMs = 8000) { return m_process.waitForStarted(timeoutMs); }
    qint64 pid() const { return m_process.processId(); }
    void stop()
    {
        if (m_process.state() != QProcess::NotRunning) {
            m_process.kill();
            m_process.waitForFinished(3000);
        }
    }

private:
    QProcess m_process;
};

QString fakeInstallerPath()
{
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("fake_installer.exe"));
}

bool writeFakeInstallerIni(const QString &directory, const QStringList &lines)
{
    QByteArray data;
    for (const QString &line : lines) {
        data += line.toUtf8();
        data += '\n';
    }
    return writeTextFile(QDir(directory).filePath(QStringLiteral("fake-installer.ini")),
                         data);
}

QString readMarkerText(const QString &path)
{
    return QString::fromUtf8(readFile(path));
}

int markerRunCount(const QString &path)
{
    int count = 0;
    const QStringList lines = readMarkerText(path).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1String("run="))) {
            ++count;
        }
    }
    return count;
}

qint64 lastMarkerPid(const QString &path)
{
    qint64 pid = 0;
    const QStringList lines = readMarkerText(path).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1String("run="))) {
            pid = line.mid(4).trimmed().toLongLong();
        }
    }
    return pid;
}

// 复制模拟安装器为更新缓存目录下的待安装包，并写出与可执行文件同目录的控制配置。
bool prepareFakeInstallerPackage(const QString &fileName, const QStringList &iniLines,
                                 QString *packagePathOut)
{
    if (!QDir().mkpath(updatesDir())) {
        return false;
    }
    const QString packagePath = QDir(updatesDir()).filePath(fileName);
    QFile::remove(packagePath);
    if (!QFile::copy(fakeInstallerPath(), packagePath)) {
        return false;
    }
    if (!writeFakeInstallerIni(updatesDir(), iniLines)) {
        return false;
    }
    if (packagePathOut) {
        *packagePathOut = packagePath;
    }
    return true;
}

quint32 crc32Of(const QByteArray &data)
{
    static quint32 table[256];
    static bool tableReady = false;
    if (!tableReady) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 value = i;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1u) ? (0xEDB88320u ^ (value >> 1)) : (value >> 1);
            }
            table[i] = value;
        }
        tableReady = true;
    }
    quint32 crc = 0xFFFFFFFFu;
    for (char byte : data) {
        crc = table[(crc ^ static_cast<unsigned char>(byte)) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

// 生成仅存储（不压缩）的最小 ZIP，供 Windows 更新包解压用例使用。
QByteArray buildStoreZip(const QVector<QPair<QString, QByteArray>> &entries)
{
    QByteArray archive;
    QByteArray central;
    const quint16 dosTime = 0;
    const quint16 dosDate = static_cast<quint16>(((2026 - 1980) << 9) | (1 << 5) | 1);
    auto appendU16 = [](QByteArray &out, quint16 value) {
        char buffer[2] = {static_cast<char>(value & 0xFF),
                          static_cast<char>((value >> 8) & 0xFF)};
        out.append(buffer, 2);
    };
    auto appendU32 = [](QByteArray &out, quint32 value) {
        char buffer[4];
        for (int i = 0; i < 4; ++i) {
            buffer[i] = static_cast<char>((value >> (8 * i)) & 0xFF);
        }
        out.append(buffer, 4);
    };
    for (const auto &entry : entries) {
        const QByteArray name = entry.first.toUtf8();
        const QByteArray &data = entry.second;
        const quint32 crc = crc32Of(data);
        const quint32 offset = static_cast<quint32>(archive.size());
        appendU32(archive, 0x04034b50u);
        appendU16(archive, 20);
        appendU16(archive, 0x0800);
        appendU16(archive, 0);
        appendU16(archive, dosTime);
        appendU16(archive, dosDate);
        appendU32(archive, crc);
        appendU32(archive, static_cast<quint32>(data.size()));
        appendU32(archive, static_cast<quint32>(data.size()));
        appendU16(archive, static_cast<quint16>(name.size()));
        appendU16(archive, 0);
        archive.append(name);
        archive.append(data);

        appendU32(central, 0x02014b50u);
        appendU16(central, 20);
        appendU16(central, 20);
        appendU16(central, 0x0800);
        appendU16(central, 0);
        appendU16(central, dosTime);
        appendU16(central, dosDate);
        appendU32(central, crc);
        appendU32(central, static_cast<quint32>(data.size()));
        appendU32(central, static_cast<quint32>(data.size()));
        appendU16(central, static_cast<quint16>(name.size()));
        appendU16(central, 0);
        appendU16(central, 0);
        appendU16(central, 0);
        appendU16(central, 0);
        appendU32(central, 0);
        appendU32(central, offset);
        central.append(name);
    }
    const quint32 centralOffset = static_cast<quint32>(archive.size());
    archive.append(central);
    appendU32(archive, 0x06054b50u);
    appendU16(archive, 0);
    appendU16(archive, 0);
    appendU16(archive, static_cast<quint16>(entries.size()));
    appendU16(archive, static_cast<quint16>(entries.size()));
    appendU32(archive, static_cast<quint32>(central.size()));
    appendU32(archive, centralOffset);
    appendU16(archive, 0);
    return archive;
}
#endif

void cleanTestPaths()
{
    for (QStandardPaths::StandardLocation location :
         {QStandardPaths::AppConfigLocation, QStandardPaths::CacheLocation,
          QStandardPaths::AppDataLocation}) {
        const QString path = QStandardPaths::writableLocation(location);
        if (!path.isEmpty() && path.contains(livemixTestOrg())) {
            QDir(path).removeRecursively();
        }
    }
}

} // namespace

class TestLiveMixUpdate : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void cleanup();

    void autoDownloadSuccessPersistsPendingUpdate();
    void sameOldPrereleaseAndSkippedVersionsDoNotDownload();
    void checksumMismatchDiscardsDownload();
    void httpErrorAndTruncatedDownloadDoNotInstall();
    void invalidVersionResponsesAreHandledGracefully();
    void pendingInstallRejectsInvalidMetadata();
    void pendingInstallRejectsTamperedOrMissingPackage();
    void pendingInstallAbandonedAfterMaxAttempts();

    // 最新 Windows 升级改动（暂存目录切换 / 命名事件握手 / 失败兜底 / 版本前缀展示）。
    void pendingUpdateVersionReflectsOnlyInstallableNewerUpdate();
    void updateVersionDisplayAvoidsDuplicatePrefix();
    void autoDownloadWithVPrefixedVersion();
    void windowsInstallerContractMatchesClient();
    void windowsReadyHandshakeKeepsSplashAndRequestsExit();
    void windowsFailedHandshakeRestoresRetryableState();
    void windowsAbnormalExitShowsManualDownloadFallback();
    void windowsStaleSwapEventsAreResetBeforeWaiting();
    void windowsUnlaunchableInstallerKeepsPendingForRetry();
    void windowsZipInstallerPackagePrefersSetupExe();
    void windowsZipWithoutInstallerShowsManualFallback();
    void windowsBrokenZipPackageShowsManualFallback();
    void windowsPendingInstallCooldownSkipsAndAbandons();
    void windowsPendingInstallRetryEdgeCases();
    void cleanupOrphanedUpdateFilesRemovesResiduals();

private:
    void configureUpdate(const QString &version, const QString &package,
                         const QString &shaOverride = QString(),
                         const QString &notes = QString())
    {
        setMockConfig(QJsonObject{
            {QStringLiteral("update_version"), version},
            {QStringLiteral("update_package"), package},
            {QStringLiteral("update_sha256"), shaOverride},
            {QStringLiteral("update_notes"), notes},
            {QStringLiteral("update_response"), QString()},
            {QStringLiteral("update_status"), 0},
        });
    }

    void writePendingMetadata(const QJsonObject &pending)
    {
        QDir().mkpath(updatesDir());
        QVERIFY(writeTextFile(pendingUpdatePath(), QJsonDocument(pending).toJson()));
    }

    void waitAutoDownloadSettled(int downloadRequestsBefore)
    {
        QVERIFY(waitForCondition([&] { return downloadCount() > downloadRequestsBefore; }));
        QVERIFY(waitForCondition([&] { return partFiles().isEmpty(); }, 3000));
        QTest::qWait(100);
    }

#ifdef Q_OS_WIN
    // 在更新缓存目录放置模拟安装器包（ready 模式，短暂延迟后握手），并写入待安装元数据。
    bool setupReadyPackage(const QString &version, const QString &tag,
                           const QJsonObject &pending, QString *packagePathOut,
                           QString *markerOut)
    {
        const QString packageName = QStringLiteral("LiveMixStudio-%1-setup.exe").arg(version);
        const QString marker =
            m_configDir->filePath(QStringLiteral("marker-%1.txt").arg(tag));
        QDir(updatesDir()).removeRecursively();
        if (!QDir().mkpath(updatesDir())) {
            return false;
        }
        const QString packagePath = QDir(updatesDir()).filePath(packageName);
        if (!QFile::copy(fakeInstallerPath(), packagePath)) {
            return false;
        }
        if (!writeFakeInstallerIni(updatesDir(),
                                   {QStringLiteral("mode=ready"),
                                    QStringLiteral("delay_ms=30"),
                                    QStringLiteral("hold_ms=15000"),
                                    QStringLiteral("marker=%1").arg(marker)})) {
            return false;
        }
        QJsonObject metadata = pending;
        metadata.insert(QStringLiteral("schema"), 1);
        metadata.insert(QStringLiteral("fileName"), packageName);
        metadata.insert(QStringLiteral("sha256"), sha256Hex(readFile(packagePath)));
        metadata.insert(QStringLiteral("url"), QStringLiteral("http://127.0.0.1/x"));
        metadata.insert(QStringLiteral("platform"), currentPlatformKey());
        if (!metadata.contains(QStringLiteral("downloadedAt"))) {
            metadata.insert(QStringLiteral("downloadedAt"),
                            QDateTime::currentMSecsSinceEpoch());
        }
        if (!QDir().mkpath(updatesDir())
            || !writeTextFile(pendingUpdatePath(),
                              QJsonDocument(metadata).toJson())) {
            return false;
        }
        if (packagePathOut) {
            *packagePathOut = packagePath;
        }
        if (markerOut) {
            *markerOut = marker;
        }
        return true;
    }
#endif

    ConfigStore *m_store = nullptr;
    QTemporaryDir *m_configDir = nullptr;
    QString m_originalBackend;
    QList<qint64> m_spawnedPids;
};

void TestLiveMixUpdate::initTestCase()
{
    QCoreApplication::setOrganizationName(livemixTestOrg());
    QCoreApplication::setApplicationName(livemixTestApp());
    QCoreApplication::setApplicationVersion(QStringLiteral("2.1.0"));
    // 把后台基地址固定到本地 mock（未启动 mock 时指向必然拒绝的端口），
    // 避免误连真实更新服务。
    m_originalBackend = QString::fromLocal8Bit(qgetenv("LIVEMIX_BACKEND_URL"));
    const QString backend = mockUrl().isEmpty() ? QStringLiteral("http://127.0.0.1:1")
                                                : mockUrl();
    qputenv("LIVEMIX_BACKEND_URL", backend.toUtf8());
    cleanTestPaths();
    m_configDir = new QTemporaryDir();
    QVERIFY(m_configDir->isValid());
    m_store = new ConfigStore(m_configDir->filePath(QStringLiteral("config.json")));
    AppConfig config = ConfigStore::defaults();
    config.service.apiUrl = mockUrl() + QStringLiteral("/v1");
    config.service.apiKey = QStringLiteral("test-key");
    m_store->setConfig(config);
    m_store->save();
    UpdateService::instance().setConfigStore(m_store);
}

void TestLiveMixUpdate::cleanupTestCase()
{
    if (m_originalBackend.isEmpty()) {
        qunsetenv("LIVEMIX_BACKEND_URL");
    } else {
        qputenv("LIVEMIX_BACKEND_URL", m_originalBackend.toUtf8());
    }
    cleanTestPaths();
    delete m_store;
    m_store = nullptr;
    delete m_configDir;
    m_configDir = nullptr;
}

void TestLiveMixUpdate::init()
{
    if (mockUrl().isEmpty()) {
        return;
    }
    closeStrayDialogs();
    QDir(updatesDir()).removeRecursively();
    clearQueuedReports();
    clearFaults();
    const AdminResponse reset = adminCall(QStringLiteral("POST"),
                                          QStringLiteral("/__admin/reset"));
    QCOMPARE(reset.status, 200);
    configureUpdate(QString(), QString());
    AppConfig config = m_store->config();
    config.update.skippedVersion.clear();
    m_store->setConfig(config);
    m_store->save();
    BackendConnectivity::instance().reportReachable();
}

void TestLiveMixUpdate::cleanup()
{
#ifdef Q_OS_WIN
    for (qint64 pid : m_spawnedPids) {
        if (isPidAlive(pid)) {
            terminatePid(pid);
        }
    }
    for (qint64 pid : m_spawnedPids) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 2000 && isPidAlive(pid)) {
            QTest::qWait(20);
        }
    }
#endif
    m_spawnedPids.clear();
    closeStrayDialogs();
}

void TestLiveMixUpdate::autoDownloadSuccessPersistsPendingUpdate()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QByteArray package = QByteArray("update-package-payload-v2.2.0\n");
    configureUpdate(QStringLiteral("2.2.0"), QString::fromUtf8(package), QString(),
                    QStringLiteral("修复若干问题"));
    const int latestBefore = latestCount();
    const int downloadBefore = downloadCount();
    QVERIFY(UpdateService::instance().pendingUpdateVersion().isEmpty());
    QSignalSpy pendingSpy(&UpdateService::instance(),
                          &UpdateService::pendingUpdateChanged);

    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return downloadCount() == downloadBefore + 1; }));
    QVERIFY(waitForCondition([] { return QFileInfo::exists(pendingUpdatePath()); }));
    QVERIFY(waitForCondition([] { return partFiles().isEmpty(); }));
    QVERIFY(UpdateService::instance().hasPendingUpdate());
    // 新版本准备好后暴露版本号并发出状态变化信号，供设置页「关于」展示提示。
    QVERIFY(waitForCondition([] {
        return UpdateService::instance().pendingUpdateVersion() == QStringLiteral("2.2.0");
    }));
    QVERIFY(pendingSpy.count() >= 1);

    // 版本检查请求携带设备指纹，且走回环 mock。
    const QJsonObject latestRecord = latestRequestRecord();
    QCOMPARE(latestCount(), latestBefore + 1);
    QVERIFY2(latestRecord.value(QStringLiteral("query")).toString()
                 .contains(QStringLiteral("fingerprint=")),
             qPrintable(latestRecord.value(QStringLiteral("query")).toString()));
    QCOMPARE(latestRecord.value(QStringLiteral("status")).toInt(), 200);

    const QJsonObject pending = readPending();
    QCOMPARE(pending.value(QStringLiteral("schema")).toInt(), 1);
    QCOMPARE(pending.value(QStringLiteral("version")).toString(), QStringLiteral("2.2.0"));
    QCOMPARE(pending.value(QStringLiteral("platform")).toString(), currentPlatformKey());
    QCOMPARE(pending.value(QStringLiteral("state")).toString(), QStringLiteral("downloaded"));
    QVERIFY(pending.value(QStringLiteral("downloadedAt")).toInteger() > 0);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 0);
    const QString fileName = pending.value(QStringLiteral("fileName")).toString();
    QVERIFY(fileName.contains(QStringLiteral("2.2.0")));
    QVERIFY(fileName.endsWith(packageExtension()));
    const QString packagePath = QDir(updatesDir()).filePath(fileName);
    QVERIFY(QFileInfo::exists(packagePath));
    QCOMPARE(readFile(packagePath), package);
    QCOMPARE(pending.value(QStringLiteral("sha256")).toString().toLower(), sha256Hex(package));
    // 下载地址是 mock 回环地址。
    const QUrl url(pending.value(QStringLiteral("url")).toString());
    QCOMPARE(url.host(), QStringLiteral("127.0.0.1"));

    // 已下载版本再次自动检查不应重复下载（幂等）。
    const int downloadsAfter = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return latestCount() >= latestBefore + 2; }));
    QTest::qWait(200);
    QCOMPARE(downloadCount(), downloadsAfter);
    QVERIFY(UpdateService::instance().hasPendingUpdate());
}

void TestLiveMixUpdate::sameOldPrereleaseAndSkippedVersionsDoNotDownload()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QStringList notNewer = {
        QStringLiteral("2.1.0"),
        QStringLiteral("2.0.9"),
        QStringLiteral("v2.1.0-beta"),
        QStringLiteral("not-a-version"),
    };
    for (const QString &version : notNewer) {
        configureUpdate(version, QStringLiteral("pkg"));
        const int latestBefore = latestCount();
        const int downloadBefore = downloadCount();
        UpdateService::instance().check(false, nullptr);
        QVERIFY2(waitForCondition([&] { return latestCount() > latestBefore; }),
                 qPrintable(version));
        QTest::qWait(150);
        QCOMPARE(downloadCount(), downloadBefore);
        QVERIFY(!UpdateService::instance().hasPendingUpdate());
    }

    // 跳过版本：即使远程更新也不下载。
    AppConfig config = m_store->config();
    config.update.skippedVersion = QStringLiteral("2.2.0");
    m_store->setConfig(config);
    m_store->save();
    configureUpdate(QStringLiteral("2.2.0"), QStringLiteral("pkg"));
    const int latestBefore = latestCount();
    const int downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return latestCount() > latestBefore; }));
    QTest::qWait(200);
    QCOMPARE(downloadCount(), downloadBefore);
    QVERIFY(!UpdateService::instance().hasPendingUpdate());

    // 预发布版本号大于当前版本时仍视为新版本（2.2.0-beta > 2.1.0）。
    config.update.skippedVersion.clear();
    m_store->setConfig(config);
    m_store->save();
    configureUpdate(QStringLiteral("2.2.0-beta"), QStringLiteral("beta-pkg"));
    const int downloadBeforeBeta = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return downloadCount() > downloadBeforeBeta; }));
    QVERIFY(waitForCondition([] { return QFileInfo::exists(pendingUpdatePath()); }));
    QCOMPARE(readPending().value(QStringLiteral("version")).toString(),
             QStringLiteral("2.2.0-beta"));
}

void TestLiveMixUpdate::checksumMismatchDiscardsDownload()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    configureUpdate(QStringLiteral("2.2.0"), QStringLiteral("payload"),
                    QString(64, QLatin1Char('0')));
    const int latestBefore = latestCount();
    const int downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return latestCount() > latestBefore; }));
    waitAutoDownloadSettled(downloadBefore);
    QVERIFY(!UpdateService::instance().hasPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(partFiles().isEmpty());
    QCOMPARE(QDir(updatesDir()).entryList({QStringLiteral("*.dmg"), QStringLiteral("*.exe"),
                                           QStringLiteral("*.bin")}, QDir::Files).size(),
             0);
}

void TestLiveMixUpdate::httpErrorAndTruncatedDownloadDoNotInstall()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    // HTTP 500。
    configureUpdate(QStringLiteral("2.2.0"), QStringLiteral("payload"));
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("update-download-500")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 500},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"server error\"}}")},
    });
    int downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    waitAutoDownloadSettled(downloadBefore);
    QVERIFY(!UpdateService::instance().hasPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    clearFaults();

    // 截断下载：声明完整长度但中途断开。
    const QString truncatedBody = QStringLiteral("this is a longer update package body");
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("update-download-truncate")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("truncate")},
        {QStringLiteral("body"), truncatedBody},
        {QStringLiteral("truncate_bytes"), 10},
    });
    downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    waitAutoDownloadSettled(downloadBefore);
    QVERIFY(!UpdateService::instance().hasPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(partFiles().isEmpty());
    clearFaults();
}

void TestLiveMixUpdate::invalidVersionResponsesAreHandledGracefully()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QVector<QPair<int, QString>> responses = {
        {404, QString()},
        {200, QStringLiteral("{bad json")},
        {200, QStringLiteral("{\"code\":1,\"data\":{\"version\":\"9.9.9\"}}")},
        {200, QStringLiteral("{\"code\":0,\"data\":{}}")},
        {200, QStringLiteral("{\"code\":0,\"data\":{\"version\":\"2.2.0\"}}")}, // 缺少平台安装包
        {500, QStringLiteral("{\"code\":500,\"message\":\"busy\"}")},
    };
    for (int i = 0; i < responses.size(); ++i) {
        setMockConfig(QJsonObject{
            {QStringLiteral("update_version"), QString()},
            {QStringLiteral("update_response"), responses.at(i).second},
            {QStringLiteral("update_status"), responses.at(i).first},
        });
        const int latestBefore = latestCount();
        const int downloadBefore = downloadCount();
        UpdateService::instance().check(false, nullptr);
        // 500 会被判为服务不可用而推迟检查；其余都应有明确请求记录。
        if (responses.at(i).first != 500) {
            QVERIFY2(waitForCondition([&] { return latestCount() > latestBefore; }),
                     qPrintable(QStringLiteral("case %1").arg(i)));
        } else {
            QVERIFY(waitForCondition([&] { return latestCount() > latestBefore; }));
        }
        QTest::qWait(150);
        QVERIFY(!UpdateService::instance().hasPendingUpdate());
        QCOMPARE(downloadCount(), downloadBefore);
        if (responses.at(i).first == 500) {
            // 500 让连通性进入离线，恢复在线后会自动补做一次检查（需先恢复正常响应）。
            QVERIFY(waitForCondition(
                [] { return BackendConnectivity::instance().state()
                            == BackendConnectivity::State::Offline; }));
            setMockConfig(QJsonObject{{QStringLiteral("update_status"), 0},
                                      {QStringLiteral("update_response"), QString()},
                                      {QStringLiteral("update_version"), QString()}});
            const int beforeRecover = latestCount();
            BackendConnectivity::instance().reportReachable();
            QVERIFY(waitForCondition([&] { return latestCount() > beforeRecover; }));
            QTest::qWait(150);
            QVERIFY(!UpdateService::instance().hasPendingUpdate());
        }
    }
}

void TestLiveMixUpdate::pendingInstallRejectsInvalidMetadata()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    // 元数据 JSON 损坏：直接清理并返回 false。
    QDir().mkpath(updatesDir());
    QVERIFY(writeTextFile(pendingUpdatePath(), "{bad"));
    QVERIFY(UpdateService::instance().hasPendingUpdate());
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));

    // 平台不匹配：清理元数据与安装包。
    const QJsonObject wrongPlatform{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("version"), QStringLiteral("2.2.0")},
        {QStringLiteral("fileName"), QStringLiteral("pkg") + packageExtension()},
        {QStringLiteral("sha256"), QString()},
        {QStringLiteral("url"), QStringLiteral("http://127.0.0.1/x")},
        {QStringLiteral("platform"), QStringLiteral("other-platform")},
        {QStringLiteral("state"), QStringLiteral("downloaded")},
        {QStringLiteral("attempts"), 0},
    };
    writePendingMetadata(wrongPlatform);
    const QString wrongPkg = QDir(updatesDir()).filePath(
        QStringLiteral("pkg") + packageExtension());
    QVERIFY(writeTextFile(wrongPkg, "pkg"));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(wrongPkg));

    // 版本不高于当前版本（已通过其它方式升级）：清理残留。
    QJsonObject currentVersionPending = wrongPlatform;
    currentVersionPending.insert(QStringLiteral("platform"), currentPlatformKey());
    currentVersionPending.insert(QStringLiteral("version"), QStringLiteral("2.1.0"));
    writePendingMetadata(currentVersionPending);
    QVERIFY(writeTextFile(wrongPkg, "pkg"));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(wrongPkg));

    // 文件名包含路径分隔符：视为非法元数据。
    QJsonObject traversal = currentVersionPending;
    traversal.insert(QStringLiteral("version"), QStringLiteral("2.2.0"));
    traversal.insert(QStringLiteral("fileName"), QStringLiteral("../evil.dmg"));
    writePendingMetadata(traversal);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));

    // 非法的 SHA 字段格式。
    QJsonObject badSha = currentVersionPending;
    badSha.insert(QStringLiteral("version"), QStringLiteral("2.2.0"));
    badSha.insert(QStringLiteral("sha256"), QStringLiteral("not-a-sha"));
    writePendingMetadata(badSha);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));

    // 冷却期内不重复尝试，保留待安装元数据。
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QJsonObject cooling = currentVersionPending;
    cooling.insert(QStringLiteral("version"), QStringLiteral("2.2.0"));
    cooling.insert(QStringLiteral("attempts"), 1);
    cooling.insert(QStringLiteral("lastAttemptAt"), now);
    cooling.insert(QStringLiteral("fileName"), QStringLiteral("cool.dmg"));
    writePendingMetadata(cooling);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(QFileInfo::exists(pendingUpdatePath()));
}

void TestLiveMixUpdate::pendingInstallRejectsTamperedOrMissingPackage()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    QJsonObject pending{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("version"), QStringLiteral("2.2.0")},
        {QStringLiteral("fileName"), QStringLiteral("update.dmg")},
        {QStringLiteral("sha256"), sha256Hex("expected-bytes")},
        {QStringLiteral("url"), QStringLiteral("http://127.0.0.1/x")},
        {QStringLiteral("platform"), currentPlatformKey()},
        {QStringLiteral("state"), QStringLiteral("downloaded")},
        {QStringLiteral("attempts"), 0},
    };
    const QString packagePath = QDir(updatesDir()).filePath(QStringLiteral("update.dmg"));

    // 已有旧版本实例运行时 Windows 安装器会等待其退出，实现会延迟安装；
    // 这种情况下跳过会走到安装前校验的用例，避免依赖本机是否开着应用。
#ifdef Q_OS_WIN
    bool otherInstance = false;
    QProcess probe;
    probe.start(QStringLiteral("tasklist"),
                {QStringLiteral("/FI"), QStringLiteral("IMAGENAME eq LiveMixStudio.exe"),
                 QStringLiteral("/NH")});
    if (probe.waitForFinished(3000)) {
        otherInstance = QString::fromLocal8Bit(probe.readAllStandardOutput())
                            .contains(QStringLiteral("LiveMixStudio.exe"),
                                      Qt::CaseInsensitive);
    }
#else
    const bool otherInstance =
        QProcess::execute(QStringLiteral("/usr/bin/pgrep"),
                          {QStringLiteral("-x"), QStringLiteral("LiveMixStudio")}) == 0;
#endif
    if (otherInstance) {
        QSKIP("本机正在运行 LiveMixStudio，跳过待安装校验用例");
    }

    // 安装包缺失：不启动安装，清理元数据。
    writePendingMetadata(pending);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));

    // 安装包内容被篡改（SHA256 不匹配）：丢弃安装包与元数据。
    writePendingMetadata(pending);
    QVERIFY(writeTextFile(packagePath, "tampered-bytes"));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath));

    // 空安装包同样拒绝。
    QJsonObject emptyPending = pending;
    emptyPending.insert(QStringLiteral("sha256"), QString());
    writePendingMetadata(emptyPending);
    QVERIFY(writeTextFile(packagePath, QByteArray()));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
}

void TestLiveMixUpdate::pendingInstallAbandonedAfterMaxAttempts()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QJsonObject pending{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("version"), QStringLiteral("2.2.0")},
        {QStringLiteral("fileName"), QStringLiteral("abandon.dmg")},
        {QStringLiteral("sha256"), QString()},
        {QStringLiteral("url"), QStringLiteral("http://127.0.0.1/x")},
        {QStringLiteral("platform"), currentPlatformKey()},
        {QStringLiteral("state"), QStringLiteral("downloaded")},
        {QStringLiteral("attempts"), 3},
    };
    writePendingMetadata(pending);
    const QString packagePath = QDir(updatesDir()).filePath(QStringLiteral("abandon.dmg"));
    QVERIFY(writeTextFile(packagePath, "pkg"));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath));
}

void TestLiveMixUpdate::pendingUpdateVersionReflectsOnlyInstallableNewerUpdate()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    if (currentPlatformKey().isEmpty()) {
        QSKIP("仅覆盖 Windows / macOS 客户端平台");
    }
    // 基础：更新版本号带 v 前缀时原样返回（界面展示时自行去除前缀）。
    const QJsonObject base =
        pendingMetadata(QStringLiteral("2.2.0"), QStringLiteral("pkg.exe"), QString());
    writePendingMetadata(base);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(), QStringLiteral("2.2.0"));

    QJsonObject prefixed = base;
    prefixed.insert(QStringLiteral("version"), QStringLiteral("v2.2.0"));
    writePendingMetadata(prefixed);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(), QStringLiteral("v2.2.0"));

    QJsonObject upperPrefixed = base;
    upperPrefixed.insert(QStringLiteral("version"), QStringLiteral("V2.2.0"));
    writePendingMetadata(upperPrefixed);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(), QStringLiteral("V2.2.0"));

    // 版本不高于当前版本（2.1.0）不提示“已准备好”。
    for (const QString &old : {QStringLiteral("2.1.0"), QStringLiteral("2.0.9"),
                               QStringLiteral("2.1.0-beta")}) {
        QJsonObject stale = base;
        stale.insert(QStringLiteral("version"), old);
        writePendingMetadata(stale);
        QVERIFY2(UpdateService::instance().pendingUpdateVersion().isEmpty(),
                 qPrintable(old));
    }

    // 预发布版本比当前版本新时有效。
    QJsonObject prerelease = base;
    prerelease.insert(QStringLiteral("version"), QStringLiteral("2.2.0-beta"));
    writePendingMetadata(prerelease);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(),
             QStringLiteral("2.2.0-beta"));

    // 其他平台的残留包不提示。
    QJsonObject otherPlatform = base;
    otherPlatform.insert(QStringLiteral("platform"), QStringLiteral("linux-x64"));
    writePendingMetadata(otherPlatform);
    QVERIFY(UpdateService::instance().pendingUpdateVersion().isEmpty());

    // 安装中状态仍然属于有效的待安装新版本。
    QJsonObject installing = base;
    installing.insert(QStringLiteral("state"), QStringLiteral("installing"));
    installing.insert(QStringLiteral("installerPid"), 1234);
    writePendingMetadata(installing);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(), QStringLiteral("2.2.0"));

    // 大写 SHA256 字段在读取时归一化，仍视为有效元数据。
    QJsonObject upperSha = base;
    upperSha.insert(QStringLiteral("sha256"), QString(64, QLatin1Char('A')));
    writePendingMetadata(upperSha);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(), QStringLiteral("2.2.0"));

    // 非法元数据一律视为无待安装更新。
    const QVector<QPair<QString, QJsonValue>> invalidFields = {
        {QStringLiteral("schema"), 2},
        {QStringLiteral("fileName"), QStringLiteral("../evil.exe")},
        {QStringLiteral("fileName"), QStringLiteral("sub\\pkg.exe")},
        {QStringLiteral("attempts"), -1},
        {QStringLiteral("state"), QStringLiteral("unknown")},
        {QStringLiteral("platform"), QString()},
    };
    for (const auto &field : invalidFields) {
        QJsonObject invalid = base;
        invalid.insert(field.first, field.second);
        writePendingMetadata(invalid);
        QVERIFY2(UpdateService::instance().pendingUpdateVersion().isEmpty(),
                 qPrintable(field.first));
    }
    QVERIFY(writeTextFile(pendingUpdatePath(), "{bad json"));
    QVERIFY(UpdateService::instance().pendingUpdateVersion().isEmpty());
    QVERIFY(QFile::remove(pendingUpdatePath()));
    QVERIFY(UpdateService::instance().pendingUpdateVersion().isEmpty());
}

void TestLiveMixUpdate::updateVersionDisplayAvoidsDuplicatePrefix()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    QWidget parent;
    parent.resize(320, 200);
    parent.show();

    // 手动检查更新：服务端版本号带 v 前缀时提示框只展示一个 v。
    configureUpdate(QStringLiteral("v2.2.0"), QStringLiteral("pkg"));
    DialogCapture updateDialog = interactWithMessageBox(QStringLiteral("稍后"), [&] {
        UpdateService::instance().check(true, &parent);
    });
    QVERIFY2(updateDialog.seen, "应弹出「发现新版本」对话框");
    // macOS 上 QMessageBox 不保留窗口标题（平台惯例），仅在保留标题的平台校验。
#ifndef Q_OS_MACOS
    QCOMPARE(updateDialog.title, QStringLiteral("发现新版本"));
#endif
    QVERIFY2(updateDialog.text.contains(
                 QStringLiteral("发现新版本 v2.2.0（当前 v2.1.0）")),
             qPrintable(updateDialog.text));
    QVERIFY2(!updateDialog.text.contains(QStringLiteral("vv")),
             qPrintable(updateDialog.text));
    QVERIFY(updateDialog.buttons.contains(QStringLiteral("立即更新")));
    QVERIFY(updateDialog.buttons.contains(QStringLiteral("稍后")));
    QVERIFY(updateDialog.buttons.contains(QStringLiteral("跳过此版本")));
    QCOMPARE(updateDialog.defaultButton, QStringLiteral("立即更新"));
    QVERIFY(updateDialog.clicked);

    // 缺少当前平台安装包：提示前往官网（地址为 Brand::downloadPage）。
    configureUpdate(QString(), QString());
    setMockConfig(QJsonObject{
        {QStringLiteral("update_version"), QString()},
        {QStringLiteral("update_response"),
         QStringLiteral("{\"code\":0,\"data\":{\"version\":\"v2.2.0\"}}")},
        {QStringLiteral("update_status"), 0},
    });
    DialogCapture manualDialog = interactWithMessageBox(QStringLiteral("稍后"), [&] {
        UpdateService::instance().check(true, &parent);
    });
    QVERIFY2(manualDialog.seen, "应弹出「发现新版本」缺少安装包提示");
    QVERIFY2(manualDialog.text.contains(
                 QStringLiteral("发现新版本 v2.2.0，但当前平台缺少可用的安装包或下载地址"
                                "配置有误，无法自动升级。")),
             qPrintable(manualDialog.text));
    QVERIFY2(manualDialog.text.contains(
                 QStringLiteral("请前往官网 https://www.gogoshine.com/ 下载并安装最新版本安装包。")),
             qPrintable(manualDialog.text));
    QVERIFY2(!manualDialog.text.contains(QStringLiteral("vv")),
             qPrintable(manualDialog.text));
    QVERIFY(manualDialog.buttons.contains(QStringLiteral("前往官网下载")));
    QVERIFY(manualDialog.buttons.contains(QStringLiteral("稍后")));
    QVERIFY(manualDialog.buttons.contains(QStringLiteral("跳过此版本")));
    QCOMPARE(manualDialog.defaultButton, QStringLiteral("前往官网下载"));

    // 检查更新失败提示同样带官网兜底地址。
    configureUpdate(QString(), QString());
    setMockConfig(QJsonObject{
        {QStringLiteral("update_version"), QString()},
        {QStringLiteral("update_response"),
         QStringLiteral("{\"code\":1,\"message\":\"bad\"}")},
        {QStringLiteral("update_status"), 0},
    });
    DialogCapture failureDialog = interactWithMessageBox(QStringLiteral("关闭"), [&] {
        UpdateService::instance().check(true, &parent);
    });
    QVERIFY2(failureDialog.seen, "应弹出「检查更新」失败提示");
    QVERIFY2(failureDialog.text.contains(QStringLiteral("检查更新失败：服务端返回异常")),
             qPrintable(failureDialog.text));
    QVERIFY2(failureDialog.text.contains(
                 QStringLiteral("可前往官网 https://www.gogoshine.com/ 下载并安装最新版本"
                                "安装包升级。")),
             qPrintable(failureDialog.text));
    QVERIFY(failureDialog.buttons.contains(QStringLiteral("前往官网下载")));
    QVERIFY(failureDialog.buttons.contains(QStringLiteral("关闭")));
    QVERIFY(failureDialog.clicked);

    // 手动下载进度弹窗：标题与进度文案同样只展示一个 v。
    configureUpdate(QStringLiteral("v2.2.0"),
                    QStringLiteral("update-package-payload-v2.2.0\n"));
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("manual-download-delay")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("delay")},
        {QStringLiteral("delay_ms"), 2500},
    });
    DialogCapture prompt = interactWithMessageBox(QStringLiteral("立即更新"), [&] {
        UpdateService::instance().check(true, &parent);
    });
    QVERIFY2(prompt.seen, "应弹出「发现新版本」确认升级对话框");
    QVERIFY(prompt.clicked);
    QProgressDialog *progress = nullptr;
    QVERIFY(waitForCondition([&] {
        progress = visibleProgressDialog();
        return progress != nullptr;
    }, 3000));
    QCOMPARE(progress->windowTitle(), QStringLiteral("软件更新"));
    QCOMPARE(progress->labelText(), QStringLiteral("正在下载更新 v2.2.0…"));
    QVERIFY2(!progress->labelText().contains(QStringLiteral("vv")),
             qPrintable(progress->labelText()));
    QVERIFY2(clickProgressCancelButton(progress), "下载进度弹窗应提供取消按钮");
    QVERIFY(waitForCondition([&] {
        const QString extension = packageExtension();
        const QStringList leftovers = QDir(updatesDir()).entryList(
            {QStringLiteral("*") + extension, QStringLiteral("*") + extension + QStringLiteral(".part")},
            QDir::Files);
        return leftovers.isEmpty() && !QFileInfo::exists(pendingUpdatePath())
            && visibleProgressDialog() == nullptr;
    }, 5000));
    clearFaults();
    QVERIFY(!UpdateService::instance().hasPendingUpdate());
    parent.hide();
}

void TestLiveMixUpdate::autoDownloadWithVPrefixedVersion()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QByteArray package = QByteArray("update-package-payload-v2.2.0\n");
    configureUpdate(QStringLiteral("v2.2.0"), QString::fromUtf8(package));
    const int latestBefore = latestCount();
    const int downloadBefore = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return downloadCount() == downloadBefore + 1; }));
    QVERIFY(waitForCondition([] { return QFileInfo::exists(pendingUpdatePath()); }));
    QVERIFY(waitForCondition([] { return partFiles().isEmpty(); }));
    QVERIFY(UpdateService::instance().hasPendingUpdate());

    const QJsonObject pending = readPending();
    const QString expectedFileName =
        QStringLiteral("LiveMixStudio-v2.2.0-setup") + packageExtension();
    QCOMPARE(pending.value(QStringLiteral("version")).toString(),
             QStringLiteral("v2.2.0"));
    QCOMPARE(pending.value(QStringLiteral("fileName")).toString(), expectedFileName);
    QCOMPARE(pending.value(QStringLiteral("platform")).toString(), currentPlatformKey());
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("downloaded"));
    QCOMPARE(pending.value(QStringLiteral("sha256")).toString().toLower(),
             sha256Hex(package));
    const QString packagePath = QDir(updatesDir()).filePath(expectedFileName);
    QVERIFY(QFileInfo::exists(packagePath));
    QCOMPARE(readFile(packagePath), package);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(), QStringLiteral("v2.2.0"));

    // 已下载带前缀版本时再次自动检查不重复下载。
    const int downloadsAfter = downloadCount();
    UpdateService::instance().check(false, nullptr);
    QVERIFY(waitForCondition([&] { return latestCount() >= latestBefore + 2; }));
    QTest::qWait(200);
    QCOMPARE(downloadCount(), downloadsAfter);
}

void TestLiveMixUpdate::windowsInstallerContractMatchesClient()
{
    const QString livemixDir = QString::fromUtf8(LIVEMIX_LIVEMIX_DIR);
    const QString nsi = QString::fromUtf8(
        readFile(QDir(livemixDir).filePath(QStringLiteral("scripts/LiveMixStudio.nsi"))));
    const QString updateCpp = QString::fromUtf8(
        readFile(QDir(livemixDir).filePath(QStringLiteral("src/services/UpdateService.cpp"))));
    const QString brandH = QString::fromUtf8(
        readFile(QDir(livemixDir).filePath(QStringLiteral("src/core/Brand.h"))));
    QVERIFY2(!nsi.isEmpty(), qPrintable(livemixDir));
    QVERIFY(!updateCpp.isEmpty());
    QVERIFY(!brandH.isEmpty());

    auto capture = [](const QString &text, const QString &pattern) {
        const QRegularExpressionMatch match = QRegularExpression(pattern).match(text);
        return match.hasMatch() ? match.captured(1) : QString();
    };
    // 安装握手事件名必须与客户端 UpdateService.cpp 完全一致，否则升级会退化为失败兜底。
    const QString nsiReady = capture(
        nsi, QStringLiteral("SWAP_READY_EVENT\\s+\"([^\"]+)\""));
    const QString cppReady = capture(
        updateCpp,
        QStringLiteral("kUpdateSwapReadyEventName\\[\\]\\s*=\\s*L\"([^\"]+)\""));
    QCOMPARE(nsiReady, QStringLiteral("LiveMixStudioUpdateSwapReady"));
    QCOMPARE(cppReady, nsiReady);

    const QString nsiFailed = capture(
        nsi, QStringLiteral("SWAP_FAILED_EVENT\\s+\"([^\"]+)\""));
    const QString cppFailed = capture(
        updateCpp,
        QStringLiteral("kUpdateSwapFailedEventName\\[\\]\\s*=\\s*L\"([^\"]+)\""));
    QCOMPARE(nsiFailed, QStringLiteral("LiveMixStudioUpdateSwapFailed"));
    QCOMPARE(cppFailed, nsiFailed);

    // 安装器与客户端失败兜底提示的官网地址保持一致。
    const QString nsiUrl = capture(nsi, QStringLiteral("LIVE_UPDATE_URL\\s+\"([^\"]+)\""));
    const QString brandUrl = capture(
        brandH,
        QStringLiteral("downloadPage\\(\\)[\\s\\S]{0,200}?QStringLiteral\\(\"([^\"]+)\"\\)"));
    QCOMPARE(nsiUrl, QStringLiteral("https://www.gogoshine.com/"));
    QCOMPARE(brandUrl, nsiUrl);

    // 暂存目录切换的关键结构：先完整解压校验关键文件、通知就绪、再切换目录，失败回滚并提示。
    QVERIFY(nsi.contains(QStringLiteral("$INSTDIR.livemix-new")));
    QVERIFY(nsi.contains(QStringLiteral("$INSTDIR.livemix-old")));
    QVERIFY(nsi.contains(QStringLiteral("Call SignalSwapReady")));
    QVERIFY(nsi.contains(QStringLiteral("Call SignalSwapFailed")));
    QVERIFY(nsi.contains(
        QStringLiteral("IfFileExists \"$R7\\LiveMixStudio.exe\" 0 staging_failed")));
    QVERIFY(nsi.contains(QStringLiteral("IfFileExists \"$R7\\Qt6Core.dll\" 0 staging_failed")));
    QVERIFY(nsi.contains(
        QStringLiteral("IfFileExists \"$R7\\platforms\\qwindows.dll\" 0 staging_failed")));
    QVERIFY(nsi.contains(QStringLiteral("IfFileExists \"$R7\\Uninstall.exe\" 0 staging_failed")));
    QVERIFY(nsi.contains(QStringLiteral("Rename \"$R8\" \"$INSTDIR\"")));
    const int readySignalIndex = nsi.indexOf(QStringLiteral("Call SignalSwapReady"));
    const int renameIndex = nsi.indexOf(QStringLiteral("Rename \"$INSTDIR\" \"$R8\""));
    QVERIFY(readySignalIndex > 0);
    QVERIFY2(renameIndex > readySignalIndex,
             "必须先通知旧客户端退出，再切换安装目录");

    // NSIS 的 SetOutPath 会把安装器进程的当前工作目录切到输出目录，而 Windows
    // 不允许重命名或删除仍作为当前工作目录的目录。解压到暂存目录后必须先用
    // SetOutPath "$TEMP" 把工作目录移出 $R7，否则 Rename "$R7" "$INSTDIR"
    // 必然因共享冲突失败，失败分支的 RMDir 也删不掉暂存目录。
    const int sectionStartIndex =
        nsi.indexOf(QStringLiteral("Section \"LiveMix Studio\" SecMain"));
    const int stageSetOutIndex = nsi.indexOf(QStringLiteral("SetOutPath \"$R7\""));
    const int resetCwdIndex =
        nsi.indexOf(QStringLiteral("SetOutPath \"$TEMP\""), stageSetOutIndex + 1);
    const int firstStageCheckIndex = nsi.indexOf(
        QStringLiteral("IfFileExists \"$R7\\LiveMixStudio.exe\" 0 staging_failed"));
    const int promoteIndex = nsi.indexOf(QStringLiteral("Rename \"$R7\" \"$INSTDIR\""));
    QVERIFY(sectionStartIndex >= 0);
    QVERIFY(stageSetOutIndex > sectionStartIndex);
    const int initialTempIndex =
        nsi.indexOf(QStringLiteral("SetOutPath \"$TEMP\""), sectionStartIndex);
    QVERIFY2(initialTempIndex > sectionStartIndex && initialTempIndex < stageSetOutIndex,
             "安装开始时必须先切到 $TEMP，避免继承的工作目录阻碍清理/重命名安装目录");
    QVERIFY2(resetCwdIndex > stageSetOutIndex,
             "解压到暂存目录后必须用 SetOutPath $TEMP 移出安装器工作目录，"
             "否则目录切换会因 CWD 被占用而失败");
    QVERIFY2(firstStageCheckIndex > resetCwdIndex,
             "必须在关键文件校验（失败会跳转 staging_failed 清理暂存目录）之前切走工作目录");
    QVERIFY2(promoteIndex > resetCwdIndex,
             "必须在暂存目录切换之前切走工作目录");
    QVERIFY(updateCpp.contains(
        QStringLiteral("waitForInstaller(startedPid, kWindowsInstallerWaitTimeoutMs)")));

    // 升级残留清理约定：安装器失败分支与卸载程序清理暂存/备份目录（可延迟到重启），
    // 客户端启动时调用孤儿文件清理。
    QVERIFY(nsi.contains(QStringLiteral("RMDir /r /REBOOTOK \"$R8\"")));
    QVERIFY(nsi.contains(QStringLiteral("RMDir /r /REBOOTOK \"$R7\"")));
    QVERIFY(nsi.contains(QStringLiteral("RMDir /r /REBOOTOK \"$INSTDIR.livemix-new\"")));
    QVERIFY(nsi.contains(QStringLiteral("RMDir /r /REBOOTOK \"$INSTDIR.livemix-old\"")));
    const QString mainCpp = QString::fromUtf8(
        readFile(QDir(livemixDir).filePath(QStringLiteral("src/main.cpp"))));
    QVERIFY(!mainCpp.isEmpty());
    QVERIFY(mainCpp.contains(QStringLiteral("cleanupOrphanedUpdateFiles()")));

    // macOS 升级脚本兜底不能删除待安装元数据，否则安装包会成为永不清理的孤儿文件。
    QVERIFY2(!updateCpp.contains(QStringLiteral("rm -f \\\"$PENDING\\\"")),
             "更新失败兜底不应删除 pending-update.json，应保留待安装状态以便重试与清理");
}

void TestLiveMixUpdate::windowsReadyHandshakeKeepsSplashAndRequestsExit()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    if (!isCurrentProcessElevated()) {
        QSKIP("需要管理员权限才能静默启动模拟安装程序");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    const QString version = QStringLiteral("v2.2.0");
    const QString packageName = QStringLiteral("LiveMixStudio-v2.2.0-setup.exe");
    const QString marker = m_configDir->filePath(QStringLiteral("marker-ready.txt"));
    const QString packagePath = QDir(updatesDir()).filePath(packageName);
    QVERIFY(QDir().mkpath(updatesDir()));
    QVERIFY(QFile::copy(fakeInstallerPath(), packagePath));
    QVERIFY(writeFakeInstallerIni(updatesDir(), {
        QStringLiteral("mode=ready"),
        QStringLiteral("delay_ms=900"),
        QStringLiteral("hold_ms=15000"),
        QStringLiteral("marker=%1").arg(marker),
    }));
    writePendingMetadata(pendingMetadata(version, packageName,
                                         sha256Hex(readFile(packagePath))));

    // 安装器准备阶段（延迟 900ms 后才握手动作为就绪）提示窗口应持续显示。
    bool splashSeen = false;
    bool splashVisible = false;
    QString splashTitle;
    QString splashDetail;
    QTimer::singleShot(450, [&] {
        for (QWidget *widget : QApplication::allWidgets()) {
            if (widget->objectName() != QLatin1String("updateSplash")) {
                continue;
            }
            splashSeen = true;
            splashVisible = widget->isVisible();
            const QList<QLabel *> labels = widget->findChildren<QLabel *>();
            if (labels.size() >= 2) {
                splashTitle = labels.at(0)->text();
                splashDetail = labels.at(1)->text();
            }
        }
    });

    QElapsedTimer elapsed;
    elapsed.start();
    QVERIFY(UpdateService::instance().installPendingUpdate());
    QVERIFY2(elapsed.elapsed() >= 800,
             qPrintable(QStringLiteral("安装器未就绪即返回：%1ms").arg(elapsed.elapsed())));
    QVERIFY2(splashSeen, "等待安装器就绪期间应保持更新提示窗口");
    QVERIFY(splashVisible);
    QCOMPARE(splashTitle, QStringLiteral("正在安装更新 v2.2.0…"));
    QVERIFY2(!splashTitle.contains(QStringLiteral("vv")), qPrintable(splashTitle));
    QCOMPARE(splashDetail, QStringLiteral("正在准备安装，完成后将自动启动新版本"));

    QVERIFY(waitForCondition([&] { return QFileInfo::exists(marker); }, 3000));
    const QString markerText = readMarkerText(marker);
    QVERIFY2(markerText.contains(QStringLiteral("mode=ready")), qPrintable(markerText));
    QVERIFY2(markerText.contains(QStringLiteral("event=ready")), qPrintable(markerText));
    QVERIFY2(markerText.toLower().contains(QStringLiteral("args=/s")),
             qPrintable(markerText));
    const qint64 fakePid = lastMarkerPid(marker);
    QVERIFY(fakePid > 0);
    m_spawnedPids.append(fakePid);
    QVERIFY(isPidAlive(fakePid));

    QJsonObject pending = readPending();
    QCOMPARE(pending.value(QStringLiteral("version")).toString(), version);
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("installing"));
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), fakePid);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    QVERIFY(pending.value(QStringLiteral("lastAttemptAt")).toInteger() > 0);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(), version);

    // 安装器就绪后仍在运行：再次启动客户端应等待安装结束（返回 true），不并发拉起新安装器。
    QVERIFY(UpdateService::instance().installPendingUpdate());
    QCOMPARE(markerRunCount(marker), 1);
    pending = readPending();
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("installing"));
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), fakePid);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    {
        QLockFile probe(QDir(updatesDir()).filePath(QStringLiteral("install.lock")));
        QVERIFY(probe.tryLock(0));
        probe.unlock();
    }

    // 安装器就绪后异常退出（未等到旧进程退出切换目录）：下次启动恢复待安装状态并进入冷却期。
    QVERIFY(terminatePid(fakePid));
    QVERIFY(waitForCondition([&] { return !isPidAlive(fakePid); }, 3000));
    m_spawnedPids.removeAll(fakePid);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    pending = readPending();
    QVERIFY(!pending.isEmpty());
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("downloaded"));
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), 0);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    QCOMPARE(markerRunCount(marker), 1);
    QVERIFY(visibleMessageBox(QStringLiteral("更新失败")) == nullptr);
#else
    QSKIP("Windows 专用升级安装握手用例");
#endif
}

void TestLiveMixUpdate::windowsFailedHandshakeRestoresRetryableState()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    if (!isCurrentProcessElevated()) {
        QSKIP("需要管理员权限才能静默启动模拟安装程序");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    const QString version = QStringLiteral("2.2.1");
    const QString packageName = QStringLiteral("LiveMixStudio-2.2.1-setup.exe");
    const QString marker = m_configDir->filePath(QStringLiteral("marker-failed.txt"));
    QString packagePath;
    QVERIFY(prepareFakeInstallerPackage(
        packageName,
        {QStringLiteral("mode=failed"), QStringLiteral("delay_ms=30"),
         QStringLiteral("marker=%1").arg(marker)},
        &packagePath));
    writePendingMetadata(pendingMetadata(version, packageName,
                                         sha256Hex(readFile(packagePath))));

    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QCOMPARE(markerRunCount(marker), 1);
    QVERIFY(readMarkerText(marker).contains(QStringLiteral("event=failed")));
    QJsonObject pending = readPending();
    QVERIFY(!pending.isEmpty());
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("downloaded"));
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), 0);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    QVERIFY(QFileInfo::exists(packagePath));
    // 安装器失败握手时已自行弹出官网兜底提示，客户端不重复弹窗也不上报失败。
    QVERIFY(visibleMessageBox(QStringLiteral("更新失败")) == nullptr);
    QVERIFY(queuedReports().isEmpty());

    // 达到最大尝试次数：放弃该更新包并清理元数据与安装包，记录放弃上报。
    clearQueuedReports();
    pending.insert(QStringLiteral("attempts"), 2);
    pending.insert(QStringLiteral("lastAttemptAt"),
                   QDateTime::currentMSecsSinceEpoch() - 2LL * 60 * 60 * 1000);
    writePendingMetadata(pending);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QCOMPARE(markerRunCount(marker), 2);
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath));
    QVERIFY(hasQueuedReport(QStringLiteral("自动更新多次安装失败，已放弃该更新包"),
                            QStringLiteral("version=2.2.1; attempts=3")));
    QVERIFY(visibleMessageBox(QStringLiteral("更新失败")) == nullptr);
    QCOMPARE(UpdateService::instance().pendingUpdateVersion(), QString());
#else
    QSKIP("Windows 专用升级安装握手用例");
#endif
}

void TestLiveMixUpdate::windowsAbnormalExitShowsManualDownloadFallback()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    if (!isCurrentProcessElevated()) {
        QSKIP("需要管理员权限才能静默启动模拟安装程序");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    const QString version = QStringLiteral("2.2.2");
    const QString packageName = QStringLiteral("LiveMixStudio-2.2.2-setup.exe");
    const QString marker = m_configDir->filePath(QStringLiteral("marker-exit.txt"));
    QString packagePath;
    QVERIFY(prepareFakeInstallerPackage(
        packageName,
        {QStringLiteral("mode=exit"), QStringLiteral("delay_ms=30"),
         QStringLiteral("exit_code=3"), QStringLiteral("marker=%1").arg(marker)},
        &packagePath));
    writePendingMetadata(pendingMetadata(version, packageName,
                                         sha256Hex(readFile(packagePath))));

    // 安装器未发送任何握手事件即退出（模拟异常退出 / 老安装器直接退出）。
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QCOMPARE(markerRunCount(marker), 1);
    QVERIFY(readMarkerText(marker).contains(QStringLiteral("event=none")));
    QJsonObject pending = readPending();
    QVERIFY(!pending.isEmpty());
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("downloaded"));
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), 0);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    QVERIFY(QFileInfo::exists(packagePath));
    QVERIFY(hasQueuedReport(QStringLiteral("自动更新：安装程序异常退出"),
                            QStringLiteral("version=2.2.2")));

    QMessageBox *box = visibleMessageBox(QStringLiteral("更新失败"));
    QVERIFY2(box, "安装器异常退出应由客户端弹出官网兜底提示");
    QCOMPARE(box->windowTitle(), QStringLiteral("更新失败"));
    QCOMPARE(box->text(),
             QStringLiteral("自动更新失败，请前往官网 https://www.gogoshine.com/ "
                            "下载并安装最新版本安装包。"));
    const QStringList buttons = messageBoxButtonTexts(box);
    QVERIFY2(buttons.contains(QStringLiteral("前往官网下载")), qPrintable(buttons.join(',')));
    QVERIFY2(buttons.contains(QStringLiteral("关闭")), qPrintable(buttons.join(',')));
    QVERIFY(box->defaultButton() != nullptr);
    QCOMPARE(box->defaultButton()->text(), QStringLiteral("关闭"));
    QVERIFY(clickMessageBoxButton(box, QStringLiteral("关闭")));
    QVERIFY(waitForCondition([] {
        return visibleMessageBox(QStringLiteral("更新失败")) == nullptr;
    }, 2000));
    // 关闭兜底提示不应触发浏览器打开官网。
    QVERIFY(!queuedReports().isEmpty());

    // 连续异常退出达到最大次数：放弃更新包并清理元数据/安装包。
    clearQueuedReports();
    pending = readPending();
    pending.insert(QStringLiteral("attempts"), 2);
    pending.insert(QStringLiteral("lastAttemptAt"),
                   QDateTime::currentMSecsSinceEpoch() - 2LL * 60 * 60 * 1000);
    writePendingMetadata(pending);
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QCOMPARE(markerRunCount(marker), 2);
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath));
    QVERIFY(hasQueuedReport(QStringLiteral("自动更新多次安装失败，已放弃该更新包"),
                            QStringLiteral("version=2.2.2; attempts=3")));
    box = visibleMessageBox(QStringLiteral("更新失败"));
    QVERIFY2(box, "放弃更新包后仍应提示官网手动下载");
    QVERIFY(clickMessageBoxButton(box, QStringLiteral("关闭")));
    QVERIFY(waitForCondition([] {
        return visibleMessageBox(QStringLiteral("更新失败")) == nullptr;
    }, 2000));
#else
    QSKIP("Windows 专用升级安装握手用例");
#endif
}

void TestLiveMixUpdate::windowsStaleSwapEventsAreResetBeforeWaiting()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    if (!isCurrentProcessElevated()) {
        QSKIP("需要管理员权限才能静默启动模拟安装程序");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    // 残留的就绪/失败事件不能直接决定本次升级结果：必须先重置再等待新安装器。
    QVERIFY(signalNamedEvent(kTestSwapReadyEventName));
    QVERIFY(signalNamedEvent(kTestSwapFailedEventName));
    const QString version = QStringLiteral("2.2.3");
    const QString packageName = QStringLiteral("LiveMixStudio-2.2.3-setup.exe");
    const QString marker = m_configDir->filePath(QStringLiteral("marker-stale-exit.txt"));
    QString packagePath;
    QVERIFY(prepareFakeInstallerPackage(
        packageName,
        {QStringLiteral("mode=exit"), QStringLiteral("delay_ms=120"),
         QStringLiteral("exit_code=2"), QStringLiteral("marker=%1").arg(marker)},
        &packagePath));
    writePendingMetadata(pendingMetadata(version, packageName,
                                         sha256Hex(readFile(packagePath))));

    QVERIFY2(!UpdateService::instance().installPendingUpdate(),
             "残留就绪事件不应让升级直接成功");
    QCOMPARE(markerRunCount(marker), 1);
    QVERIFY(hasQueuedReport(QStringLiteral("自动更新：安装程序异常退出"),
                            QStringLiteral("version=2.2.3")));
    QMessageBox *box = visibleMessageBox(QStringLiteral("更新失败"));
    QVERIFY2(box, "应识别为安装器异常退出并弹出兜底提示");
    QVERIFY(clickMessageBoxButton(box, QStringLiteral("关闭")));
    QVERIFY(waitForCondition([] {
        return visibleMessageBox(QStringLiteral("更新失败")) == nullptr;
    }, 2000));
    QJsonObject pending = readPending();
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("downloaded"));
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);

    // 残留的失败事件同样被重置：随后安装器发出的就绪事件应被正确接收。
    QVERIFY(signalNamedEvent(kTestSwapFailedEventName));
    QDir(updatesDir()).removeRecursively();
    const QString version2 = QStringLiteral("2.2.4");
    const QString packageName2 = QStringLiteral("LiveMixStudio-2.2.4-setup.exe");
    const QString marker2 = m_configDir->filePath(QStringLiteral("marker-stale-ready.txt"));
    QString packagePath2;
    QVERIFY(prepareFakeInstallerPackage(
        packageName2,
        {QStringLiteral("mode=ready"), QStringLiteral("delay_ms=120"),
         QStringLiteral("hold_ms=15000"),
         QStringLiteral("marker=%1").arg(marker2)},
        &packagePath2));
    writePendingMetadata(pendingMetadata(version2, packageName2,
                                         sha256Hex(readFile(packagePath2))));

    QVERIFY(UpdateService::instance().installPendingUpdate());
    const qint64 fakePid = lastMarkerPid(marker2);
    QVERIFY(fakePid > 0);
    m_spawnedPids.append(fakePid);
    pending = readPending();
    QCOMPARE(pending.value(QStringLiteral("version")).toString(), version2);
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("installing"));
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), fakePid);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    QVERIFY(terminatePid(fakePid));
    QVERIFY(waitForCondition([&] { return !isPidAlive(fakePid); }, 3000));
    m_spawnedPids.removeAll(fakePid);
#else
    QSKIP("Windows 专用升级安装握手用例");
#endif
}

void TestLiveMixUpdate::windowsUnlaunchableInstallerKeepsPendingForRetry()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    if (!isCurrentProcessElevated()) {
        QSKIP("需要管理员权限才能尝试静默启动模拟安装程序");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    // 非 MZ/PK 格式的未知安装包：直接丢弃并提示前往官网。
    const QString versionA = QStringLiteral("2.2.5");
    const QString packageNameA = QStringLiteral("LiveMixStudio-2.2.5-setup.exe");
    const QString packagePathA = QDir(updatesDir()).filePath(packageNameA);
    const QByteArray plainPackage("plain-text-not-an-installer");
    QVERIFY(writeTextFile(packagePathA, plainPackage));
    writePendingMetadata(pendingMetadata(versionA, packageNameA,
                                         sha256Hex(plainPackage)));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePathA));
    QVERIFY(hasQueuedReport(QStringLiteral("更新包格式无法识别")));
    QMessageBox *box = visibleMessageBox(QStringLiteral("更新失败"));
    QVERIFY2(box, "格式无法识别的安装包应弹出官网兜底提示");
    QVERIFY(box->text().contains(QStringLiteral("https://www.gogoshine.com/")));
    QVERIFY(clickMessageBoxButton(box, QStringLiteral("关闭")));
    QVERIFY(waitForCondition([] {
        return visibleMessageBox(QStringLiteral("更新失败")) == nullptr;
    }, 2000));

    // 伪装的 MZ 文件不是合法可执行文件：ShellExecuteExW 启动失败，保留待安装状态等待重试。
    QDir(updatesDir()).removeRecursively();
    const QString versionB = QStringLiteral("2.2.6");
    const QString packageNameB = QStringLiteral("LiveMixStudio-2.2.6-setup.exe");
    const QString packagePathB = QDir(updatesDir()).filePath(packageNameB);
    QByteArray fakeExecutable("MZ");
    fakeExecutable += QByteArray("this-is-not-a-valid-pe-binary").repeated(4);
    QVERIFY(writeTextFile(packagePathB, fakeExecutable));
    writePendingMetadata(pendingMetadata(versionB, packageNameB,
                                         sha256Hex(fakeExecutable)));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(QFileInfo::exists(packagePathB));
    QJsonObject pending = readPending();
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("downloaded"));
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), 0);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    QVERIFY(hasQueuedReport(QStringLiteral("启动安装程序失败")));
    box = visibleMessageBox(QStringLiteral("更新失败"));
    QVERIFY2(box, "安装程序启动失败应弹出官网兜底提示");
    QVERIFY(box->text().contains(QStringLiteral("https://www.gogoshine.com/")));
    QVERIFY(clickMessageBoxButton(box, QStringLiteral("关闭")));
    QVERIFY(waitForCondition([] {
        return visibleMessageBox(QStringLiteral("更新失败")) == nullptr;
    }, 2000));
#else
    QSKIP("Windows 专用升级安装握手用例");
#endif
}

void TestLiveMixUpdate::windowsZipInstallerPackagePrefersSetupExe()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    if (!isCurrentProcessElevated()) {
        QSKIP("需要管理员权限才能静默启动模拟安装程序");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    const QString version = QStringLiteral("2.2.7");
    const QString packageName = QStringLiteral("LiveMixStudio-2.2.7-setup.zip");
    const QString marker = m_configDir->filePath(QStringLiteral("marker-zip.txt"));
    const QByteArray fakeBytes = readFile(fakeInstallerPath());
    QVERIFY(!fakeBytes.isEmpty());
    const QByteArray ini = QStringLiteral("mode=ready\ndelay_ms=50\nhold_ms=15000\n"
                                          "marker=%1\n")
                               .arg(marker)
                               .toUtf8();
    const QByteArray archive = buildStoreZip({
        {QStringLiteral("notes/readme.txt"), QByteArray("update notes")},
        {QStringLiteral("aaa-tool.exe"), fakeBytes},
        {QStringLiteral("sub/LiveMixStudioSetup.exe"), fakeBytes},
        {QStringLiteral("sub/fake-installer.ini"), ini},
    });
    const QString packagePath = QDir(updatesDir()).filePath(packageName);
    QVERIFY(writeTextFile(packagePath, archive));
    writePendingMetadata(pendingMetadata(version, packageName, sha256Hex(archive)));

    QVERIFY(UpdateService::instance().installPendingUpdate());
    QVERIFY(waitForCondition([&] { return QFileInfo::exists(marker); }, 4000));
    const QString markerText = readMarkerText(marker);
    QCOMPARE(markerRunCount(marker), 1);
    QVERIFY2(markerText.contains(QStringLiteral("event=ready")), qPrintable(markerText));
    QString normalized = markerText;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    QVERIFY2(normalized.toLower().contains(
                 QStringLiteral("/extracted/sub/livemixstudiosetup.exe")),
             qPrintable(markerText));
    QVERIFY(QFileInfo::exists(
        QDir(updatesDir()).filePath(QStringLiteral("extracted/sub/LiveMixStudioSetup.exe"))));

    const qint64 fakePid = lastMarkerPid(marker);
    QVERIFY(fakePid > 0);
    m_spawnedPids.append(fakePid);
    const QJsonObject pending = readPending();
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("installing"));
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), fakePid);
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    QVERIFY(terminatePid(fakePid));
    QVERIFY(waitForCondition([&] { return !isPidAlive(fakePid); }, 3000));
    m_spawnedPids.removeAll(fakePid);
#else
    QSKIP("Windows 专用升级安装握手用例");
#endif
}

void TestLiveMixUpdate::windowsBrokenZipPackageShowsManualFallback()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    const QString version = QStringLiteral("2.2.8");
    const QString packageName = QStringLiteral("LiveMixStudio-2.2.8-setup.zip");
    const QString packagePath = QDir(updatesDir()).filePath(packageName);
    QByteArray broken("PK\x03\x04", 4);
    broken += QByteArray("corrupted-zip-payload").repeated(6);
    QVERIFY(writeTextFile(packagePath, broken));
    writePendingMetadata(pendingMetadata(version, packageName, sha256Hex(broken)));

    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath));
    // 损坏 zip 的具体失败分支（解压失败/解压后无安装程序）随系统工具而异，
    // 上报内容可能与「缺少安装程序」的合法 zip 相同而被去重，这里只断言兜底结果。
    QMessageBox *box = visibleMessageBox(QStringLiteral("更新失败"));
    QVERIFY2(box, "损坏的 zip 更新包应弹出官网兜底提示");
    QVERIFY(box->text().contains(QStringLiteral("https://www.gogoshine.com/")));
    QVERIFY(clickMessageBoxButton(box, QStringLiteral("关闭")));
    QVERIFY(waitForCondition([] {
        return visibleMessageBox(QStringLiteral("更新失败")) == nullptr;
    }, 2000));
#else
    QSKIP("Windows 专用升级包解压用例");
#endif
}

void TestLiveMixUpdate::windowsZipWithoutInstallerShowsManualFallback()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    const QString version = QStringLiteral("2.2.9");
    const QString packageName = QStringLiteral("LiveMixStudio-2.2.9-setup.zip");
    const QString packagePath = QDir(updatesDir()).filePath(packageName);
    const QByteArray archive = buildStoreZip({
        {QStringLiteral("readme.txt"), QByteArray("no installer in this archive")},
    });
    QVERIFY(writeTextFile(packagePath, archive));
    writePendingMetadata(pendingMetadata(version, packageName, sha256Hex(archive)));

    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath));
    QVERIFY(hasQueuedReport(QStringLiteral("解压更新包失败"),
                            QStringLiteral("压缩包中未找到安装程序")));
    QMessageBox *box = visibleMessageBox(QStringLiteral("更新失败"));
    QVERIFY2(box, "缺少安装程序的 zip 更新包应弹出官网兜底提示");
    QVERIFY(box->text().contains(QStringLiteral("https://www.gogoshine.com/")));
    QVERIFY(clickMessageBoxButton(box, QStringLiteral("关闭")));
    QVERIFY(waitForCondition([] {
        return visibleMessageBox(QStringLiteral("更新失败")) == nullptr;
    }, 2000));
#else
    QSKIP("Windows 专用升级包解压用例");
#endif
}

void TestLiveMixUpdate::windowsPendingInstallCooldownSkipsAndAbandons()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }

    // 冷却期内（失败后 1 小时内）不拉起安装器、不修改待安装状态。
    const QString version = QStringLiteral("2.3.0");
    const QString packageName = QStringLiteral("LiveMixStudio-2.3.0-setup.exe");
    const QString marker = m_configDir->filePath(QStringLiteral("marker-cooldown.txt"));
    const qint64 cooldownAt = QDateTime::currentMSecsSinceEpoch() - 30LL * 60 * 1000;
    QString packagePath;
    QVERIFY(prepareFakeInstallerPackage(
        packageName,
        {QStringLiteral("mode=ready"), QStringLiteral("delay_ms=30"),
         QStringLiteral("marker=%1").arg(marker)},
        &packagePath));
    writePendingMetadata(pendingMetadata(version, packageName,
                                         sha256Hex(readFile(packagePath)),
                                         QStringLiteral("downloaded"), 1, 0,
                                         cooldownAt));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(marker));
    QJsonObject pending = readPending();
    QVERIFY(!pending.isEmpty());
    QCOMPARE(pending.value(QStringLiteral("state")).toString(),
             QStringLiteral("downloaded"));
    QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
    QCOMPARE(pending.value(QStringLiteral("lastAttemptAt")).toInteger(), cooldownAt);
    QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), 0);
    QVERIFY(QFileInfo::exists(packagePath));
    QVERIFY(visibleMessageBox(QStringLiteral("更新失败")) == nullptr);
    QVERIFY(queuedReports().isEmpty());

    // 已达到最大尝试次数：放弃并清理元数据/安装包，上报并提示前往官网。
    QDir(updatesDir()).removeRecursively();
    const QString version2 = QStringLiteral("2.3.1");
    const QString packageName2 = QStringLiteral("LiveMixStudio-2.3.1-setup.exe");
    const QString marker2 = m_configDir->filePath(QStringLiteral("marker-abandoned.txt"));
    QString packagePath2;
    QVERIFY(prepareFakeInstallerPackage(
        packageName2,
        {QStringLiteral("mode=ready"), QStringLiteral("marker=%1").arg(marker2)},
        &packagePath2));
    writePendingMetadata(pendingMetadata(version2, packageName2,
                                         sha256Hex(readFile(packagePath2)),
                                         QStringLiteral("downloaded"), 3));
    QVERIFY(!UpdateService::instance().installPendingUpdate());
    QVERIFY(!QFileInfo::exists(marker2));
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(packagePath2));
    QVERIFY(hasQueuedReport(QStringLiteral("自动更新多次安装失败，已放弃该更新包"),
                            QStringLiteral("version=2.3.1; attempts=3")));
    QMessageBox *box = visibleMessageBox(QStringLiteral("更新失败"));
    QVERIFY2(box, "放弃更新包后应弹出官网兜底提示");
    QVERIFY(box->text().contains(QStringLiteral("https://www.gogoshine.com/")));
    QVERIFY(clickMessageBoxButton(box, QStringLiteral("关闭")));
    QVERIFY(waitForCondition([] {
        return visibleMessageBox(QStringLiteral("更新失败")) == nullptr;
    }, 2000));
#else
    QSKIP("Windows 专用升级安装状态机用例");
#endif
}

void TestLiveMixUpdate::windowsPendingInstallRetryEdgeCases()
{
#ifdef Q_OS_WIN
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    if (!isCurrentProcessElevated()) {
        QSKIP("需要管理员权限才能静默启动模拟安装程序");
    }
    NamedMutexLock testLock(kTestInstallerMutexName);
    QVERIFY2(testLock.locked(), "等待升级安装测试串行锁超时");
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过升级安装模拟用例");
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    // 1) 冷却期已过（超过 1 小时）：重新尝试安装，尝试次数递增。
    {
        const qint64 expiredAt = now - 61LL * 60 * 1000;
        QString packagePath;
        QString marker;
        QVERIFY(setupReadyPackage(
            QStringLiteral("2.3.2"), QStringLiteral("cooldown-expired"),
            pendingMetadata(QStringLiteral("2.3.2"), QString(), QString(),
                            QStringLiteral("downloaded"), 1, 0, expiredAt),
            &packagePath, &marker));
        QVERIFY(UpdateService::instance().installPendingUpdate());
        QCOMPARE(markerRunCount(marker), 1);
        const qint64 fakePid = lastMarkerPid(marker);
        QVERIFY(fakePid > 0);
        m_spawnedPids.append(fakePid);
        QJsonObject pending = readPending();
        QCOMPARE(pending.value(QStringLiteral("state")).toString(),
                 QStringLiteral("installing"));
        QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 2);
        QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), fakePid);
        QVERIFY(terminatePid(fakePid));
        QVERIFY(waitForCondition([&] { return !isPidAlive(fakePid); }, 3000));
        m_spawnedPids.removeAll(fakePid);
    }

    // 2) 系统时间回拨导致 lastAttemptAt 在未来：不误判为冷却期，仍执行升级。
    {
        QString packagePath;
        QString marker;
        QVERIFY(setupReadyPackage(
            QStringLiteral("2.3.3"), QStringLiteral("clock-skew"),
            pendingMetadata(QStringLiteral("2.3.3"), QString(), QString(),
                            QStringLiteral("downloaded"), 1, 0,
                            now + 10LL * 60 * 1000),
            &packagePath, &marker));
        QVERIFY(UpdateService::instance().installPendingUpdate());
        QCOMPARE(markerRunCount(marker), 1);
        const qint64 fakePid = lastMarkerPid(marker);
        QVERIFY(fakePid > 0);
        m_spawnedPids.append(fakePid);
        QCOMPARE(readPending().value(QStringLiteral("attempts")).toInt(), 2);
        QVERIFY(terminatePid(fakePid));
        QVERIFY(waitForCondition([&] { return !isPidAlive(fakePid); }, 3000));
        m_spawnedPids.removeAll(fakePid);
    }

    // 3) 上次安装进程已退出且记录过期：从 installing 恢复为 downloaded 后继续安装。
    {
        QProcess exited;
        exited.start(fakeInstallerPath(), QStringList());
        QVERIFY(exited.waitForStarted(5000));
        const qint64 deadPid = exited.processId();
        QVERIFY(exited.waitForFinished(5000));
        QVERIFY(deadPid > 0);
        QVERIFY(!isPidAlive(deadPid));
        const qint64 staleAt = now - 2LL * 60 * 60 * 1000;
        QString packagePath;
        QString marker;
        QVERIFY(setupReadyPackage(
            QStringLiteral("2.3.4"), QStringLiteral("stale-installing"),
            pendingMetadata(QStringLiteral("2.3.4"), QString(), QString(),
                            QStringLiteral("installing"), 1, deadPid, staleAt),
            &packagePath, &marker));
        QVERIFY(UpdateService::instance().installPendingUpdate());
        QCOMPARE(markerRunCount(marker), 1);
        const qint64 fakePid = lastMarkerPid(marker);
        QVERIFY(fakePid > 0);
        QVERIFY(fakePid != deadPid);
        m_spawnedPids.append(fakePid);
        QJsonObject pending = readPending();
        QCOMPARE(pending.value(QStringLiteral("state")).toString(),
                 QStringLiteral("installing"));
        QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 2);
        QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), fakePid);
        QVERIFY(terminatePid(fakePid));
        QVERIFY(waitForCondition([&] { return !isPidAlive(fakePid); }, 3000));
        m_spawnedPids.removeAll(fakePid);
    }

    // 4) 正在安装且安装进程仍存活：等待提示后返回，不重复拉起安装器、不增加尝试次数。
    {
        const QString sleeperPath =
            m_configDir->filePath(QStringLiteral("fake-sleeper.exe"));
        QFile::remove(sleeperPath);
        QVERIFY(QFile::copy(fakeInstallerPath(), sleeperPath));
        QVERIFY(writeFakeInstallerIni(m_configDir->path(),
                                      {QStringLiteral("mode=sleep"),
                                       QStringLiteral("hold_ms=15000")}));
        ManagedProcess sleeper(sleeperPath, QStringList());
        QVERIFY(sleeper.waitStarted());
        const qint64 sleeperPid = sleeper.pid();
        QVERIFY(sleeperPid > 0);
        QVERIFY(isPidAlive(sleeperPid));

        QString packagePath;
        QString marker;
        QVERIFY(setupReadyPackage(
            QStringLiteral("2.3.5"), QStringLiteral("installing-alive"),
            pendingMetadata(QStringLiteral("2.3.5"), QString(), QString(),
                            QStringLiteral("installing"), 1, sleeperPid, now),
            &packagePath, &marker));
        QVERIFY(UpdateService::instance().installPendingUpdate());
        QVERIFY(!QFileInfo::exists(marker));
        QJsonObject pending = readPending();
        QCOMPARE(pending.value(QStringLiteral("state")).toString(),
                 QStringLiteral("installing"));
        QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
        QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), sleeperPid);
        sleeper.stop();
        QVERIFY(waitForCondition([&] { return !isPidAlive(sleeperPid); }, 3000));
    }

    // 5) 存在正在运行的 LiveMixStudio.exe：先推迟安装；旧实例退出后下次启动继续升级。
    {
        const QString fakeAppPath =
            m_configDir->filePath(QStringLiteral("LiveMixStudio.exe"));
        QFile::remove(fakeAppPath);
        QVERIFY(QFile::copy(fakeInstallerPath(), fakeAppPath));
        QVERIFY(writeFakeInstallerIni(m_configDir->path(),
                                      {QStringLiteral("mode=sleep"),
                                       QStringLiteral("hold_ms=15000")}));
        ManagedProcess fakeApp(fakeAppPath, QStringList());
        QVERIFY(fakeApp.waitStarted());
        const qint64 fakeAppPid = fakeApp.pid();
        QVERIFY(fakeAppPid > 0);
        QVERIFY(otherLiveMixStudioProcessRunning());

        QString packagePath;
        QString marker;
        QVERIFY(setupReadyPackage(
            QStringLiteral("2.3.6"), QStringLiteral("other-instance"),
            pendingMetadata(QStringLiteral("2.3.6"), QString(), QString(),
                            QStringLiteral("downloaded"), 0, 0, 0),
            &packagePath, &marker));
        QVERIFY(!UpdateService::instance().installPendingUpdate());
        QVERIFY(!QFileInfo::exists(marker));
        QJsonObject pending = readPending();
        QVERIFY(!pending.isEmpty());
        QCOMPARE(pending.value(QStringLiteral("state")).toString(),
                 QStringLiteral("downloaded"));
        QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 0);
        QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), 0);
        QVERIFY(QFileInfo::exists(packagePath));
        QVERIFY(visibleMessageBox(QStringLiteral("更新失败")) == nullptr);
        QVERIFY(queuedReports().isEmpty());

        fakeApp.stop();
        QVERIFY(waitForCondition([] { return !otherLiveMixStudioProcessRunning(); }, 3000));

        QVERIFY(UpdateService::instance().installPendingUpdate());
        QCOMPARE(markerRunCount(marker), 1);
        const qint64 fakePid = lastMarkerPid(marker);
        QVERIFY(fakePid > 0);
        m_spawnedPids.append(fakePid);
        pending = readPending();
        QCOMPARE(pending.value(QStringLiteral("state")).toString(),
                 QStringLiteral("installing"));
        QCOMPARE(pending.value(QStringLiteral("attempts")).toInt(), 1);
        QCOMPARE(pending.value(QStringLiteral("installerPid")).toInteger(), fakePid);
        QVERIFY(terminatePid(fakePid));
        QVERIFY(waitForCondition([&] { return !isPidAlive(fakePid); }, 3000));
        m_spawnedPids.removeAll(fakePid);
    }
#else
    QSKIP("Windows 专用升级安装状态机用例");
#endif
}

void TestLiveMixUpdate::cleanupOrphanedUpdateFilesRemovesResiduals()
{
#ifdef Q_OS_WIN
    if (otherLiveMixStudioProcessRunning()) {
        QSKIP("本机正在运行 LiveMixStudio，跳过更新残留清理用例");
    }
#elif defined(Q_OS_MACOS)
    if (QProcess::execute(QStringLiteral("/usr/bin/pgrep"),
                          {QStringLiteral("-x"), QStringLiteral("LiveMixStudio")}) == 0) {
        QSKIP("本机正在运行 LiveMixStudio，跳过更新残留清理用例");
    }
#endif
    if (currentPlatformKey().isEmpty()) {
        QSKIP("当前平台不支持自动更新");
    }
    QDir(updatesDir()).removeRecursively();
    QVERIFY(QDir().mkpath(updatesDir()));

    // 有效待安装状态：对应的安装包必须保留。
    const QString keepName =
        QStringLiteral("LiveMixStudio-2.2.0-setup") + packageExtension();
    const QString keepPath = QDir(updatesDir()).filePath(keepName);
    QVERIFY(writeTextFile(keepPath, "pending-package"));
    writePendingMetadata(pendingMetadata(QStringLiteral("2.2.0"), keepName,
                                         sha256Hex("pending-package")));

    // 升级残留：旧安装包、半成品下载、解压目录、临时状态文件及嵌套解压内容。
    const QString orphanPackage = QDir(updatesDir()).filePath(
        QStringLiteral("LiveMixStudio-2.1.9-setup") + packageExtension());
    const QString partPath = QDir(updatesDir()).filePath(
        QStringLiteral("LiveMixStudio-2.2.1-setup") + packageExtension()
        + QStringLiteral(".part"));
    const QString extractedDir = QDir(updatesDir()).filePath(QStringLiteral("extracted"));
    const QString extractedFile =
        QDir(extractedDir).filePath(QStringLiteral("sub/LiveMixStudioSetup.exe"));
    const QString statusPath =
        QDir(updatesDir()).filePath(QStringLiteral("install-status.txt"));
    QVERIFY(writeTextFile(orphanPackage, "old-package"));
    QVERIFY(writeTextFile(partPath, "partial-download"));
    QVERIFY(writeTextFile(extractedFile, "setup-executable"));
    QVERIFY(writeTextFile(statusPath, "ready\n"));

    UpdateService::instance().cleanupOrphanedUpdateFiles();

    QVERIFY(QFileInfo::exists(keepPath));
    QVERIFY(QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(orphanPackage));
    QVERIFY(!QFileInfo::exists(partPath));
    QVERIFY(!QFileInfo::exists(extractedDir));
    QVERIFY(!QFileInfo::exists(statusPath));

    // 元数据损坏时，对应安装包按孤儿清理，损坏的元数据一并移除。
    QVERIFY(writeTextFile(pendingUpdatePath(), "{bad"));
    UpdateService::instance().cleanupOrphanedUpdateFiles();
    QVERIFY(!QFileInfo::exists(pendingUpdatePath()));
    QVERIFY(!QFileInfo::exists(keepPath));

    // 无待安装元数据时（如手动「立即更新」下载的安装包）同样清理。
    const QString manualPackage = QDir(updatesDir()).filePath(
        QStringLiteral("LiveMixStudio-2.2.2-setup") + packageExtension());
    QVERIFY(writeTextFile(manualPackage, "manual-package"));
    UpdateService::instance().cleanupOrphanedUpdateFiles();
    QVERIFY(!QFileInfo::exists(manualPackage));
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    app.setApplicationVersion(QStringLiteral("2.1.0"));
    cleanTestPaths();
    TestLiveMixUpdate tc;
    const int status = QTest::qExec(&tc, argc, argv);
    cleanTestPaths();
    return status;
}

#include "tst_livemix_update.moc"
