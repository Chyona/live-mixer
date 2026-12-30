#include "BackendConnectivity.h"

#include "../core/ServiceEndpoints.h"

#include <QCoreApplication>
#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkInformation>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QVariant>

namespace {

// 离线状态下的探测间隔：仅用于确认服务器恢复，不做任何业务请求。
constexpr int kProbeIntervalMs = 30 * 1000;
constexpr int kProbeTimeoutMs = 8 * 1000;

} // namespace

BackendConnectivity &BackendConnectivity::instance()
{
    static BackendConnectivity *connectivity = new BackendConnectivity();
    return *connectivity;
}

BackendConnectivity::BackendConnectivity(QObject *parent)
    : QObject(parent)
{
    m_network = new QNetworkAccessManager(this);
    m_probeTimer = new QTimer(this);
    m_probeTimer->setSingleShot(true);
    m_probeTimer->setInterval(kProbeIntervalMs);
    connect(m_probeTimer, &QTimer::timeout, this, [this] { probeNow(); });
}

bool BackendConnectivity::isUnreachableReply(const QNetworkReply *reply)
{
    if (!reply) {
        return true;
    }
    const QVariant statusAttr = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    if (statusAttr.isValid()) {
        const int status = statusAttr.toInt();
        if (status > 0) {
            // 服务器已给出 HTTP 响应：4xx 说明可达，5xx 视为服务不可用。
            return status >= 500;
        }
    }
    return reply->error() != QNetworkReply::NoError;
}

void BackendConnectivity::start()
{
    if (m_started) {
        return;
    }
    m_started = true;

    if (QNetworkInformation::loadBackendByFeatures(QNetworkInformation::Feature::Reachability)) {
        m_networkInfo = QNetworkInformation::instance();
        if (m_networkInfo) {
            connect(m_networkInfo, &QNetworkInformation::reachabilityChanged, this,
                    [this](QNetworkInformation::Reachability) { onReachabilityChanged(); });
        }
    }

    if (localNetworkUnavailable()) {
        // 本地网络已断开：不发送任何探测请求，等待系统报告网络恢复。
        setState(State::Offline);
        return;
    }
    probeNow();
}

bool BackendConnectivity::localNetworkUnavailable() const
{
    if (!m_networkInfo) {
        return false;
    }
    const QNetworkInformation::Reachability reachability = m_networkInfo->reachability();
    return reachability == QNetworkInformation::Reachability::Disconnected
        || reachability == QNetworkInformation::Reachability::Local;
}

void BackendConnectivity::onReachabilityChanged()
{
    if (localNetworkUnavailable()) {
        if (m_probeTimer) {
            m_probeTimer->stop();
        }
        cancelProbe();
        setState(State::Offline);
        return;
    }
    // 本地网络恢复：立即探测后端是否可用。
    if (m_probeTimer) {
        m_probeTimer->stop();
    }
    if (m_state != State::Online) {
        probeNow();
    }
}

void BackendConnectivity::setState(State state)
{
    if (m_state == state) {
        return;
    }
    const State previous = m_state;
    m_state = state;

    if (state == State::Online) {
        if (m_probeTimer) {
            m_probeTimer->stop();
        }
        cancelProbe();
    } else if (state == State::Offline) {
        scheduleProbe();
    }

    qDebug() << "Backend connectivity state changed:" << (previous == State::Online ? "online" : "not-online")
             << "->" << (state == State::Online ? "online" : "offline");

    emit stateChanged(state);
    if (state == State::Online) {
        emit wentOnline();
    } else if (state == State::Offline) {
        emit wentOffline();
    }
}

void BackendConnectivity::reportReachable()
{
    setState(State::Online);
}

void BackendConnectivity::reportUnreachable()
{
    setState(State::Offline);
}

void BackendConnectivity::scheduleProbe()
{
    if (!m_started || !m_probeTimer || m_probeTimer->isActive()) {
        return;
    }
    if (localNetworkUnavailable()) {
        return;
    }
    m_probeTimer->start(kProbeIntervalMs);
}

void BackendConnectivity::cancelProbe()
{
    if (!m_probeReply) {
        return;
    }
    QNetworkReply *reply = m_probeReply;
    m_probeReply = nullptr;
    reply->abort();
}

void BackendConnectivity::probeNow()
{
    if (!m_started || m_state == State::Online || m_probeReply) {
        return;
    }
    if (localNetworkUnavailable()) {
        setState(State::Offline);
        return;
    }

    QNetworkRequest request(ServiceEndpoints::backendApiUrl(
        QStringLiteral("/openapi/webui/v1/client-versions/latest")));
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiveMixStudio/%1")
                          .arg(QCoreApplication::applicationVersion()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(kProbeTimeoutMs);

    QNetworkReply *reply = m_network->get(request);
    m_probeReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_probeReply != reply) {
            reply->deleteLater();
            return;
        }
        m_probeReply = nullptr;
        handleProbeReply(reply);
        reply->deleteLater();
    });
}

void BackendConnectivity::handleProbeReply(QNetworkReply *reply)
{
    if (!isUnreachableReply(reply)) {
        reportReachable();
        return;
    }
    qDebug() << "Backend connectivity probe failed:" << reply->errorString();
    setState(State::Offline);
}
