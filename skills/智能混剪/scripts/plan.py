"""Edit Plan / Timeline JSON：智能混剪的统一剪辑计划。

对应 LiveMix/src/mixcut/MixcutTypes.cpp：
- 完整计划包含语义、素材镜头、主画面、画中画、字幕、音频、特效与滤镜；
- 精简 Timeline 只保留轨道与时间信息，便于其它工具消费；
- 时间统一使用毫秒，提交剪映小助手时再换算成微秒。
"""

from __future__ import annotations

import os
from typing import Any, Dict, List

import studio
import util


def canvas_json(canvas: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "width": int(canvas.get("width", 1080)),
        "height": int(canvas.get("height", 1920)),
        "ratio": str(canvas.get("ratio", "9:16")),
        "fps": int(canvas.get("fps", 30)),
    }


def word_json(word: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "text": str(word.get("text", "")),
        "startMs": int(word.get("startMs", 0) or 0),
        "endMs": int(word.get("endMs", 0) or 0),
    }


def utterance_json(utterance: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "text": str(utterance.get("text", "")),
        "speaker": str(utterance.get("speaker", "")),
        "startMs": int(utterance.get("startMs", 0) or 0),
        "endMs": int(utterance.get("endMs", 0) or 0),
        "confidence": float(utterance.get("confidence", -1.0)),
        "words": [word_json(word) for word in utterance.get("words") or []],
    }


def speech_json(speech: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "text": str(speech.get("text", "")),
        "language": str(speech.get("language", "zh") or "zh"),
        "durationMs": int(speech.get("durationMs", 0) or 0),
        "charCount": int(speech.get("charCount", 0) or 0),
        "speakers": [
            str(value) for value in speech.get("speakers") or []
        ],
        "utterances": [
            utterance_json(utterance)
            for utterance in speech.get("utterances") or []
        ],
    }


def segment_json(segment: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "startMs": int(segment.get("startMs", 0) or 0),
        "endMs": int(segment.get("endMs", 0) or 0),
        "title": str(segment.get("title", "")),
        "summary": str(segment.get("summary", "")),
        "type": str(segment.get("type", "other")),
        "keywords": [str(value) for value in segment.get("keywords") or []],
        "visualHint": str(segment.get("visualHint", "")),
        "emotion": str(segment.get("emotion", "neutral")),
        "narrative": str(segment.get("narrative", "other")),
    }


def emphasis_json(entry: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "startMs": int(entry.get("startMs", 0) or 0),
        "endMs": int(entry.get("endMs", 0) or 0),
        "text": str(entry.get("text", "")),
        "words": [str(value) for value in entry.get("words") or []],
    }


def semantics_json(semantics: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "title": str(semantics.get("title", "")),
        "description": str(semantics.get("description", "")),
        "tags": [str(value) for value in semantics.get("tags") or []],
        "topics": [str(value) for value in semantics.get("topics") or []],
        "keywords": [str(value) for value in semantics.get("keywords") or []],
        "narrative": str(semantics.get("narrative", "")),
        "emotion": str(semantics.get("emotion", "neutral")),
        "segments": [
            segment_json(segment)
            for segment in semantics.get("segments") or []
        ],
        "emphasis": [
            emphasis_json(entry)
            for entry in semantics.get("emphasis") or []
        ],
    }


def visual_json(visual: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "dominantColor1": str(visual.get("dominantColor1", "#000000")),
        "dominantColor2": str(visual.get("dominantColor2", "#000000")),
        "dominantColor3": str(visual.get("dominantColor3", "#000000")),
        "brightness": float(visual.get("brightness", 0.0) or 0.0),
        "saturation": float(visual.get("saturation", 0.0) or 0.0),
        "contrast": float(visual.get("contrast", 0.0) or 0.0),
        "detail": float(visual.get("detail", 0.0) or 0.0),
        "motion": float(visual.get("motion", 0.0) or 0.0),
        "keyframeCount": int(visual.get("keyframeCount", 0) or 0),
    }


