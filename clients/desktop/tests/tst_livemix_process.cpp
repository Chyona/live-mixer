// LiveMix 客户端进程级可靠性测试（Qt Test）。
//
// 通过子进程探针 livemix_probe 验证：日志文件落盘 / 轮转 30 份 / 不可写目录降级 /
// 致命日志钩子；真实 SIGSEGV、abort、未捕获异常、qFatal 的崩溃记录；
// 设备指纹生成、持久化、损坏修复与多线程并发一致性。
// 只读写测试专属的临时目录与 LiveMixTests/LiveMixClientTests 标准路径。

#include <QtTest>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>

#include "TestIdentity.h"

namespace {


struct ProbeResult
{
    int exitCode = -1;
    QProcess::ExitStatus exitStatus = QProcess::NormalExit;
    QString stdoutText;
    QString stderrText;
    bool startOk = false;
};

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(data) == data.size();
}

QString probePath()
{
#ifdef Q_OS_WIN
    const QString name = QStringLiteral("livemix_probe.exe");
#else
    const QString name = QStringLiteral("livemix_probe");
#endif
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}

ProbeResult runProbe(const QString &mode, const QMap<QString, QString> &extraEnv = {},
                     int timeoutMs = 15000)
{
    ProbeResult result;
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
        env.insert(it.key(), it.value());
    }
    process.setProcessEnvironment(env);
    process.setProgram(probePath());
    process.setArguments({mode});
    process.start();
    if (!process.waitForStarted(5000)) {
        return result;
    }
    result.startOk = true;
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(3000);
    }
    result.exitCode = process.exitCode();
    result.exitStatus = process.exitStatus();
    result.stdoutText = QString::fromUtf8(process.readAllStandardOutput());
    result.stderrText = QString::fromUtf8(process.readAllStandardError());
    return result;
}

QString valueFor(const QString &stdoutText, const QString &key)
{
    const QStringList lines = stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        if (line.startsWith(key + QLatin1Char('='))) {
            return line.mid(key.size() + 1).trimmed();
        }
    }
    return {};
}

QString appConfigDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
}

QString crashDirectory()
{
    return QDir(appConfigDir()).filePath(QStringLiteral("crash_reports"));
}

QString deviceIdPath()
{
    return QDir(appConfigDir()).filePath(QStringLiteral("device_id"));
}

void cleanTestAppConfig()
{
    const QString path = appConfigDir();
    if (!path.isEmpty() && path.contains(livemixTestOrg())) {
        QDir(path).removeRecursively();
    }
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

class TestLiveMixProcess : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();

    void loggerWritesDailyFileAndRecentLog();
    void loggerPrunesOldFilesTo30();
    void loggerInvalidDirectoryFallsBackGracefully();
    void fatalHookRunsBeforeAbort();

    void crashSegvWritesReport();
    void crashAbortWritesReport();
    void crashTerminateWritesReport();
    void crashFatalWritesSingleReportWithLog();

    void identityPersistsAndRepairsCorruption();
    void identityConcurrentCallsReturnSameFingerprint();

private:
    QTemporaryDir *m_dir = nullptr;
    QString m_logDir;
};

void TestLiveMixProcess::initTestCase()
{
    QCoreApplication::setOrganizationName(livemixTestOrg());
    QCoreApplication::setApplicationName(livemixTestApp());
    QCoreApplication::setApplicationVersion(QStringLiteral("2.1.7"));
    m_dir = new QTemporaryDir();
    QVERIFY(m_dir->isValid());
    m_logDir = m_dir->filePath(QStringLiteral("logs"));
    QVERIFY2(QFileInfo::exists(probePath()),
             qPrintable(QStringLiteral("找不到探针程序：%1").arg(probePath())));
}

void TestLiveMixProcess::cleanupTestCase()
{
    cleanTestAppConfig();
    delete m_dir;
    m_dir = nullptr;
}

void TestLiveMixProcess::init()
{
    QDir(m_logDir).removeRecursively();
    QVERIFY(QDir().mkpath(m_logDir));
    cleanTestAppConfig();
}

