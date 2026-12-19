#pragma once

#include <QString>

class ConfigStore;

// 文件作用：客户端心跳与问题上报。
// 心跳用于后台统计在线/离线客户端；问题上报在任务失败或升级失败时自动提交，
// 失败内容写入本地队列，下次启动时重试。用户可在设置中关闭自动上报。
namespace Telemetry {

// 在界面主线程调用一次，传入应用生命周期内的配置对象。
void start(ConfigStore *configStore);
void stop();

// 上报流水线任务失败（module: liveclip / mixcut / digital / oral）。
void reportTaskFailure(const QString &module, const QString &message,
                       const QString &taskId = QString(),
                       const QString &step = QString());

// 上报自动更新失败。
void reportUpdateFailure(const QString &message, const QString &detail = QString());

// 用户主动提交的反馈，不受自动上报开关限制。
void reportManual(const QString &message, const QString &detail = QString());

} // namespace Telemetry