def clip_json(clip: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "id": str(clip.get("id", "")),
        "assetId": str(clip.get("assetId", "")),
        "assetName": str(clip.get("assetName", "")),
        "path": str(clip.get("path", "")),
        "kind": str(clip.get("kind", "video")),
        "sourceInMs": int(clip.get("sourceInMs", 0) or 0),
        "sourceOutMs": int(clip.get("sourceOutMs", 0) or 0),
        "durationMs": int(clip.get("durationMs", 0) or 0),
        "width": int(clip.get("width", 0) or 0),
        "height": int(clip.get("height", 0) or 0),
        "description": str(clip.get("description", "")),
        "role": str(clip.get("role", "other")),
        "tags": [str(value) for value in clip.get("tags") or []],
        "bestFor": [str(value) for value in clip.get("bestFor") or []],
        "quality": int(clip.get("quality", 60) or 0),
        "emotion": str(clip.get("emotion", "neutral")),
        "keyframePath": str(clip.get("keyframePath", "")),
        "visual": visual_json(clip.get("visual") or {}),
    }


def asset_json(asset: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "id": str(asset.get("id", "")),
        "name": str(asset.get("name", "")),
        "path": str(asset.get("path", "")),
        "kind": str(asset.get("kind", "video")),
        "width": int(asset.get("width", 0) or 0),
        "height": int(asset.get("height", 0) or 0),
        "durationMs": int(asset.get("durationMs", 0) or 0),
        "sizeBytes": int(asset.get("sizeBytes", 0) or 0),
        "tags": [str(value) for value in asset.get("tags") or []],
        "scenes": [str(value) for value in asset.get("scenes") or []],
        "clips": [clip_json(clip) for clip in asset.get("clips") or []],
    }


def shot_json(shot: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "startMs": int(shot.get("startMs", 0) or 0),
        "endMs": int(shot.get("endMs", 0) or 0),
        "clipId": str(shot.get("clipId", "")),
        "transition": str(shot.get("transition", "")),
        "transitionMs": int(shot.get("transitionMs", 400) or 400),
        "sourceInMs": int(shot.get("sourceInMs", 0) or 0),
        "reason": str(shot.get("reason", "")),
        "position": str(shot.get("position", "top_right")),
    }


def subtitle_cue_json(cue: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "startMs": int(cue.get("startMs", 0) or 0),
        "endMs": int(cue.get("endMs", 0) or 0),
        "text": str(cue.get("text", "")),
        "keywords": [str(value) for value in cue.get("keywords") or []],
        "emphasis": bool(cue.get("emphasis", False)),
        "animation": str(cue.get("animation", "")),
    }


def subtitle_plan_json(subtitles: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "preset": str(subtitles.get("preset", "keyword")),
        "titleFx": bool(subtitles.get("titleFx", True)),
        "titleText": str(subtitles.get("titleText", "")),
        "titleStartMs": int(subtitles.get("titleStartMs", 0) or 0),
        "titleEndMs": int(subtitles.get("titleEndMs", 2600) or 0),
        "cues": [
            subtitle_cue_json(cue) for cue in subtitles.get("cues") or []
        ],
    }


def audio_cue_json(cue: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "kind": str(cue.get("kind", "sfx")),
        "name": str(cue.get("name", "")),
        "url": str(cue.get("url", "")),
        "startMs": int(cue.get("startMs", 0) or 0),
        "endMs": int(cue.get("endMs", 0) or 0),
        "durationMs": int(cue.get("durationMs", 0) or 0),
        "volume": float(cue.get("volume", 0.1)),
        "loop": bool(cue.get("loop", False)),
    }


def audio_plan_json(audio: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "bgmEnabled": bool(audio.get("bgmEnabled", True)),
        "sfxEnabled": bool(audio.get("sfxEnabled", True)),
        "bgm": audio_cue_json(audio.get("bgm") or {}),
        "sfx": [
            audio_cue_json(cue) for cue in audio.get("sfx") or []
        ],
    }


