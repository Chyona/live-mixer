#include "LiveClipWorkerRunner.h"

#include <QDebug>
#include <QThread>

LiveClipWorkerRunner::LiveClipWorkerRunner(const LiveClipRequest &request,
                                           QObject *parent)
    : ClipTaskRunner(parent)
    , m_request(request)
{
    if (!m_request.abort) {
        m_request.abort = std::make_shared<std::atomic<bool>>(false);
    }
}

LiveClipWorkerRunner::~LiveClipWorkerRunner()
{
    if (!m_thread) {
        return;
    }
    if (m_thread->isRunning()) {
        m_request.abort->store(true);
        m_thread->requestInterruption();
        m_thread->quit();
        if (!m_thread->wait(1500)) {
            qWarning() << "Clip task worker still running at exit; detaching";
            // 线程仍在执行网络请求 / ffmpeg 时不能强行删除，随进程退出回收。
            m_thread->setParent(nullptr);
            m_thread = nullptr;
            m_service = nullptr;
            return;
        }
    }
    delete m_service;
    m_service = nullptr;
    delete m_thread;
    m_thread = nullptr;
}

void LiveClipWorkerRunner::start()
{
    if (m_thread) {
        return;
    }
    m_thread = new QThread;
    m_service = new LiveClipService(m_request);
    m_service->moveToThread(m_thread);

    connect(m_thread, &QThread::started, m_service, &LiveClipService::run);
    connect(m_service, &LiveClipService::progress, this,
            &ClipTaskRunner::progress);
    connect(m_service, &LiveClipService::pipelineEvent, this,
            &ClipTaskRunner::pipelineEvent);
    connect(m_service, &LiveClipService::draftCreated, this,
            &ClipTaskRunner::draftCreated);
    connect(m_service, &LiveClipService::finished, this,
            [this](bool success, const QString &message) {
                // 先把结果交给管理器落库/更新界面，再退出工作线程事件循环。
                emit finished(success, message);
                if (m_thread) {
                    m_thread->quit();
                }
            });
    connect(m_thread, &QThread::finished, this, [this] {
        if (m_service) {
            delete m_service;
            m_service = nullptr;
        }
        if (m_thread) {
            m_thread->deleteLater();
            m_thread = nullptr;
        }
        emit stopped();
    });
    m_thread->start();
}

void LiveClipWorkerRunner::cancel()
{
    m_request.abort->store(true);
    if (m_thread) {
        m_thread->requestInterruption();
    }
}
