"""镜头规划：主画面连续覆盖校验与画中画本地兜底。

对应 LiveMix/src/mixcut/MixcutEditPlanBuilder.cpp：
- 主镜头从 0 到片尾连续覆盖、不重叠、单镜头 ≤ 6 秒；
- 单镜头过短/空档时按语义段与素材标签本地补齐；
- 画中画时间窗 1.5–6 秒、互不重叠、最多 4 处，且不与所在主镜头同素材；
- 模型没有给出画中画时，按钩子/观点/证据/行动段自动补 0–3 处。
"""

from __future__ import annotations

import math
from typing import Any, Dict, List, Optional

from subtitles import segment_at


def _clip_by_id(library: List[Dict[str, Any]],
                clip_id: str) -> Optional[Dict[str, Any]]:
    for asset in library:
        for clip in asset.get("clips") or []:
            if str(clip.get("id", "")) == clip_id:
                return clip
    return None


def target_main_shot_count(duration_ms: int) -> int:
    if duration_ms <= 0:
        return 4
    return max(4, min(40, int(math.ceil(duration_ms / 3200.0))))


def _role_affinity(role: str, segment_type: str) -> int:
    if segment_type == "hook":
        return 22 if role in ("person", "scene") else 0
    if segment_type == "pain":
        return 20 if role in ("product", "detail") else 0
    if segment_type == "point":
        return 18 if role in ("product", "detail") else 0
    if segment_type == "example":
        return 20 if role == "scene" else 0
    if segment_type == "evidence":
        return 20 if role == "text" else 0
    if segment_type == "cta":
        return 18 if role in ("product", "person") else 0
    return 0


def _clip_score(clip: Dict[str, Any], segment: Optional[Dict[str, Any]],
                semantics: Dict[str, Any], attempt: int) -> int:
    score = 35 + int(clip.get("quality", 0) or 0) // 2
    keywords = (
        (segment.get("keywords") or []) if segment is not None
        else (semantics.get("keywords") or [])
    )
    for tag in clip.get("tags") or []:
        for keyword in keywords:
            if keyword in tag or tag in keyword:
                score += 19
                break
    for best_for in clip.get("bestFor") or []:
        for keyword in keywords:
            if keyword in best_for or best_for in keyword:
                score += 10
                break
    if segment:
        score += _role_affinity(
            str(clip.get("role", "other")), str(segment.get("type", "other"))
        )
        visual_hint = str(segment.get("visualHint", ""))
        if visual_hint:
            for tag in clip.get("tags") or []:
                if tag in visual_hint:
                    score += 8
                    break
    # 视频镜头画面更有节奏，权重略高；但不要完全挤掉图片。
    if clip.get("kind") == "video":
        score += 4
    score += (attempt * 7) % 11
    return score


def _pick_clip(library: List[Dict[str, Any]],
               segment: Optional[Dict[str, Any]],
               semantics: Dict[str, Any], previous_asset_id: str,
               attempt: int) -> Optional[Dict[str, Any]]:
    best: Optional[Dict[str, Any]] = None
    best_score = -100000
    for asset in library:
        for clip in asset.get("clips") or []:
            if int(clip.get("durationMs", 0) or 0) <= 0:
                continue
            score = _clip_score(clip, segment, semantics, attempt)
            if previous_asset_id and clip.get("assetId") == previous_asset_id:
                score -= 220
            if score > best_score:
                best_score = score
                best = clip
    return best


def _apply_clip_to_shot(shot: Dict[str, Any], clip: Dict[str, Any],
                        attempt: int, transitions: bool) -> None:
    shot["clipId"] = clip.get("id", "")
    if clip.get("kind") == "video":
        available = max(
            0,
            int(clip.get("sourceOutMs", 0) or 0)
            - int(clip.get("sourceInMs", 0) or 0),
        )
        shot_duration = max(
            0, int(shot.get("endMs", 0)) - int(shot.get("startMs", 0))
        )
        slack = max(0, available - shot_duration)
        offset = (attempt * 977) % slack if slack > 0 else 0
        shot["sourceInMs"] = int(clip.get("sourceInMs", 0) or 0) + offset
    else:
        shot["sourceInMs"] = 0
    if not transitions:
        shot["transition"] = ""
    elif not shot.get("transition"):
        shot["transition"] = "叠化"