void TestLiveMixProcess::loggerWritesDailyFileAndRecentLog()
{
    const ProbeResult result =
        runProbe(QStringLiteral("logger-basic"),
                 {{QStringLiteral("LIVEMIX_LOG_DIR"), m_logDir}});
    QVERIFY(result.startOk);
    QCOMPARE(result.exitStatus, QProcess::NormalExit);
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("INSTALL_OK")), QStringLiteral("1"));
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("RECENT_OK")), QStringLiteral("1"));
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("BOUNDED_OK")), QStringLiteral("1"));
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("ZERO_OK")), QStringLiteral("1"));
    QCOMPARE(QDir::cleanPath(valueFor(result.stdoutText, QStringLiteral("LOG_DIR"))),
             QDir::cleanPath(m_logDir));
    // 日志同时镜像到 stderr。
    QVERIFY(result.stderrText.contains(QStringLiteral("probe-line-1 中文")));
    QVERIFY(result.stderrText.contains(QStringLiteral("probe-line-2")));

    const QString today =
        m_logDir + QLatin1Char('/') + QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"))
        + QStringLiteral(".log");
    QVERIFY(QFileInfo::exists(today));
    const QString content = QString::fromUtf8(readFile(today));
    QVERIFY(content.contains(QStringLiteral("[INFO]")));
    QVERIFY(content.contains(QStringLiteral("[WARN]")));
    QVERIFY(content.contains(QStringLiteral("probe-line-1 中文")));
    QVERIFY(content.contains(QStringLiteral("probe-line-2")));
    // 每行带时间戳与源码位置，便于故障排查。
    QVERIFY(content.contains(QStringLiteral("livemix_probe.cpp")));
}

void TestLiveMixProcess::loggerPrunesOldFilesTo30()
{
    // 预先放入 35 份历史日志 + 1 个非日期文件；启动后应只保留最新 30 份日期日志。
    for (int i = 0; i < 35; ++i) {
        const QString name = QDate(2020, 1, 1).addDays(i).toString(QStringLiteral("yyyy-MM-dd"))
            + QStringLiteral(".log");
        QVERIFY(writeFile(QDir(m_logDir).filePath(name), "old log\n"));
    }
    QVERIFY(writeFile(QDir(m_logDir).filePath(QStringLiteral("random.log")), "keep\n"));

    const ProbeResult result =
        runProbe(QStringLiteral("logger-basic"),
                 {{QStringLiteral("LIVEMIX_LOG_DIR"), m_logDir}});
    QCOMPARE(result.exitCode, 0);

    QStringList dated;
    int otherFiles = 0;
    for (const QString &name : QDir(m_logDir).entryList(QDir::Files)) {
        const QString base = QFileInfo(name).completeBaseName();
        if (QDate::fromString(base, QStringLiteral("yyyy-MM-dd")).isValid()) {
            dated.append(name);
        } else {
            ++otherFiles;
        }
    }
    std::sort(dated.begin(), dated.end());
    QCOMPARE(dated.size(), 30);
    // 最旧的 6 份被清理，最新旧文件与今天的文件保留。
    QVERIFY(!QFileInfo::exists(QDir(m_logDir).filePath(QStringLiteral("2020-01-01.log"))));
    QVERIFY(!QFileInfo::exists(QDir(m_logDir).filePath(QStringLiteral("2020-01-06.log"))));
    QVERIFY(QFileInfo::exists(QDir(m_logDir).filePath(QStringLiteral("2020-01-07.log"))));
    QVERIFY(QFileInfo::exists(QDir(m_logDir).filePath(QStringLiteral("2020-02-04.log"))));
    QVERIFY(QFileInfo::exists(QDir(m_logDir).filePath(QStringLiteral("random.log"))));
    QCOMPARE(otherFiles, 1);
}

void TestLiveMixProcess::loggerInvalidDirectoryFallsBackGracefully()
{
    const QString blocker = m_dir->filePath(QStringLiteral("logs-blocker"));
    QVERIFY(writeFile(blocker, "not a directory"));
    const ProbeResult result = runProbe(
        QStringLiteral("logger-bad-dir"),
        {{QStringLiteral("LIVEMIX_LOG_DIR"), blocker + QStringLiteral("/nested")}});
    QVERIFY(result.startOk);
    QCOMPARE(result.exitStatus, QProcess::NormalExit);
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("INSTALL_OK")),
             QStringLiteral("0"));
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("RECENT_OK")),
             QStringLiteral("1"));
    QVERIFY(result.stderrText.contains(QStringLiteral("no-dir-recent-line")));
    QVERIFY(!QFileInfo::exists(blocker + QStringLiteral("/nested")));
}

