#pragma once

// 测试进程的 Qt 应用身份隔离：并行执行多轮/多个测试套件时，通过
// LIVEMIX_TEST_NAMESPACE 为每个 worker 分配独立的 QStandardPaths 目录
// （device_id / pending_reports / crash_reports / updates / previews 等），
// 避免并发运行互相清理或覆盖。未设置时保持默认的 LiveMixTests/LiveMixClientTests。

#include <QString>
#include <QtGlobal>

inline QString livemixTestOrg()
{
    const QString ns = qEnvironmentVariable("LIVEMIX_TEST_NAMESPACE").trimmed();
    return ns.isEmpty() ? QStringLiteral("LiveMixTests")
                        : QStringLiteral("LiveMixTests_%1").arg(ns);
}

inline QString livemixTestApp()
{
    const QString ns = qEnvironmentVariable("LIVEMIX_TEST_NAMESPACE").trimmed();
    return ns.isEmpty() ? QStringLiteral("LiveMixClientTests")
                        : QStringLiteral("LiveMixClientTests_%1").arg(ns);
}
