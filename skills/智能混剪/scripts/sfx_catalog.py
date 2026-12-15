"""智能混剪内置音效目录（对应 MixcutSfxCatalog.cpp）。

目录只保存资源 ID、展示名与语义用途；音频地址与时长由素材服务返回。
"""

from __future__ import annotations

from typing import Any, Dict, List

SFX_CATALOG = [
    ("2123770113113985024", "读评论提示音", "朗读评论、切换话题时的提示"),
    ("2123770111855693824", "诡异的滴水声", "悬疑、氛围感叙述"),
    ("2123770110643539968", "讲卖点", "引出产品卖点、核心优势"),
    ("2123770109427191808", "综艺卡通biu", "趣味强调、轻快转场"),
    ("2123770108227620864", "服装分类别场景金币声", "分类切换、商品展示、奖励提示"),
    ("2123770106927386624", "抓特写场景弹簧声", "镜头拉近、细节特写"),
    ("2123770105622958080", "悬疑咚声", "画面感、环境与情绪氛围"),
    ("2123770104381444096", "开篇提示水滴声", "视频开头引入主题、章节起始"),
    ("2123770103022489600", "字幕音效-嘭", "重点强调：卖点、数字、结论"),
    ("2123770101801947136", "呼转场音效", "转场、节奏切换"),
    ("2123770100271026176", "划重点拳击声", "强调关键信息、划重点"),
    ("2123770098878517248", "写字幕场景打字声", "字幕逐字出现、文字节奏"),
    ("2123770097435676672", "一滴水滴声", "日常叙述、轻氛围过渡"),
]


def resolve_sfx(assets: List[Dict[str, Any]]) -> List[Dict[str, Any]]:
    """按 resourceId 匹配素材服务返回的音效，忽略服务端缺货的条目。"""
    by_resource_id = {
        str(asset.get("resourceId", "")): asset for asset in assets
    }
    result: List[Dict[str, Any]] = []
    for resource_id, name, usage_hint in SFX_CATALOG:
        asset = by_resource_id.get(resource_id)
        if not asset:
            continue
        result.append({
            "resourceId": resource_id,
            "name": str(asset.get("name") or name),
            "url": str(asset.get("url", "")),
            "durationMs": int(asset.get("durationMs", 0) or 0),
            "usageHint": usage_hint,
        })
    return result
