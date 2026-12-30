#include "CrashHandler.h"

#include "Logger.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QDateTime>
#include <QCoreApplication>

#include <csignal>
#include <cstdio>
#include <exception>
#include <cstdlib>
#include <cstring>
#include <ctime>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>
#endif

namespace {

#if defined(Q_OS_WIN)
constexpr int kMaxPathBytes = 1024;
#else
constexpr int kMaxPathBytes = PATH_MAX > 1024 ? 2048 : 1024;
#endif

char g_crashDir[kMaxPathBytes] = {0};
bool g_installed = false;
volatile std::sig_atomic_t g_handled = 0;

void formatNow(char *out, size_t outSize)
{
    const std::time_t now = std::time(nullptr);
    std::tm tmValue{};
#if defined(Q_OS_WIN)
    localtime_s(&tmValue, &now);
#else
    localtime_r(&now, &tmValue);
#endif
    std::strftime(out, outSize, "%Y-%m-%d %H:%M:%S", &tmValue);
}

// 在崩溃上下文里安全的文件写入：不使用 QString/QObject，只调用 open/write/close。
bool writeCrashFileLowLevel(const char *prefix, const char *content)
{
    if (g_crashDir[0] == '\0') {
        return false;
    }
    char path[kMaxPathBytes + 128];
#if defined(Q_OS_WIN)
    const int pid = static_cast<int>(GetCurrentProcessId());
    const unsigned long long stamp =
        static_cast<unsigned long long>(std::time(nullptr));
    std::snprintf(path, sizeof(path), "%s\\%s-%d-%llu.txt", g_crashDir, prefix,
                  pid, stamp);
    const int fd = _open(path, _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY,
                         _S_IREAD | _S_IWRITE);
    if (fd < 0) {
        return false;
    }
    const int length = static_cast<int>(std::strlen(content));
    const bool ok = _write(fd, content, length) == length;
    _close(fd);
#else
    const int pid = static_cast<int>(getpid());
    const unsigned long long stamp =
        static_cast<unsigned long long>(std::time(nullptr));
    std::snprintf(path, sizeof(path), "%s/%s-%d-%llu.txt", g_crashDir, prefix,
                  pid, stamp);
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return false;
    }
    const ssize_t length = static_cast<ssize_t>(std::strlen(content));
    const bool ok = ::write(fd, content, length) == length;
    ::close(fd);
#endif
    return ok;
}

void writeLowLevelCrash(const char *prefix, const char *kind, int signalNumber,
                        const char *signalName, const void *address,
                        const char *message)
{
    char timeText[64];
    formatNow(timeText, sizeof(timeText));
    char body[4096];
    std::snprintf(body, sizeof(body),
                  "kind=%s\nsignal=%d\nsignalName=%s\naddress=%p\npid=%d\n"
                  "time=%s\nmessage=%s\n",
                  kind, signalNumber, signalName ? signalName : "", address,
                  static_cast<int>(
#if defined(Q_OS_WIN)
                      GetCurrentProcessId()
#else
                      getpid()
#endif
                      ),
                  timeText, message ? message : "");
    writeCrashFileLowLevel(prefix, body);
}

#if !defined(Q_OS_WIN)
const char *signalName(int sig)
{
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGABRT:
        return "SIGABRT";
    case SIGBUS:
        return "SIGBUS";
    case SIGILL:
        return "SIGILL";
    case SIGFPE:
        return "SIGFPE";
    default:
        return "SIGNAL";
    }
}

void signalHandler(int sig, siginfo_t *info, void * /*context*/)
{
    if (g_handled == 0) {
        g_handled = 1;
        const void *address = info ? info->si_addr : nullptr;
        writeLowLevelCrash("crash", "signal", sig, signalName(sig), address,
                           "process terminated by signal");
    }
    // 恢复默认处理并重新抛出，保留系统级崩溃报告/转储行为。
    struct sigaction action {};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    sigaction(sig, &action, nullptr);
    raise(sig);
    _exit(128 + sig);
}
#endif

#if defined(Q_OS_WIN)
const char *windowsSignalName(int sig)
{
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGABRT:
        return "SIGABRT";
    case SIGILL:
        return "SIGILL";
    case SIGFPE:
        return "SIGFPE";
    default:
        return "SIGNAL";
    }
}

