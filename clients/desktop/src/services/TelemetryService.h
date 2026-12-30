#pragma once

#include <QString>

class ConfigStore;
struct AppConfig;

// 文件作用：客户端心跳与问题上报。
// 心跳用于后台统计在线/离线客户端；问题上报在任务失败、运行期错误、
// 功能降级、崩溃重启与升级失败时自动提交，失败内容写入本地队列，下次启动
// 时重试。用户可在设置中关闭自动上报（手动反馈不受限制）。
//
// 所有 report* 接口都可以从任意线程调用：请求会在调用线程内同步完成脱敏、
// 压缩与原子落盘（保证进程退出也不丢），再异步投递到主线程发送；不会阻塞
// 界面或成片流水线，也不会因为上报失败影响业务逻辑。
namespace Telemetry {

// 在主线程调用：启动心跳/上报网络服务并传入配置对象。可重复调用，
// 重复调用只刷新配置快照（用于设置页关闭自动上报或更换 API Key）。
void start(ConfigStore *configStore);
void stop();

// 刷新配置快照（errorReporting 开关、API Key、网关地址）。线程安全。
void updateConfig(const AppConfig &config);

// 上报流水线任务失败（module: liveclip / mixcut / digital / oral）。
// taskId/step/detail 会作为结构化字段与 [report detail] 一并提交；
// cancelled=true 表示用户主动取消，不上报。
void reportTaskFailure(const QString &module, const QString &message,
                       const QString &taskId = QString(),
                       const QString &step = QString(),
                       const QString &detail = QString(),
                       bool cancelled = false);

// 上报非流水线的运行期错误（录制、导入、导出、草稿下载、AI 写稿、
// 音色克隆、设置、播放、持久化等模块）。
void reportRuntimeError(const QString &module, const QString &message,
                        const QString &detail = QString(),
                        const QString &taskId = QString(),
                        const QString &step = QString(),
                        bool cancelled = false);

// 上报功能降级（失败被兜底吞掉、成片继续但结果受影响）。
void reportDegraded(const QString &module, const QString &message,
                    const QString &detail = QString(),
                    const QString &taskId = QString(),
                    const QString &step = QString());

// 上报自动更新失败。
void reportUpdateFailure(const QString &message, const QString &detail = QString());

// 用户主动提交的反馈，不受自动上报开关限制。
void reportManual(const QString &message, const QString &detail = QString());

} // namespace Telemetry
