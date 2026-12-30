#pragma once

// 文件作用：一键成片任务的成片数量规则（纯逻辑，界面与工作线程共用）。

#include <QtGlobal>

// 成片数量规则：每条成片至少使用 5 分钟素材，避免切得过碎导致内容重复；
// 最多使用 60 分钟素材，避免条数过少浪费素材。
// 允许条数 = [ceil(素材总时长 / 60 分钟), floor(素材总时长 / 5 分钟)]；
// 默认条数按每 30 分钟素材生成 1 条成片。
constexpr qint64 kMinClipMaterialMs = 5LL * 60 * 1000;
constexpr qint64 kMaxClipMaterialMs = 60LL * 60 * 1000;
constexpr qint64 kDefaultClipMaterialMs = 30LL * 60 * 1000;

int minClipCountForDuration(qint64 durationMs);
int maxClipCountForDuration(qint64 durationMs);
int defaultClipCountForDuration(qint64 durationMs);

// 单个任务内部的并发上限；跨任务并行时还会受 ClipConcurrencyBudget 全局约束。
constexpr int kMaxConcurrentAsrChunks = 5;
constexpr int kMaxConcurrentLlmSelections = 3;
constexpr int kMaxConcurrentDraftBuilds = 3;
