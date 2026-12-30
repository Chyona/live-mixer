// LiveMix 客户端进程级测试探针（仅测试使用，不修改 LiveMix 源码）。
//
// 由 tst_livemix_process 以子进程方式调用，用于验证真实信号 / abort / terminate /
// qFatal 崩溃兜底、日志落盘与轮转、设备指纹生成与损坏修复。

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QThread>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <set>
#include <stdexcept>
#include <vector>

#ifdef Q_OS_WIN
#include <crtdbg.h>
#endif

#include "core/ClientIdentity.h"
#include "core/CrashHandler.h"
#include "core/Logger.h"

#include "TestIdentity.h"

namespace {

void printLine(const QString &key, const QString &value)
{
    const QByteArray line = key.toUtf8() + '=' + value.toUtf8() + '\n';
    std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout);
    std::fflush(stdout);
}

void installLoggingAndCrash()
{
    Logger::install();
    CrashHandler::install();
}

} // namespace

int main(int argc, char **argv)
{
#ifdef Q_OS_WIN
    // 测试探针在 Windows Debug CRT 下调用 abort() 时默认会弹出调试对话框
    // 阻塞进程；关闭提示仅影响探针进程，避免 crash-abort 用例长时间挂起。
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    // qFatal 在 Debug 版 Qt 中会进入 CRT 报告弹窗；重定向到 stderr 以正常退出。
    _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    QCoreApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    app.setApplicationVersion(QStringLiteral("2.1.7"));

    const QString mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    if (mode == QLatin1String("logger-basic")) {
        const bool installed = Logger::install();
        printLine(QStringLiteral("INSTALL_OK"), installed ? QStringLiteral("1") : QStringLiteral("0"));
        printLine(QStringLiteral("LOG_DIR"), Logger::logDirectory());
        qInfo().noquote() << QStringLiteral("probe-line-1 中文");
        qWarning().noquote() << QStringLiteral("probe-line-2");
        const QString recent = Logger::recentLog(4096);
        printLine(QStringLiteral("RECENT_OK"), recent.contains(QStringLiteral("probe-line-1 中文"))
                                                 && recent.contains(QStringLiteral("probe-line-2"))
                                             ? QStringLiteral("1")
                                             : QStringLiteral("0"));
        const QString bounded = Logger::recentLog(40);
        printLine(QStringLiteral("BOUNDED_OK"),
                  bounded.toUtf8().size() <= 40 ? QStringLiteral("1") : QStringLiteral("0"));
        printLine(QStringLiteral("ZERO_OK"),
                  Logger::recentLog(0).isEmpty() && Logger::recentLog(-5).isEmpty()
                      ? QStringLiteral("1")
                      : QStringLiteral("0"));
        return 0;
    }
    if (mode == QLatin1String("logger-bad-dir")) {
        const bool installed = Logger::install();
        printLine(QStringLiteral("INSTALL_OK"), installed ? QStringLiteral("1") : QStringLiteral("0"));
        qWarning().noquote() << QStringLiteral("no-dir-recent-line");
        printLine(QStringLiteral("RECENT_OK"),
                  Logger::recentLog(4096).contains(QStringLiteral("no-dir-recent-line"))
                      ? QStringLiteral("1")
                      : QStringLiteral("0"));
        return 0;
    }
    if (mode == QLatin1String("logger-fatal")) {
        Logger::install();
        Logger::setFatalHook([](const QString &message) {
            const QString path = qEnvironmentVariable("PROBE_HOOK_FILE");
            QFile file(path);
            if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                file.write(message.toUtf8());
                file.flush();
            }
        });
        qFatal("fatal-boom-xyz");
    }
    if (mode == QLatin1String("identity-clean")) {
        printLine(QStringLiteral("FINGERPRINT"), ClientIdentity::fingerprint());
        return 0;
    }
    if (mode == QLatin1String("identity-concurrent")) {
        constexpr int kThreads = 8;
        QStringList values(kThreads);
        std::vector<QThread *> threads;
        for (int i = 0; i < kThreads; ++i) {
            QThread *thread = QThread::create([&, i] {
                values[i] = ClientIdentity::fingerprint();
            });
            threads.push_back(thread);
            thread->start();
        }
        for (QThread *thread : threads) {
            thread->wait();
            delete thread;
        }
        QString first = values.first();
        bool allSame = true;
        for (const QString &value : values) {
            if (value != first) {
                allSame = false;
            }
        }
        printLine(QStringLiteral("UNIQUE_COUNT"), allSame ? QStringLiteral("1") : QStringLiteral("2"));
        printLine(QStringLiteral("FINGERPRINT"), first);
        return 0;
    }
    if (mode == QLatin1String("crash-segv") || mode == QLatin1String("crash-abort")) {
        installLoggingAndCrash();
        qInfo().noquote() << QStringLiteral("probe-before-crash");
        if (mode == QLatin1String("crash-segv")) {
            ::raise(SIGSEGV);
        } else {
            ::abort();
        }
        return 0;
    }
    if (mode == QLatin1String("crash-terminate")) {
        installLoggingAndCrash();
        qInfo().noquote() << QStringLiteral("probe-before-terminate");
        throw std::runtime_error("uncaught exception for test");
    }
    if (mode == QLatin1String("crash-fatal")) {
        installLoggingAndCrash();
        qInfo().noquote() << QStringLiteral("before-fatal-log-line-中文");
        qFatal("fatal-crash-message");
    }
    std::fprintf(stderr, "unknown probe mode: %s\n", qPrintable(mode));
    return 2;
}
