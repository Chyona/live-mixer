#pragma once

#include <QString>

// 剪映草稿根目录（com.lveditor.draft）的探测与校验。
//
// 规则参考 capcut-mate desktop-client 的 draftPathDetect.js：
// - macOS：~/Movies/JianyingPro/User Data/Projects/com.lveditor.draft
// - Windows：%USERPROFILE%\AppData\Local\JianyingPro\User Data\Projects\com.lveditor.draft，
//   并扫描系统盘 Users 下的其它账户目录；
// - 目录下存在 root_meta_info.json 或 .recycle_bin 才视为剪映草稿根目录。
//
// 探测失败时返回空字符串，由调用方在导出草稿时引导用户手动配置。
namespace DraftDirectory {

// 当前平台的剪映默认草稿根目录（仅用于界面提示，不保证存在）。
QString defaultDraftRootHint();

// 目录是否具备剪映草稿根目录的结构特征（不检查读写权限）。
bool hasJianyingDraftMarkers(const QString &dir);

// 目录可读写且具备剪映草稿根目录特征。
bool isConfirmedJianyingDraftRoot(const QString &dir);

// 按平台自动探测剪映草稿根目录；找不到返回空字符串。
QString detectJianyingDraftRoot();

// 从用户选择的目录解析出真正的剪映草稿根目录。
// 支持用户选中草稿根目录本身、它的上级目录（最多向下匹配常见层级），
// 或草稿根目录内部的某个子目录（最多向上查找 4 层）。无法识别返回空。
QString resolveJianyingDraftRoot(const QString &selectedDir);

} // namespace DraftDirectory
