#pragma once

// 文件作用：LiveClipService 的生产执行器：在独立 QThread 中运行流水线。

#include "ClipTaskRunner.h"
#include "LiveClipService.h"

class QThread;

class LiveClipWorkerRunner : public ClipTaskRunner
{
    Q_OBJECT

public:
    explicit LiveClipWorkerRunner(const LiveClipRequest &request,
                                  QObject *parent = nullptr);
    ~LiveClipWorkerRunner() override;

    void start() override;
    void cancel() override;

private:
    LiveClipRequest m_request;
    QThread *m_thread = nullptr;
    LiveClipService *m_service = nullptr;
};
