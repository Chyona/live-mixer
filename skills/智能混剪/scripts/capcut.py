"""智能混剪专用的剪映小助手（capcut-mate）客户端。

对应 LiveMix/src/oral/OralCapCutClient.cpp 与
LiveMix/src/mixcut/MixcutCapCutClient.cpp：
- 基地址 https://capcut-mate.jcaigc.cn，前缀 /openapi/capcut-mate/v1；
- 列表字段全部序列化成 JSON 字符串；时间单位微秒；
- 所有写接口原样透传 create_draft 返回的 draft_url。
"""

from __future__ import annotations

import os
import urllib.parse
from typing import Any, Dict, List, Sequence

import http_client as http
from util import json_compact

CAPCUT_BASE_URL = "https://capcut-mate.jcaigc.cn"
CAPCUT_API_PREFIX = "/openapi/capcut-mate/v1"
DEFAULT_CAPTION_FONT = "抖音美好体"


class CapCutError(RuntimeError):
    pass


def endpoint(name: str) -> str:
    return f"{CAPCUT_BASE_URL}{CAPCUT_API_PREFIX}/{name}"


def _check_envelope(response: http.HttpResponse) -> Dict[str, Any]:
    if not response.network_ok:
        raise CapCutError(response.error or "网络请求失败。")
    if response.status != 200:
        raise CapCutError(f"剪映小助手返回 HTTP {response.status}。")
    payload = response.json
    if not isinstance(payload, dict) or not payload:
        raise CapCutError("剪映小助手返回了无法解析的响应。")
    try:
        code = int(payload.get("code", -1))
    except (TypeError, ValueError):
        code = -1
    if code != 0:
        message = str(payload.get("message", "")).strip()
        raise CapCutError(message or f"剪映小助手返回错误码 {code}。")
    return payload


def draft_id_from_url(draft_url: str) -> str:
    try:
        query = urllib.parse.urlparse(draft_url).query
        values = urllib.parse.parse_qs(query, keep_blank_values=True)
        return (values.get("draft_id") or [""])[0]
    except ValueError:
        return ""


def _file_mime(path: str) -> str:
    suffix = os.path.splitext(path)[1].lstrip(".").lower()
    if suffix == "mp3":
        return "audio/mpeg"
    if suffix == "wav":
        return "audio/wav"
    if suffix in ("jpg", "jpeg"):
        return "image/jpeg"
    if suffix == "png":
        return "image/png"
    if suffix == "webp":
        return "image/webp"
    return "video/mp4"


def upload_file(file_path: str, api_key: str) -> str:
    if not os.path.isfile(file_path):
        raise CapCutError(f"待上传文件不存在：{file_path}")
    size = os.path.getsize(file_path)
    if size <= 0:
        raise CapCutError(f"待上传文件不存在：{file_path}")
    if size > 500 * 1024 * 1024:
        raise CapCutError(
            f"「{os.path.basename(file_path)}」超过剪映小助手 500MB 上传上限。"
        )
    suffix = os.path.splitext(file_path)[1].lstrip(".").lower()
    response = http.post_multipart(
        endpoint("upload_file"),
        [("apiKey", api_key)],
        file_path=file_path,
        file_field="file",
        file_name=f"upload.{suffix}" if suffix else "upload.bin",
        file_mime=_file_mime(file_path),
        timeout=30 * 60,
    )
    payload = _check_envelope(response)
    remote_url = str(payload.get("url", "")).strip()
    if not remote_url:
        raise CapCutError("上传成功但未返回文件地址。")
    return remote_url


def create_draft(width: int, height: int) -> Dict[str, str]:
    response = http.post_json(
        endpoint("create_draft"),
        {"width": max(1, int(width)), "height": max(1, int(height))},
        timeout=60,
    )
    payload = _check_envelope(response)
    draft_url = str(payload.get("draft_url", "")).strip()
    if not draft_url:
        raise CapCutError("创建草稿成功但未返回 draft_url。")
    return {"url": draft_url, "id": draft_id_from_url(draft_url)}


def add_videos(draft_url: str, videos: Sequence[Dict[str, Any]],
               scale_x: float, scale_y: float, alpha: float,
               transform_x: int = 0, transform_y: int = 0) -> List[str]:
    if not draft_url or not videos:
        raise CapCutError("没有可写入的视频片段。")
    video_infos: List[Dict[str, Any]] = []
    for video in videos:
        item: Dict[str, Any] = {
            "video_url": str(video.get("url", "")),
            "start": int(video.get("startUs", 0)),
            "end": int(video.get("endUs", 0)),
            "duration": int(video.get("endUs", 0)) - int(video.get("startUs", 0)),
            "volume": float(video.get("volume", 1.0)),
        }
        width = int(video.get("width", 0) or 0)
        height = int(video.get("height", 0) or 0)
        if width > 0 and height > 0:
            item["width"] = width
            item["height"] = height
        transition = str(video.get("transition", "") or "").strip()
        if transition:
            item["transition"] = transition
            duration = int(video.get("transitionDurationUs", 0) or 0)
            if duration > 0:
                item["transition_duration"] = duration
        video_infos.append(item)
    payload = {
        "draft_url": draft_url,
        "video_infos": json_compact(video_infos),
        "scale_x": scale_x,
        "scale_y": scale_y,
        "alpha": alpha,
        "transform_x": int(transform_x),
        "transform_y": int(transform_y),
    }
    response = http.post_json(endpoint("add_videos"), payload, timeout=10 * 60)
    result = _check_envelope(response)
    segment_ids = result.get("segment_ids")
    return [str(value) for value in segment_ids] if isinstance(segment_ids, list) else []