// Windows 硬件访问违例由 SEH 过滤器捕获；这里覆盖 MSVC CRT 的 raise()/abort()
// 等信号路径（如 crash-abort、qFatal 的 abort），与 POSIX 信号报告保持一致。
void crtSignalHandler(int sig)
{
    if (g_handled == 0) {
        g_handled = 1;
        writeLowLevelCrash("crash", "signal", sig, windowsSignalName(sig), nullptr,
                           "process terminated by signal");
    }
    std::signal(sig, SIG_DFL);
    _exit(128 + sig);
}
#endif

void terminateHandler()
{
    if (g_handled == 0) {
        g_handled = 1;
        writeLowLevelCrash("crash", "terminate", 0, "", nullptr,
                           "std::terminate called (uncaught exception)");
    }
    std::abort();
}

#if defined(Q_OS_WIN)
LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS *info)
{
    if (g_handled == 0) {
        g_handled = 1;
        const DWORD code = info && info->ExceptionRecord
            ? info->ExceptionRecord->ExceptionCode
            : 0;
        const void *address = info && info->ExceptionRecord
            ? info->ExceptionRecord->ExceptionAddress
            : nullptr;
        // MSVC 未捕获 C++ 异常以 SEH 异常码 0xE06D7363 进入过滤器，语义上等价于
        // std::terminate，与 POSIX terminateHandler 保持同一崩溃报告格式。
        constexpr DWORD kMsvcCppException = 0xE06D7363UL;
        if (code == kMsvcCppException) {
            writeLowLevelCrash("crash", "terminate", 0, "", address,
                               "std::terminate called (uncaught exception)");
        } else {
            char message[128];
            std::snprintf(message, sizeof(message), "exceptionCode=0x%08lX",
                          static_cast<unsigned long>(code));
            writeLowLevelCrash("crash", "exception", 0, "", address, message);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

QString resolveCrashDirectory()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("crash_reports"));
}

} // namespace

namespace CrashHandler {

void install()
{
    if (g_installed) {
        return;
    }
    g_installed = true;

    const QString dir = resolveCrashDirectory();
    QDir().mkpath(dir);
    const QByteArray utf8 = dir.toUtf8();
    if (utf8.size() < static_cast<int>(sizeof(g_crashDir))) {
        std::memcpy(g_crashDir, utf8.constData(),
                    static_cast<size_t>(utf8.size()) + 1);
    }

    std::set_terminate(terminateHandler);

    Logger::setFatalHook(&CrashHandler::handleFatal);

#if defined(Q_OS_WIN)
    std::signal(SIGSEGV, crtSignalHandler);
    std::signal(SIGABRT, crtSignalHandler);
    std::signal(SIGILL, crtSignalHandler);
    std::signal(SIGFPE, crtSignalHandler);
    SetUnhandledExceptionFilter(unhandledExceptionFilter);
#else
    struct sigaction action {};
    action.sa_sigaction = signalHandler;
    action.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&action.sa_mask);
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGABRT, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);
    sigaction(SIGILL, &action, nullptr);
    sigaction(SIGFPE, &action, nullptr);
#endif
}

QString crashDirectory()
{
    if (!g_installed) {
        return QString();
    }
    return QString::fromUtf8(g_crashDir);
}

void handleFatal(const QString &message)
{
    if (!g_installed) {
        return;
    }
    // 阻止随后的 abort 再写入一份 SIGABRT 崩溃记录（同一错误只保留 fatal 记录）。
    g_handled = 1;
    const QString dir = resolveCrashDirectory();
    QDir().mkpath(dir);
    const QString stamp =
        QString::number(QDateTime::currentMSecsSinceEpoch());
    const QString path = QDir(dir).filePath(
        QStringLiteral("crash-fatal-%1-%2.txt")
            .arg(QCoreApplication::applicationPid())
            .arg(stamp));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return;
    }
    QString content;
    content += QStringLiteral("kind=fatal\n");
    content += QStringLiteral("pid=%1\n").arg(QCoreApplication::applicationPid());
    content += QStringLiteral("time=%1\n")
                   .arg(QDateTime::currentDateTime().toString(Qt::ISODate));
    content += QStringLiteral("message=%1\n").arg(message);
    content += QStringLiteral("log:\n");
    content += Logger::recentLog(32 * 1024);
    file.write(content.toUtf8());
    file.commit();
}

} // namespace CrashHandler
