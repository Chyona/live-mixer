#pragma once

#include <QString>

// 文件作用：进程级崩溃兜底。
// 在段错误 / abort / 未捕获异常 / QtFatalMsg 时把最小崩溃信息写入
// crash_reports 目录（不依赖事件循环与网络），下次启动由 TelemetryService
// 扫描并转换成正式上报。所有处理器都尽量只使用低层文件 API，避免在崩溃
// 上下文中再次触发 Qt/QString 分配导致二次崩溃。
namespace CrashHandler {

// 安装信号/异常/terminate/qFatal 处理器；须在 Logger::install 之后调用一次。
void install();

// 崩溃记录目录；空表示尚未安装。目录会在 install() 时创建。
QString crashDirectory();

// qFatal 钩子实现：写入一条 fatal 崩溃记录（含近期日志）。
void handleFatal(const QString &message);

} // namespace CrashHandler
