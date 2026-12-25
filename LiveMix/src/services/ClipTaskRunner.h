#pragma once

// 文件作用：单个一键成片任务的执行器抽象。
// ClipTaskManager 只依赖此接口，生产实现由 LiveClipWorkerRunner 提供，
// 单元测试可注入可控的假执行器验证队列、并发与任务状态流转。

#include "../data/PipelineTypes.h"

#include <QObject>
#include <QString>

class ClipTaskRunner : public QObject
{
    Q_OBJECT

public:
    explicit ClipTaskRunner(QObject *parent = nullptr)
        : QObject(parent)
    {
    }
    ~ClipTaskRunner() override = default;

    // 开始执行；执行器自己负责创建线程并把结果通过信号发回。
    virtual void start() = 0;
    // 请求取消运行中的任务；执行器应尽快以 finished(false, "已取消") 结束。
    virtual void cancel() {}

signals:
    void progress(int step, const QString &message, int percent);
    void pipelineEvent(const PipelineUi::Event &event);
    void draftCreated(qint64 draftRowId);
    void finished(bool success, const QString &message);
    // 执行器内部线程与资源已释放，可以安全删除执行器对象。
    void stopped();
};