def add_images(draft_url: str, images: Sequence[Dict[str, Any]], scale: float,
               transform_x: int = 0, transform_y: int = 0) -> List[str]:
    if not draft_url or not images:
        raise CapCutError("没有可写入的图片片段。")
    image_infos: List[Dict[str, Any]] = []
    for image in images:
        item: Dict[str, Any] = {
            "image_url": str(image.get("url", "")),
            "start": int(image.get("startUs", 0)),
            "end": int(image.get("endUs", 0)),
        }
        width = int(image.get("width", 0) or 0)
        height = int(image.get("height", 0) or 0)
        if width > 0 and height > 0:
            item["width"] = width
            item["height"] = height
        in_animation = str(image.get("inAnimation", "") or "")
        if in_animation:
            item["in_animation"] = in_animation
            duration = int(image.get("inAnimationDurationUs", 0) or 0)
            if duration > 0:
                item["in_animation_duration"] = duration
        out_animation = str(image.get("outAnimation", "") or "")
        if out_animation:
            item["out_animation"] = out_animation
            duration = int(image.get("outAnimationDurationUs", 0) or 0)
            if duration > 0:
                item["out_animation_duration"] = duration
        transition = str(image.get("transition", "") or "").strip()
        if transition:
            item["transition"] = transition
            duration = int(image.get("transitionDurationUs", 0) or 0)
            if duration > 0:
                item["transition_duration"] = duration
        image_infos.append(item)
    payload = {
        "draft_url": draft_url,
        "image_infos": json_compact(image_infos),
        "scale_x": scale,
        "scale_y": scale,
        "transform_x": int(transform_x),
        "transform_y": int(transform_y),
        "alpha": 1.0,
    }
    response = http.post_json(endpoint("add_images"), payload, timeout=10 * 60)
    result = _check_envelope(response)
    segment_ids = result.get("segment_ids")
    return [str(value) for value in segment_ids] if isinstance(segment_ids, list) else []


def add_captions(draft_url: str, captions: Sequence[Dict[str, Any]],
                 style: Dict[str, Any]) -> None:
    if not draft_url or not captions:
        raise CapCutError("没有可写入的字幕。")
    caption_infos: List[Dict[str, Any]] = []
    for caption in captions:
        item: Dict[str, Any] = {
            "start": int(caption.get("startUs", 0)),
            "end": int(caption.get("endUs", 0)),
            "text": str(caption.get("text", "")),
        }
        keyword = str(caption.get("keyword", "") or "")
        if keyword:
            item["keyword"] = keyword
            keyword_color = str(caption.get("keywordColor", "") or "")
            if keyword_color:
                item["keyword_color"] = keyword_color
            keyword_font_size = int(caption.get("keywordFontSize", 0) or 0)
            if keyword_font_size > 0:
                item["keyword_font_size"] = keyword_font_size
        font_size = int(caption.get("fontSize", 0) or 0)
        if font_size > 0:
            item["font_size"] = font_size
        in_animation = str(caption.get("inAnimation", "") or "")
        if in_animation:
            item["in_animation"] = in_animation
            duration = int(caption.get("inAnimationDurationUs", 0) or 0)
            if duration > 0:
                item["in_animation_duration"] = duration
        out_animation = str(caption.get("outAnimation", "") or "")
        if out_animation:
            item["out_animation"] = out_animation
            duration = int(caption.get("outAnimationDurationUs", 0) or 0)
            if duration > 0:
                item["out_animation_duration"] = duration
        caption_infos.append(item)

    payload: Dict[str, Any] = {
        "draft_url": draft_url,
        "captions": json_compact(caption_infos),
        "text_color": style.get("textColor", "#FFFFFF"),
        "alignment": int(style.get("alignment", 1)),
        "font_size": int(style.get("fontSize", 12)),
        "transform_x": float(style.get("transformX", 0.0)),
        "transform_y": float(style.get("transformY", 0.0)),
        "bold": bool(style.get("bold", False)),
        "has_shadow": bool(style.get("hasShadow", True)),
    }
    border_color = str(style.get("borderColor", "") or "")
    if border_color:
        payload["border_color"] = border_color
        payload["border_alpha"] = float(style.get("borderAlpha", 1.0))
        payload["border_width"] = float(style.get("borderWidth", 30.0))
    font = str(style.get("font", "") or "")
    if font:
        payload["font"] = font
    if style.get("hasBackground"):
        payload["has_background"] = True
        payload["background_info"] = {
            "background_color": style.get("backgroundColor", "#000000"),
            "background_style": 1,
            "background_alpha": float(style.get("backgroundAlpha", 0.5)),
            "background_round_radius": 0.12,
            "background_height": 0.18,
            "background_width": 0.18,
        }
    response = http.post_json(endpoint("add_captions"), payload, timeout=10 * 60)
    _check_envelope(response)


