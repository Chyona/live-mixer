#include "SingleInstance.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QSharedPointer>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>
#include <QTimer>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

constexpr int kNotifyConnectTimeoutMs = 300;
constexpr int kNotifyWriteTimeoutMs = 500;
constexpr int kNotifyAckTimeoutMs = 800;
constexpr int kStartupRetryCount = 15;
constexpr int kStartupRetryIntervalMs = 100;

QString sanitizedKey(const QString &key)
{
    QString cleaned;
    const QString trimmed = key.trimmed();
    for (const QChar ch : trimmed) {
        if (ch.unicode() < 128 && (ch.isLetterOrNumber() || ch == QLatin1Char('-')
                                   || ch == QLatin1Char('_'))) {
            cleaned.append(ch);
        } else {
            cleaned.append(QLatin1Char('-'));
        }
    }
    return cleaned.isEmpty() ? QStringLiteral("livemix-studio") : cleaned;
}

// 按用户隔离锁文件与套接字名，避免同一台机器上的不同用户互相拦截。
QString userScopeSuffix()
{
    QString identity = QDir::homePath();
    if (identity.isEmpty()) {
        identity = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
    }
    const QByteArray digest =
        QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QString::fromLatin1(digest.left(12));
}

QStringList lockCandidateDirectories()
{
    QStringList dirs;
    const QString dataDir =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!dataDir.isEmpty()) {
        dirs.append(dataDir);
    }
    dirs.append(QDir::tempPath());
    return dirs;
}

bool notifyPrimaryInstance(const QString &serverName)
{
    QLocalSocket socket;
    socket.connectToServer(serverName);
    if (!socket.waitForConnected(kNotifyConnectTimeoutMs)) {
        return false;
    }
    static const QByteArray kMessage("activate\n");
    if (socket.write(kMessage) != kMessage.size()) {
        return false;
    }
    if (!socket.waitForBytesWritten(kNotifyWriteTimeoutMs)) {
        return false;
    }
    // 等待主实例处理完激活请求（窗口已带到前台）后再退出；超时不视为失败。
    if (socket.bytesAvailable() == 0) {
        socket.waitForReadyRead(kNotifyAckTimeoutMs);
    }
    socket.readAll();
    socket.disconnectFromServer();
    return true;
}

void allowPrimaryToTakeForeground(qint64 primaryPid)
{
#if defined(Q_OS_WIN)
    if (primaryPid > 0) {
        // 二次启动进程通常持有前台权限，授权主实例把已有窗口带到最前；
        // 否则 SetForegroundWindow 可能只让任务栏闪烁而窗口不前置。
        AllowSetForegroundWindow(static_cast<DWORD>(primaryPid));
    }
#else
    Q_UNUSED(primaryPid);
#endif
}

} // namespace

SingleInstanceGuard::SingleInstanceGuard(QObject *parent)
    : QObject(parent)
{
}

SingleInstanceGuard::~SingleInstanceGuard()
{
    if (m_server) {
        m_server->close();
        QLocalServer::removeServer(m_serverName);
    }
    m_lock.reset();
}

SingleInstance::Result SingleInstanceGuard::acquire(const QString &key)
{
    m_primary = false;
    m_serverName = sanitizedKey(key) + QLatin1Char('-') + userScopeSuffix();

    std::unique_ptr<QLockFile> acquiredLock;
    bool lockHeldByOther = false;
    qint64 primaryPid = 0;
    for (const QString &dir : lockCandidateDirectories()) {
        if (!QDir().mkpath(dir)) {
            continue;
        }
        auto candidate = std::make_unique<QLockFile>(
            QDir(dir).filePath(m_serverName + QStringLiteral(".lock")));
        // 异常退出遗留的锁文件由 QLockFile 根据 PID 与进程名自动识别并清理。
        if (candidate->tryLock(0)) {
            acquiredLock = std::move(candidate);
            break;
        }
        if (candidate->error() == QLockFile::LockFailedError) {
            lockHeldByOther = true;
            candidate->getLockInfo(&primaryPid, nullptr, nullptr);
            break;
        }
        // PermissionError/UnknownError：换下一个目录重试。
    }

    if (!acquiredLock) {
        if (lockHeldByOther) {
            allowPrimaryToTakeForeground(primaryPid);
            // 主实例刚启动时可能尚未完成本地套接字监听，短暂重试。
            for (int attempt = 0; attempt < kStartupRetryCount; ++attempt) {
                if (notifyPrimaryInstance(m_serverName)) {
                    qInfo() << "SingleInstance: existing instance notified; exiting";
                    return SingleInstance::Result::Secondary;
                }
                QThread::msleep(kStartupRetryIntervalMs);
            }
            // 锁仍被存活的主实例持有；即使暂时联系不上，也不能再启动第二个界面实例。
            qWarning() << "SingleInstance: lock is held but primary instance is unreachable;"
                       << "refusing to start a second instance";
            return SingleInstance::Result::Secondary;
        }
        qWarning() << "SingleInstance: unable to acquire lock file; continuing without guard";
        return SingleInstance::Result::Failed;
    }

    m_lock = std::move(acquiredLock);
    m_primary = true;

    // 已持有锁，说明同名套接字即使存在也只可能来自异常退出的旧进程，先清理再监听。
    QLocalServer::removeServer(m_serverName);
    m_server = new QLocalServer(this);
#if !defined(Q_OS_WIN)
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
#endif
    connect(m_server, &QLocalServer::newConnection, this,
            [this] { handleNewConnection(); });
    if (!m_server->listen(m_serverName)) {
        qWarning() << "SingleInstance: unable to listen on local socket" << m_serverName
                   << m_server->errorString();
        delete m_server;
        m_server = nullptr;
    }
    return SingleInstance::Result::Primary;
}

void SingleInstanceGuard::setActivationHandler(std::function<void()> handler)
{
    m_activationHandler = std::move(handler);
    if (m_activationPending && m_activationHandler) {
        m_activationPending = false;
        auto pendingHandler = m_activationHandler;
        QTimer::singleShot(0, this, [pendingHandler] { pendingHandler(); });
    }
}

void SingleInstanceGuard::handleNewConnection()
{
    while (m_server && m_server->hasPendingConnections()) {
        QLocalSocket *socket = m_server->nextPendingConnection();
        if (!socket) {
            break;
        }
        auto buffer = QSharedPointer<QByteArray>::create();
        auto process = [this, socket, buffer] {
            buffer->append(socket->readAll());
            if (buffer->contains("activate")) {
                buffer->clear();
                dispatchActivation();
                static const QByteArray kAck("ok\n");
                socket->write(kAck);
                socket->flush();
                socket->disconnectFromServer();
            } else if (buffer->size() > 1024) {
                buffer->clear();
                socket->disconnectFromServer();
            }
        };
        connect(socket, &QLocalSocket::readyRead, this, process);
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        if (socket->bytesAvailable() > 0) {
            process();
        }
    }
}

void SingleInstanceGuard::dispatchActivation()
{
    if (m_activationHandler) {
        m_activationHandler();
        return;
    }
    // 主窗口尚未创建完成：等回调设置后再补发一次，由启动流程继续显示窗口。
    m_activationPending = true;
}
