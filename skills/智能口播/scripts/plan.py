"""统一剪辑计划 Edit Plan / Timeline JSON 的序列化。

字段名与 LiveMix/src/oral/OralTypes.cpp 的 toJson / timelineJson 完全一致，
方便与客户端共用缓存、排查结果或交给其它工具消费。
"""

from __future__ import annotations

import os
from typing import Any, Dict, List, Optional

import util


def build_analysis_cache(plan: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "version": 1,
        "speech": plan.get("speech") or {},
        "semantics": plan.get("semantics") or {},
        "materials": plan.get("materials") or [],
    }


def load_analysis_cache(cache_path: str) -> Optional[Dict[str, Any]]:
    """读取分析缓存；关键帧文件缺失或内容不完整时视为缓存失效。"""
    root = util.read_json(cache_path)
    if not isinstance(root, dict) or not root:
        return None
    speech = root.get("speech") if isinstance(root.get("speech"), dict) else {}
    semantics = root.get("semantics") if isinstance(root.get("semantics"), dict) else {}
    materials = root.get("materials") if isinstance(root.get("materials"), list) else []
    utterances = speech.get("utterances")
    # 相关素材是可选项：缓存可以只有 ASR / 语义结果。
    if not isinstance(utterances, list) or not utterances:
        return None
    for material in materials:
        if not isinstance(material, dict):
            return None
        keyframe_path = str(material.get("keyframePath", ""))
        if keyframe_path and not os.path.isfile(keyframe_path):
            return None
    return {
        "speech": speech,
        "semantics": semantics,
        "materials": [material for material in materials if isinstance(material, dict)],
    }


def timeline_json(plan: Dict[str, Any]) -> Dict[str, Any]:
    video_tracks: List[Dict[str, Any]] = []
    audio_tracks: List[Dict[str, Any]] = []
    text_tracks: List[Dict[str, Any]] = []
    duration_ms = int(plan.get("durationMs", 0))

    video_tracks.append({
        "track": "V1",
        "type": "source",
        "startMs": 0,
        "endMs": duration_ms,
        "path": plan.get("sourcePath", ""),
    })

    shots = (plan.get("shots") or {}).get("shots") or []
    for shot in shots:
        material_kind = str(shot.get("materialKind", "image"))
        video_tracks.append({
            "track": "V2" if material_kind == "video" else "V3",
            "type": "video" if material_kind == "video" else "image",
            "startMs": int(shot.get("startMs", 0)),
            "endMs": int(shot.get("endMs", 0)),
            "materialId": shot.get("materialId", ""),
            "sourceInMs": int(shot.get("sourceInMs", 0)),
            "shotType": shot.get("shotType", "cutaway"),
            "transition": shot.get("transition", ""),
        })

    cover = plan.get("cover") or {}
    cover_path = cover.get("uploadedUrl") or cover.get("localPath") or ""
    if cover_path:
        video_tracks.append({
            "track": "V4",
            "type": "cover",
            "startMs": int(cover.get("startMs", 0)),
            "endMs": int(cover.get("endMs", 0)),
            "path": cover_path,
        })

    audio = plan.get("audio") or {}
    bgm = audio.get("bgm") or {}
    if audio.get("bgmEnabled") and bgm.get("url"):
        audio_tracks.append({
            "track": "A1",
            "type": "bgm",
            "startMs": int(bgm.get("startMs", 0)),
            "endMs": int(bgm.get("endMs", 0)),
            "name": bgm.get("name", ""),
            "volume": float(bgm.get("volume", 0.12)),
        })
    if audio.get("sfxEnabled"):
        for cue in audio.get("sfx") or []:
            audio_tracks.append({
                "track": "A2",
                "type": "sfx",
                "startMs": int(cue.get("startMs", 0)),
                "endMs": int(cue.get("endMs", 0)),
                "name": cue.get("name", ""),
                "volume": float(cue.get("volume", 0.1)),
            })

    subtitles = plan.get("subtitles") or {}
    if subtitles.get("titleFx") and subtitles.get("titleText"):
        text_tracks.append({
            "track": "T1",
            "type": "title",
            "startMs": int(subtitles.get("titleStartMs", 0)),
            "endMs": int(subtitles.get("titleEndMs", 0)),
            "text": subtitles.get("titleText", ""),
        })
    for cue in subtitles.get("cues") or []:
        text_tracks.append({
            "track": "T2",
            "type": "caption",
            "startMs": int(cue.get("startMs", 0)),
            "endMs": int(cue.get("endMs", 0)),
            "text": cue.get("text", ""),
            "keywords": list(cue.get("keywords") or []),
        })

    return {
        "video": video_tracks,
        "audio": audio_tracks,
        "text": text_tracks,
    }


def edit_plan_json(plan: Dict[str, Any]) -> Dict[str, Any]:
    source: Dict[str, Any] = {"path": plan.get("sourcePath", "")}
    if plan.get("originalSourcePath"):
        source["originalPath"] = plan.get("originalSourcePath")
    source.update({
        "name": plan.get("sourceName", ""),
        "width": int(plan.get("sourceWidth", 0)),
        "height": int(plan.get("sourceHeight", 0)),
        "sizeBytes": int(plan.get("sourceSizeBytes", 0)),
    })
    root: Dict[str, Any] = {
        "version": int(plan.get("version", 1)),
        "kind": "livemix.oral.edit_plan",
        "templateId": plan.get("templateId", "clean"),
        "createdAt": plan.get("createdAt", ""),
        "canvas": plan.get("canvas") or {},
        "durationMs": int(plan.get("durationMs", 0)),
        "outputBoth": bool(plan.get("outputBoth", False)),
        "source": source,
        "speech": plan.get("speech") or {},
        "semantics": plan.get("semantics") or {},
        "materials": plan.get("materials") or [],
        "shotPlan": plan.get("shots") or {},
        "subtitles": plan.get("subtitles") or {},
        "audio": plan.get("audio") or {},
        "cover": plan.get("cover") or {},
        "timeline": timeline_json(plan),
    }
    return root
