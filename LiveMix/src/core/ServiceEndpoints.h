#pragma once

#include <QString>
#include <QUrl>

// 文件作用：集中定义编译期内置的服务地址（剪映小助手）。
// 与 ServiceConfig 不同，这里的地址不写入 config.json，设置页也不提供修改入口。
// 豆包 ASR 与 LLM 共用设置页配置的网关地址 https://api.jcaigc.cn/v1。
namespace ServiceEndpoints {

// CapCut Mate (剪映小助手) is a built-in service with a fixed address.
// API docs: https://docs.jcaigc.cn/capcut-mate/
QString capCutMateBaseUrl();

// Every CapCut Mate REST endpoint is served under this prefix, e.g.
// https://capcut-mate.jcaigc.cn/openapi/capcut-mate/v1/create_draft
QString capCutMateApiPrefix();

// Builds the full URL for a CapCut Mate endpoint, e.g. capCutMateUrl("create_draft").
QUrl capCutMateUrl(const QString &endpoint);

// 素材服务 OpenAPI 的固定路径前缀；主机地址与凭证内置在 AssetsClient 中。
QString assetsApiPrefix();

// 后台站点基地址（客户端版本查询、心跳、问题上报与升级）。
// 默认 https://gogoshine.com，可用环境变量 LIVEMIX_BACKEND_URL 覆盖便于本地联调。
QString gogoshineBaseUrl();

// 拼接后台客户端接口完整地址，例如 backendApiUrl("/openapi/webui/v1/clients/heartbeat")。
QUrl backendApiUrl(const QString &path);

} // namespace ServiceEndpoints