def add_audios(draft_url: str, audios: Sequence[Dict[str, Any]]) -> None:
    if not draft_url or not audios:
        raise CapCutError("没有可写入的音频。")
    audio_infos: List[Dict[str, Any]] = []
    for audio in audios:
        item: Dict[str, Any] = {
            "audio_url": str(audio.get("url", "")),
            "start": int(audio.get("startUs", 0)),
            "end": int(audio.get("endUs", 0)),
            "volume": float(audio.get("volume", 0.1)),
        }
        duration = int(audio.get("durationUs", -1) or -1)
        if duration > 0:
            item["duration"] = duration
        audio_infos.append(item)
    payload = {
        "draft_url": draft_url,
        "audio_infos": json_compact(audio_infos),
    }
    response = http.post_json(endpoint("add_audios"), payload, timeout=10 * 60)
    _check_envelope(response)


def add_keyframes(draft_url: str, keyframes: Sequence[Dict[str, Any]]) -> None:
    if not draft_url or not keyframes:
        return
    keyframe_infos = [
        {
            "segment_id": str(keyframe.get("segmentId", "")),
            "property": str(keyframe.get("property", "")),
            "offset": int(keyframe.get("offsetUs", 0)),
            "value": float(keyframe.get("value", 1.0)),
        }
        for keyframe in keyframes
    ]
    payload = {
        "draft_url": draft_url,
        "keyframes": json_compact(keyframe_infos),
    }
    response = http.post_json(endpoint("add_keyframes"), payload, timeout=10 * 60)
    _check_envelope(response)


def add_effects(draft_url: str, effects: Sequence[Dict[str, Any]]) -> None:
    """写入视频特效轨（对应 MixcutCapCutClient::addEffects）。"""
    if not draft_url or not effects:
        raise CapCutError("没有可写入的视频特效。")
    effect_infos: List[Dict[str, Any]] = []
    for effect in effects:
        title = str(effect.get("title", "") or "").strip()
        start = int(effect.get("startUs", 0))
        end = int(effect.get("endUs", 0))
        if not title or end <= start:
            continue
        effect_infos.append({
            "effect_title": title,
            "start": start,
            "end": end,
        })
    if not effect_infos:
        return
    payload = {
        "draft_url": draft_url,
        "effect_infos": json_compact(effect_infos),
    }
    response = http.post_json(endpoint("add_effects"), payload, timeout=10 * 60)
    _check_envelope(response)


def add_filters(draft_url: str, filters: Sequence[Dict[str, Any]]) -> None:
    """写入滤镜轨（对应 MixcutCapCutClient::addFilters）。"""
    if not draft_url or not filters:
        raise CapCutError("没有可写入的滤镜。")
    filter_infos: List[Dict[str, Any]] = []
    for cue in filters:
        title = str(cue.get("title", "") or "").strip()
        start = int(cue.get("startUs", 0))
        end = int(cue.get("endUs", 0))
        if not title or end <= start:
            continue
        intensity = float(cue.get("intensity", 40.0))
        filter_infos.append({
            "filter_title": title,
            "start": start,
            "end": end,
            "intensity": max(0.0, min(100.0, intensity)),
        })
    if not filter_infos:
        return
    payload = {
        "draft_url": draft_url,
        "filter_infos": json_compact(filter_infos),
    }
    response = http.post_json(endpoint("add_filters"), payload, timeout=10 * 60)
    _check_envelope(response)


def gen_video(draft_url: str, api_key: str) -> None:
    if not (draft_url or "").strip():
        raise CapCutError("草稿地址无效。")
    response = http.post_json(
        endpoint("gen_video"),
        {"draft_url": draft_url, "apiKey": api_key},
        timeout=120,
    )
    _check_envelope(response)


def gen_video_status(draft_url: str) -> Dict[str, Any]:
    if not (draft_url or "").strip():
        raise CapCutError("草稿地址无效。")
    response = http.post_json(
        endpoint("gen_video_status"), {"draft_url": draft_url}, timeout=60
    )
    payload = _check_envelope(response)
    try:
        progress = int(payload.get("progress", 0))
    except (TypeError, ValueError):
        progress = 0
    return {
        "status": str(payload.get("status", "")).strip(),
        "progress": max(0, min(100, progress)),
        "videoUrl": str(payload.get("video_url", "")).strip(),
        "errorMessage": str(payload.get("error_message", "")).strip(),
    }


def fetch_draft_files(draft_id: str) -> List[str]:
    url = endpoint("get_draft") + "?" + urllib.parse.urlencode({"draft_id": draft_id})
    response = http.get(url, timeout=60)
    payload = _check_envelope(response)
    files = payload.get("files")
    result = [
        str(value) for value in files
        if isinstance(value, str) and value
    ] if isinstance(files, list) else []
    if not result:
        raise CapCutError("草稿文件列表为空。")
    return result