void TestLiveMixProcess::fatalHookRunsBeforeAbort()
{
    const QString hookFile = m_dir->filePath(QStringLiteral("fatal-hook.txt"));
    const ProbeResult result = runProbe(
        QStringLiteral("logger-fatal"),
        {{QStringLiteral("LIVEMIX_LOG_DIR"), m_logDir},
         {QStringLiteral("PROBE_HOOK_FILE"), hookFile}});
    QVERIFY(result.startOk);
    // 不同平台 / Qt 版本对信号退出的映射可能为 CrashExit 或 exitCode>=128。
    QVERIFY(result.exitStatus == QProcess::ExitStatus::CrashExit || result.exitCode != 0);
    QVERIFY(QFileInfo::exists(hookFile));
    QCOMPARE(QString::fromUtf8(readFile(hookFile)), QStringLiteral("fatal-boom-xyz"));
    const QString today =
        m_logDir + QLatin1Char('/') + QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"))
        + QStringLiteral(".log");
    const QString content = QString::fromUtf8(readFile(today));
    QVERIFY(content.contains(QStringLiteral("[FATAL]")));
    QVERIFY(content.contains(QStringLiteral("fatal-boom-xyz")));
}

void TestLiveMixProcess::crashSegvWritesReport()
{
    const ProbeResult result =
        runProbe(QStringLiteral("crash-segv"),
                 {{QStringLiteral("LIVEMIX_LOG_DIR"), m_logDir}});
    QVERIFY(result.startOk);
    QVERIFY(result.exitStatus == QProcess::ExitStatus::CrashExit || result.exitCode != 0);
    const QStringList files =
        QDir(crashDirectory()).entryList({QStringLiteral("crash-*.txt")}, QDir::Files);
    QCOMPARE(files.size(), 1);
    QVERIFY(files.first().startsWith(QStringLiteral("crash-")));
    QVERIFY(!files.first().startsWith(QStringLiteral("crash-fatal-")));
    const QString content =
        QString::fromUtf8(readFile(QDir(crashDirectory()).filePath(files.first())));
    QVERIFY(content.contains(QStringLiteral("kind=signal")));
    QVERIFY(content.contains(QStringLiteral("signalName=SIGSEGV")));
    QVERIFY(content.contains(QStringLiteral("pid=")));
    QVERIFY(content.contains(QStringLiteral("time=")));
    QVERIFY(content.contains(QStringLiteral("process terminated by signal")));
}

void TestLiveMixProcess::crashAbortWritesReport()
{
    const ProbeResult result =
        runProbe(QStringLiteral("crash-abort"),
                 {{QStringLiteral("LIVEMIX_LOG_DIR"), m_logDir}});
    QVERIFY(result.startOk);
    QVERIFY(result.exitStatus == QProcess::ExitStatus::CrashExit || result.exitCode != 0);
    const QStringList files =
        QDir(crashDirectory()).entryList({QStringLiteral("crash-*.txt")}, QDir::Files);
    QCOMPARE(files.size(), 1);
    const QString content =
        QString::fromUtf8(readFile(QDir(crashDirectory()).filePath(files.first())));
    QVERIFY(content.contains(QStringLiteral("kind=signal")));
    QVERIFY(content.contains(QStringLiteral("signalName=SIGABRT")));
}

void TestLiveMixProcess::crashTerminateWritesReport()
{
    const ProbeResult result =
        runProbe(QStringLiteral("crash-terminate"),
                 {{QStringLiteral("LIVEMIX_LOG_DIR"), m_logDir}});
    QVERIFY(result.startOk);
    QVERIFY(result.exitStatus == QProcess::ExitStatus::CrashExit || result.exitCode != 0);
    const QStringList files =
        QDir(crashDirectory()).entryList({QStringLiteral("crash-*.txt")}, QDir::Files);
    QCOMPARE(files.size(), 1);
    const QString content =
        QString::fromUtf8(readFile(QDir(crashDirectory()).filePath(files.first())));
    QVERIFY(content.contains(QStringLiteral("kind=terminate")));
    QVERIFY(content.contains(QStringLiteral("std::terminate called")));
}

