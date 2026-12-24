#pragma once

// 文件作用：大模型网关（https://docs.jcaigc.cn/llm/）支持的模型清单。
// 一键成片弹窗的模型下拉列表与 LlmClient 的 model 字段共用这份目录：
// 界面选择「自动」时传空字符串，由 resolve() 落回当前默认模型，保持已有行为不变。

#include <QString>
#include <QVector>

namespace LlmModels {

struct ModelInfo
{
    QString id;          // 请求体 model 字段的取值，网关按它精确匹配价目表
    QString name;        // 界面展示名称；与 id 不同时（如 DeepSeek 官方型号）单独给出
    QString provider;    // 上游厂商，用于下拉列表分组
    QString summary;     // 一句话特点（来自文档说明）
    QString priceInput;  // 输入单价（元/百万 token），仅用于展示与搜索
    QString priceOutput; // 输出单价（元/百万 token）
    QString priceDetail; // 悬停提示里的完整计价说明
};

// 按文档顺序返回网关收录的全部模型（同厂商连续排列）。
// 清单整理自 https://docs.jcaigc.cn/llm/ ，实际可用模型与价格以控制台为准。
QVector<ModelInfo> supported();

// 按 id 查找；找不到返回 nullptr。
const ModelInfo *find(const QString &id);

// 当前默认模型：未选择具体模型（「自动」）时使用，与历史实现一致。
QString defaultModelId();

// 解析界面选择：空字符串 = 自动 → 默认模型；否则原样使用所选模型 ID。
QString resolve(const QString &selectedId);

// 搜索用文本：模型 ID、名称、厂商、特点、价格与常见别名（如「通义」「豆包」）。
QString searchText(const ModelInfo &model);

} // namespace LlmModels