def effect_json(effect: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "title": str(effect.get("title", "")),
        "startMs": int(effect.get("startMs", 0) or 0),
        "endMs": int(effect.get("endMs", 0) or 0),
    }


def filter_json(cue: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "title": str(cue.get("title", "")),
        "startMs": int(cue.get("startMs", 0) or 0),
        "endMs": int(cue.get("endMs", 0) or 0),
        "intensity": float(cue.get("intensity", 35.0)),
    }


def edit_plan_json(plan: Dict[str, Any]) -> Dict[str, Any]:
    return {
        "version": 1,
        "createdAt": str(plan.get("createdAt", "")),
        "canvas": canvas_json(plan.get("canvas") or {}),
        "durationMs": int(plan.get("durationMs", 0) or 0),
        "style": studio.style_index(str(plan.get("style", "planting"))),
        "script": str(plan.get("script", "")),
        "scriptPrompt": str(plan.get("scriptPrompt", "")),
        "voiceId": str(plan.get("voiceId", studio.DEFAULT_VOICE_ID)),
        "ttsPath": str(plan.get("ttsPath", "")),
        "speech": speech_json(plan.get("speech") or {}),
        "semantics": semantics_json(plan.get("semantics") or {}),
        "materials": [
            asset_json(asset) for asset in plan.get("library") or []
        ],
        "shots": [shot_json(shot) for shot in plan.get("shots") or []],
        "overlays": [
            shot_json(shot) for shot in plan.get("overlays") or []
        ],
        "subtitles": subtitle_plan_json(plan.get("subtitles") or {}),
        "audio": audio_plan_json(plan.get("audio") or {}),
        "effects": [
            effect_json(effect) for effect in plan.get("effects") or []
        ],
        "filters": [
            filter_json(cue) for cue in plan.get("filters") or []
        ],
    }


def timeline_json(plan: Dict[str, Any]) -> Dict[str, Any]:
    shots = plan.get("shots") or []
    overlays = plan.get("overlays") or []
    subtitles = plan.get("subtitles") or {}
    audio = plan.get("audio") or {}
    tracks: List[Dict[str, Any]] = [
        {
            "name": "主画面",
            "shots": [shot_json(shot) for shot in shots],
        },
        {
            "name": "画中画",
            "shots": [shot_json(shot) for shot in overlays],
        },
        {
            "name": "字幕",
            "plan": subtitle_plan_json(subtitles),
        },
        {
            "name": "音频",
            "plan": audio_plan_json(audio),
        },
    ]
    return {
        "version": 1,
        "durationMs": int(plan.get("durationMs", 0) or 0),
        "canvas": canvas_json(plan.get("canvas") or {}),
        "voiceId": str(plan.get("voiceId", studio.DEFAULT_VOICE_ID)),
        "effects": [
            effect_json(effect) for effect in plan.get("effects") or []
        ],
        "filters": [
            filter_json(cue) for cue in plan.get("filters") or []
        ],
        "tracks": tracks,
    }


def save_plan(plan: Dict[str, Any], cache_dir: str, run_id: int,
              existing_path: str = "") -> Dict[str, str]:
    """写入完整计划与精简 Timeline，返回 {"plan_path", "timeline_path"}。"""
    plan_dir = os.path.join(cache_dir, "plans")
    if not util.ensure_dir(plan_dir):
        raise OSError(f"无法创建剪辑计划目录：{plan_dir}")
    if existing_path:
        plan_path = existing_path
        base = os.path.splitext(os.path.basename(plan_path))[0]
    else:
        base = f"plan_{run_id}_{util.current_ms()}"
        plan_path = os.path.join(plan_dir, base + ".json")
    util.write_json_atomic(plan_path, edit_plan_json(plan), indent=4)
    timeline_path = os.path.join(plan_dir, base + "_timeline.json")
    # 精简时间轴写入失败不影响主计划，与客户端一致。
    try:
        util.write_json_atomic(timeline_path, timeline_json(plan), indent=4)
    except OSError:
        pass
    return {"plan_path": plan_path, "timeline_path": timeline_path}