void TestLiveMixProcess::crashFatalWritesSingleReportWithLog()
{
    const ProbeResult result =
        runProbe(QStringLiteral("crash-fatal"),
                 {{QStringLiteral("LIVEMIX_LOG_DIR"), m_logDir}});
    QVERIFY(result.startOk);
    QVERIFY(result.exitStatus == QProcess::ExitStatus::CrashExit || result.exitCode != 0);
    const QStringList files =
        QDir(crashDirectory()).entryList({QStringLiteral("crash-*.txt")}, QDir::Files);
    // qFatal 后应只写一份 fatal 记录，不能重复生成 SIGABRT 记录。
    QCOMPARE(files.size(), 1);
    QVERIFY(files.first().startsWith(QStringLiteral("crash-fatal-")));
    const QString content =
        QString::fromUtf8(readFile(QDir(crashDirectory()).filePath(files.first())));
    QVERIFY(content.contains(QStringLiteral("kind=fatal")));
    QVERIFY(content.contains(QStringLiteral("message=fatal-crash-message")));
    QVERIFY(content.contains(QStringLiteral("log:")));
    QVERIFY(content.contains(QStringLiteral("before-fatal-log-line-中文")));
    QVERIFY(content.contains(QStringLiteral("fatal-crash-message")));
}

void TestLiveMixProcess::identityPersistsAndRepairsCorruption()
{
    // 首次启动生成并持久化指纹。
    ProbeResult result = runProbe(QStringLiteral("identity-clean"));
    QCOMPARE(result.exitCode, 0);
    const QString first = valueFor(result.stdoutText, QStringLiteral("FINGERPRINT"));
    QVERIFY2(isValidFingerprint(first), qPrintable(first));
    QVERIFY(QFileInfo::exists(deviceIdPath()));
    QCOMPARE(QString::fromUtf8(readFile(deviceIdPath())).trimmed(), first);
#ifndef Q_OS_WIN
    const QFileDevice::Permissions perms = QFile::permissions(deviceIdPath());
    const QFileDevice::Permissions others = QFileDevice::ReadGroup
        | QFileDevice::WriteGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther
        | QFileDevice::WriteOther | QFileDevice::ExeOther;
    QCOMPARE(perms & others, QFileDevice::Permissions());
#endif

    // 已有合法指纹直接复用，不重新生成。
    result = runProbe(QStringLiteral("identity-clean"));
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("FINGERPRINT")), first);

    // 损坏内容（非法字符/过短）被替换为新的合法指纹并写回。
    QVERIFY(writeFile(deviceIdPath(), "bad id!\n"));
    result = runProbe(QStringLiteral("identity-clean"));
    QCOMPARE(result.exitCode, 0);
    const QString repaired = valueFor(result.stdoutText, QStringLiteral("FINGERPRINT"));
    QVERIFY(isValidFingerprint(repaired));
    QVERIFY(repaired != QStringLiteral("bad id!"));
    QCOMPARE(QString::fromUtf8(readFile(deviceIdPath())).trimmed(), repaired);

    // 历史合法格式（带下划线）保留。
    QVERIFY(writeFile(deviceIdPath(), "legacy_device_0001\n"));
    result = runProbe(QStringLiteral("identity-clean"));
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("FINGERPRINT")),
             QStringLiteral("legacy_device_0001"));
}

void TestLiveMixProcess::identityConcurrentCallsReturnSameFingerprint()
{
    QVERIFY(!QFileInfo::exists(deviceIdPath()));
    const ProbeResult result = runProbe(
        QStringLiteral("identity-concurrent"),
        {{QStringLiteral("LIVEMIX_LOG_DIR"), m_logDir}});
    QCOMPARE(result.exitStatus, QProcess::NormalExit);
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(valueFor(result.stdoutText, QStringLiteral("UNIQUE_COUNT")), QStringLiteral("1"));
    const QString fingerprint = valueFor(result.stdoutText, QStringLiteral("FINGERPRINT"));
    QVERIFY(isValidFingerprint(fingerprint));
    QCOMPARE(QString::fromUtf8(readFile(deviceIdPath())).trimmed(), fingerprint);
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    app.setApplicationVersion(QStringLiteral("2.1.7"));
    TestLiveMixProcess tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_livemix_process.moc"
