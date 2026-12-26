#pragma once

// 文件作用：单实例保护。保证同一用户下只运行一个 LiveMix Studio 主进程；
// 重复启动时通知已有实例把主窗口带到前台，而不是再开一个进程。

#include <QObject>
#include <QString>

#include <functional>
#include <memory>

class QLockFile;
class QLocalServer;

namespace SingleInstance {

enum class Result {
    Primary,   // 当前进程已获得单实例锁，可以继续启动界面
    Secondary, // 已有主实例在运行且已收到激活请求，当前进程应直接退出
    Failed,    // 单实例机制不可用（锁文件/套接字异常），降级为正常启动
};

} // namespace SingleInstance

class SingleInstanceGuard : public QObject
{
public:
    explicit SingleInstanceGuard(QObject *parent = nullptr);
    ~SingleInstanceGuard() override;

    // key 用于区分实例分组（例如正式版与开发构建）：同一 key 只允许一个主实例。
    SingleInstance::Result acquire(const QString &key);

    // 主实例收到其他启动进程的激活请求时回调（界面线程）。
    // 若请求在回调设置前到达，会在设置回调后异步补发一次。
    void setActivationHandler(std::function<void()> handler);

    bool isPrimary() const { return m_primary; }

private:
    void handleNewConnection();
    void dispatchActivation();

    std::unique_ptr<QLockFile> m_lock;
    QLocalServer *m_server = nullptr;
    QString m_serverName;
    std::function<void()> m_activationHandler;
    bool m_activationPending = false;
    bool m_primary = false;
};