def _append_local_coverage(shots: List[Dict[str, Any]],
                           library: List[Dict[str, Any]],
                           speech: Dict[str, Any],
                           semantics: Dict[str, Any],
                           start_ms: int, end_ms: int,
                           transitions: bool) -> None:
    if end_ms <= start_ms:
        return
    cursor = max(0, start_ms)
    attempt = len(shots)
    previous_asset_id = ""
    if shots:
        last_clip = _clip_by_id(library, str(shots[-1].get("clipId", "")))
        if last_clip:
            previous_asset_id = str(last_clip.get("assetId", ""))
    while cursor < end_ms:
        remaining = end_ms - cursor
        if remaining < 300:
            break
        segment = segment_at(semantics, cursor + remaining // 2)
        clip = _pick_clip(library, segment, semantics, previous_asset_id,
                          attempt)
        if not clip:
            break
        # 图片 3.2–4.2 秒，视频 2.4–4.6 秒；质量高的素材可以多留一会儿。
        quality = int(clip.get("quality", 0) or 0)
        if clip.get("kind") == "video":
            desired = 2600 + (quality % 20) * 90
        else:
            desired = 3400 + (quality % 10) * 80
        if remaining <= desired + 1200:
            desired = remaining
        shot = {
            "startMs": cursor,
            "endMs": min(end_ms, cursor + desired),
            "clipId": "",
            "transition": "",
            "transitionMs": 400,
            "sourceInMs": 0,
            "reason": str((segment or {}).get("visualHint", "")),
            "position": "top_right",
        }
        _apply_clip_to_shot(shot, clip, attempt, transitions)
        shots.append(shot)
        previous_asset_id = str(clip.get("assetId", ""))
        cursor = int(shot["endMs"])
        attempt += 1


def _clamp_source_in(clip: Dict[str, Any], source_in_ms: int,
                     shot_duration_ms: int) -> int:
    if clip.get("kind") != "video":
        return 0
    available = max(
        0,
        int(clip.get("sourceOutMs", 0) or 0)
        - int(clip.get("sourceInMs", 0) or 0),
    )
    if available <= 0:
        return max(0, int(clip.get("sourceInMs", 0) or 0))
    max_in = max(0, available - shot_duration_ms)
    relative = source_in_ms - int(clip.get("sourceInMs", 0) or 0)
    return max(0, min(relative, max_in)) + int(clip.get("sourceInMs", 0) or 0)


def _valid_transition(transition: str, transitions: bool) -> str:
    if not transitions:
        return ""
    allowed = {"叠化", "闪白", "推近", "硬切"}
    if transition in allowed:
        return "" if transition == "硬切" else transition
    return "叠化"


def normalize_main_shots(raw: List[Dict[str, Any]],
                         library: List[Dict[str, Any]],
                         speech: Dict[str, Any],
                         semantics: Dict[str, Any],
                         transitions: bool) -> List[Dict[str, Any]]:
    result: List[Dict[str, Any]] = []
    if not library or int(speech.get("durationMs", 0) or 0) <= 0:
        return result
    duration = int(speech.get("durationMs", 0))

    valid: List[Dict[str, Any]] = []
    for source in raw:
        clip = _clip_by_id(library, str(source.get("clipId", "")))
        if not clip:
            continue
        shot = dict(source)
        shot["startMs"] = max(0, min(int(shot.get("startMs", 0)), duration))
        shot["endMs"] = max(0, min(int(shot.get("endMs", 0)), duration))
        if shot["endMs"] - shot["startMs"] < 600:
            continue
        valid.append(shot)
    valid.sort(key=lambda shot: int(shot["startMs"]))

    cursor = 0
    for source in valid:
        shot = dict(source)
        start = max(cursor, int(shot["startMs"]))
        if start - cursor >= 900:
            _append_local_coverage(
                result, library, speech, semantics, cursor, start, transitions
            )
        end = min(duration, int(shot["endMs"]))
        if end <= start + 400:
            cursor = max(cursor, end)
            if cursor >= duration:
                break
            continue
        shot["startMs"] = start
        shot["endMs"] = end
        clip = _clip_by_id(library, str(shot.get("clipId", "")))
        shot["sourceInMs"] = _clamp_source_in(
            clip or {}, int(shot.get("sourceInMs", 0) or 0),
            end - start,
        )
        shot["transition"] = _valid_transition(
            str(shot.get("transition", "")), transitions
        )
        result.append(shot)
        cursor = end
        if cursor >= duration:
            break
    if cursor < duration - 300:
        _append_local_coverage(
            result, library, speech, semantics, cursor, duration, transitions
        )
    if not result:
        _append_local_coverage(
            result, library, speech, semantics, 0, duration, transitions
        )

    # 单个镜头不超过 6 秒：过长的镜头均分，避免一个画面停留太久。
    split: List[Dict[str, Any]] = []
    for shot in result:
        shot_duration = int(shot["endMs"]) - int(shot["startMs"])
        if shot_duration <= 6200:
            split.append(shot)
            continue
        parts = int(math.ceil(shot_duration / 4200.0))
        part_duration = shot_duration // parts
        for part in range(parts):
            piece = dict(shot)
            piece["startMs"] = int(shot["startMs"]) + part * part_duration
            piece["endMs"] = (
                int(shot["endMs"]) if part == parts - 1
                else piece["startMs"] + part_duration
            )
            piece["transition"] = ""  # 同素材拆分使用硬切
            clip = _clip_by_id(library, str(piece.get("clipId", "")))
            if clip and clip.get("kind") == "video":
                available = max(
                    0,
                    int(clip.get("sourceOutMs", 0) or 0)
                    - int(clip.get("sourceInMs", 0) or 0),
                )
                piece["sourceInMs"] = int(clip.get("sourceInMs", 0) or 0) + (
                    (part * part_duration) % max(1, available)
                )
            split.append(piece)

    # 最终保证首尾严格覆盖，并清掉过短尾巴。
    cleaned: List[Dict[str, Any]] = []
    cursor = 0
    for shot in split:
        if int(shot["startMs"]) > cursor + 200:
            _append_local_coverage(
                cleaned, library, speech, semantics, cursor,
                int(shot["startMs"]), transitions,
            )
        shot["startMs"] = max(int(shot["startMs"]), cursor)
        shot["endMs"] = max(int(shot["endMs"]), int(shot["startMs"]) + 600)
        if int(shot["endMs"]) - int(shot["startMs"]) < 600:
            continue
        cleaned.append(shot)
        cursor = int(shot["endMs"])
    if cursor < duration - 200:
        _append_local_coverage(
            cleaned, library, speech, semantics, cursor, duration, transitions
        )
    return cleaned


def normalize_overlays(raw: List[Dict[str, Any]],
                       main_shots: List[Dict[str, Any]],
                       library: List[Dict[str, Any]],
                       speech: Dict[str, Any],
                       semantics: Dict[str, Any]) -> List[Dict[str, Any]]:
    result: List[Dict[str, Any]] = []
    duration = int(speech.get("durationMs", 0) or 0)
    if not library or duration <= 0 or not main_shots:
        return result

    def main_clip_id_at(time_ms: int) -> str:
        for shot in main_shots:
            if (time_ms >= int(shot["startMs"])
                    and time_ms < int(shot["endMs"])):
                return str(shot.get("clipId", ""))
        return ""

    candidates: List[Dict[str, Any]] = []
    for source in raw:
        clip = _clip_by_id(library, str(source.get("clipId", "")))
        if not clip:
            continue
        shot = dict(source)
        shot["startMs"] = max(0, min(int(shot.get("startMs", 0)), duration))
        shot["endMs"] = max(0, min(int(shot.get("endMs", 0)), duration))
        if shot["endMs"] - shot["startMs"] < 1500:
            continue
        if shot["endMs"] - shot["startMs"] > 6000:
            shot["endMs"] = shot["startMs"] + 6000
        shot["sourceInMs"] = _clamp_source_in(
            clip, int(shot.get("sourceInMs", 0) or 0),
            int(shot["endMs"]) - int(shot["startMs"]),
        )
        shot["transition"] = ""
        candidates.append(shot)

    def add_local_overlays() -> None:
        # 本地兜底：在钩子/观点/证据/行动段各补一处画中画。
        positions = ["top_right", "bottom_right", "top_left"]
        added = 0
        for segment in semantics.get("segments") or []:
            if added >= 3:
                break
            segment_duration = (
                int(segment.get("endMs", 0)) - int(segment.get("startMs", 0))
            )
            if segment_duration < 6000:
                continue
            if segment.get("type") not in ("hook", "point", "evidence", "cta"):
                continue
            main_clip_id = main_clip_id_at(
                int(segment.get("startMs", 0)) + segment_duration // 2
            )
            main_clip = _clip_by_id(library, main_clip_id)
            picked: Optional[Dict[str, Any]] = None
            best_score = -100000
            attempt = 0
            for asset in library:
                for clip in asset.get("clips") or []:
                    attempt += 1
                    if main_clip and clip.get("assetId") == main_clip.get("assetId"):
                        continue
                    score = int(clip.get("quality", 0) or 0)
                    if clip.get("kind") != "video":
                        score += 12
                    for tag in clip.get("tags") or []:
                        for keyword in segment.get("keywords") or []:
                            if keyword in tag or tag in keyword:
                                score += 16
                                break
                    score += (attempt * 5) % 7
                    if score > best_score:
                        best_score = score
                        picked = clip
            if not picked:
                continue
            start = min(duration - 2600, int(segment.get("startMs", 0)) + 1200)
            end = min(
                int(segment.get("endMs", 0)) - 300, start + 3400
            )
            if end - start < 2200:
                continue
            candidates.append({
                "startMs": start,
                "endMs": end,
                "clipId": picked.get("id", ""),
                "transition": "",
                "transitionMs": 400,
                "sourceInMs": int(picked.get("sourceInMs", 0) or 0),
                "reason": str(segment.get("visualHint", "")),
                "position": positions[added % len(positions)],
            })
            added += 1

    def validate_candidates() -> None:
        result.clear()
        candidates.sort(key=lambda shot: int(shot["startMs"]))
        for shot in candidates:
            if len(result) >= 4:
                break
            overlaps = any(
                int(shot["startMs"]) < int(existing["endMs"])
                and int(shot["endMs"]) > int(existing["startMs"])
                for existing in result
            )
            if overlaps:
                continue
            clip = _clip_by_id(library, str(shot.get("clipId", "")))
            if not clip:
                continue
            # 画中画与同一时刻的任一主镜头不能是同一个素材文件，
            # 否则会出现同一张图/同一段视频同时铺满和画中画。
            same_asset_as_main = False
            for main in main_shots:
                if (int(shot["startMs"]) >= int(main["endMs"])
                        or int(shot["endMs"]) <= int(main["startMs"])):
                    continue
                main_clip = _clip_by_id(
                    library, str(main.get("clipId", ""))
                )
                if (main_clip
                        and main_clip.get("assetId") == clip.get("assetId")):
                    same_asset_as_main = True
                    break
            if same_asset_as_main:
                continue
            result.append(shot)

    validate_candidates()
    # 模型没有给出画中画，或给出的全部被本地校验拒绝时，按语义段自动补。
    if not result and duration >= 12000:
        add_local_overlays()
        validate_candidates()
    return result
