#pragma once

// 文件作用：跨一键成片任务的全局并发预算。
// 单个任务内部的 ASR 分片 / LLM 选片 / 草稿生成仍保留本地并发上限；
// 多个任务并行时通过共享预算限制全进程同时在途的请求与 ffmpeg 数量，
// 避免并发数随任务数相乘导致接口限流或资源争抢。

#include <QMutex>

class ClipConcurrencyBudget
{
public:
    enum Kind {
        AsrChunk = 0,
        LlmSelection = 1,
        DraftBuild = 2,
        KindCount = 3,
    };

    ClipConcurrencyBudget();

    // 尝试占用一个名额；达到全局上限时返回 false，调用方应稍后重试。
    bool tryAcquire(Kind kind);
    // 当前是否还有可用名额（不占用）。
    bool hasCapacity(Kind kind) const;
    // 归还名额；调用方必须与成功 acquire 一一对应。
    void release(Kind kind);
    int active(Kind kind) const;
    int limit(Kind kind) const;

private:
    mutable QMutex m_mutex;
    int m_limits[KindCount];
    int m_active[KindCount];
};
