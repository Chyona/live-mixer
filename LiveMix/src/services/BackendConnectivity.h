#pragma once

#include <QObject>
#include <QPointer>

class QNetworkAccessManager;
class QNetworkInformation;
class QNetworkReply;
class QTimer;

// 文件作用：后端服务连通性管理，作为心跳、上报补发、自动升级检查的统一开关。
// 探明离线或服务端不可用后进入 Offline 状态：不发送心跳、不补发上报、
// 不自动检查更新；仅保留低频探测确认恢复，恢复后再通知各服务继续工作。
class BackendConnectivity : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Unknown,
        Online,
        Offline,
    };
    Q_ENUM(State)

    static BackendConnectivity &instance();

    // 首次调用时启动连通性探测；重复调用无副作用。
    void start();
    State state() const { return m_state; }
    bool isOnline() const { return m_state == State::Online; }
    bool isOffline() const { return m_state == State::Offline; }

    // 任意后端请求确认服务器可达时调用。
    void reportReachable();
    // 后端请求因网络错误或服务端 5xx 失败时调用，切换为离线。
    void reportUnreachable();

    // 判断一次后端请求是否说明服务端不可达：无 HTTP 响应（连接失败/超时等）或 5xx。
    // 收到 4xx 等 HTTP 响应说明服务器本身可达。
    static bool isUnreachableReply(const QNetworkReply *reply);

signals:
    void stateChanged(BackendConnectivity::State state);
    void wentOnline();
    void wentOffline();

private:
    explicit BackendConnectivity(QObject *parent = nullptr);

    void setState(State state);
    void probeNow();
    void scheduleProbe();
    void cancelProbe();
    void handleProbeReply(QNetworkReply *reply);
    bool localNetworkUnavailable() const;
    void onReachabilityChanged();

    State m_state = State::Unknown;
    bool m_started = false;
    QNetworkAccessManager *m_network = nullptr;
    QTimer *m_probeTimer = nullptr;
    QPointer<QNetworkReply> m_probeReply;
    QNetworkInformation *m_networkInfo = nullptr;
};
