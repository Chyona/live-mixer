"""B-Roll 镜头规划：校验大模型结果，并用语义段 + 素材标签本地补齐。

对应 LiveMix/src/oral/OralEditPlanBuilder.cpp 的镜头规划部分。
"""

from __future__ import annotations

from typing import Dict, List, Optional

BROLL_BY_DENSITY = {"low": 8, "medium": 12, "high": 16}


def broll_count_for_density(density: str) -> int:
    return BROLL_BY_DENSITY.get(density, 12)


def _segment_at(semantics: Dict, time_ms: int) -> Optional[Dict]:
    segments = semantics.get("segments") or []
    for segment in segments:
        if int(segment.get("startMs", 0)) <= time_ms <= int(segment.get("endMs", 0)):
            return segment
    return segments[0] if segments else None


def _material_score(material: Dict, segment: Optional[Dict],
                    semantics: Dict, shot_index: int) -> int:
    score = 40 + int(material.get("quality", 0)) // 2
    keywords = (segment.get("keywords") if segment else semantics.get("keywords")) or []
    for tag in material.get("tags") or []:
        for keyword in keywords:
            if tag in keyword or keyword in tag:
                score += 18
                break
    role = str(material.get("role", "other"))
    if segment:
        segment_type = str(segment.get("type", "other"))
        if segment_type == "hook":
            score += 20 if role in ("person", "scene") else 0
        elif segment_type == "pain":
            score += 18 if role in ("product", "detail") else 0
        elif segment_type == "point":
            score += 16 if role in ("product", "detail") else 0
        elif segment_type == "example":
            score += 18 if role == "scene" else 0
        elif segment_type == "evidence":
            score += 18 if role == "text" else 0
        elif segment_type == "cta":
            score += 16 if role in ("product", "person") else 0
    score += (shot_index * 7) % 11
    return score


def _pick_material(materials: List[Dict], segment: Optional[Dict],
                   semantics: Dict, shot_index: int,
                   previous_material_id: str) -> Optional[Dict]:
    best = None
    best_score = -1
    for material in materials:
        score = _material_score(material, segment, semantics, shot_index)
        if (
            previous_material_id
            and material.get("id") == previous_material_id
            and len(materials) > 1
        ):
            score -= 120
        if score > best_score:
            best_score = score
            best = material
    return best


def _safe_start_limit(duration_ms: int) -> int:
    return min(800, max(0, duration_ms // 10))


def _safe_end_limit(duration_ms: int) -> int:
    return max(0, duration_ms - _safe_start_limit(duration_ms))


def _normalize_shots(shots: List[Dict], materials: List[Dict],
                     duration_ms: int, transitions: bool) -> List[Dict]:
    material_by_id = {material.get("id"): material for material in materials}
    ordered = sorted(shots, key=lambda shot: int(shot.get("startMs", 0)))
    result: List[Dict] = []
    start_limit = _safe_start_limit(duration_ms)
    end_limit = _safe_end_limit(duration_ms)
    if end_limit - start_limit < 1500:
        return result

    previous_end = start_limit
    for shot in ordered:
        material = material_by_id.get(shot.get("materialId"))
        if material is None:
            continue
        shot["materialKind"] = material.get("kind", "image")
        start = max(start_limit, min(int(shot.get("startMs", 0)), end_limit))
        if start < previous_end + 200:
            start = previous_end + 200
        if end_limit - start < 1200:
            continue
        max_end = min(start + 4000, end_limit)
        end = max(start + 1500, min(int(shot.get("endMs", 0)), max_end))
        end = min(end, max_end)
        if end - start < 1200:
            continue
        shot["startMs"] = start
        shot["endMs"] = end

        # 视频素材：镜头时长不能超过素材本身；不够时允许 ffmpeg 循环。
        if material.get("kind") == "video" and int(material.get("durationMs", 0)) > 0:
            max_in = max(0, int(material.get("durationMs", 0)) - (end - start))
            shot["sourceInMs"] = max(0, min(int(shot.get("sourceInMs", 0)), max_in))
        else:
            shot["sourceInMs"] = 0
        if not transitions:
            shot["transition"] = ""
        elif not shot.get("transition"):
            shot["transition"] = "叠化"
        previous_end = end
        result.append(shot)
    return result


def _fill_shots(speech: Dict, semantics: Dict, materials: List[Dict],
                target_count: int, transitions: bool,
                existing: List[Dict]) -> List[Dict]:
    if not materials or target_count <= 0:
        return existing
    duration = max(2000, int(speech.get("durationMs", 0)))
    start_limit = _safe_start_limit(duration)
    end_limit = _safe_end_limit(duration)
    if end_limit - start_limit < 2000:
        return existing

    max_by_duration = max(1, (end_limit - start_limit) // 2500)
    target = min(target_count, max_by_duration)
    previous_material = str(existing[-1].get("materialId", "")) if existing else ""
    attempts = 0
    while len(existing) < target and attempts < target * 8:
        attempts += 1
        existing.sort(key=lambda shot: int(shot.get("startMs", 0)))
        best_gap_start = start_limit
        best_gap_end = end_limit
        best_gap = end_limit - start_limit
        cursor = start_limit
        for shot in existing:
            shot_start = int(shot.get("startMs", 0))
            gap = shot_start - cursor
            if gap > best_gap:
                best_gap = gap
                best_gap_start = cursor
                best_gap_end = shot_start
            cursor = max(cursor, int(shot.get("endMs", 0)))
        tail_gap = end_limit - cursor
        if tail_gap > best_gap:
            best_gap = tail_gap
            best_gap_start = cursor
            best_gap_end = end_limit
        if best_gap < 1800:
            break

        center = (best_gap_start + best_gap_end) // 2
        duration_guess = max(2200, min(best_gap // 2, 3200))
        shot = {
            "startMs": max(best_gap_start + 200, center - duration_guess // 2),
            "endMs": 0,
            "materialId": "",
            "materialKind": "image",
            "shotType": "cutaway",
            "transition": "",
            "reason": "",
            "sourceInMs": 0,
            "preparedPath": "",
            "uploadedUrl": "",
        }
        shot["endMs"] = min(best_gap_end - 200, shot["startMs"] + duration_guess)
        if shot["endMs"] - shot["startMs"] < 1500:
            break
        segment = _segment_at(semantics, center)
        material = _pick_material(
            materials, segment, semantics, len(existing), previous_material
        )
        if material is None:
            break
        shot["materialId"] = material.get("id", "")
        shot["materialKind"] = material.get("kind", "image")
        if segment and segment.get("type") == "hook":
            shot["shotType"] = "person"
        elif material.get("role") == "detail":
            shot["shotType"] = "detail"
        else:
            shot["shotType"] = "cutaway"
        shot["reason"] = str(segment.get("visualHint", "")) if segment else ""
        if transitions:
            shot["transition"] = "叠化"
        previous_material = str(material.get("id", ""))
        existing.append(shot)

    return _normalize_shots(existing, materials, duration, transitions)


def build_shot_plan(speech: Dict, semantics: Dict, materials: List[Dict],
                    target_count: int, density: str,
                    llm_shots: List[Dict], transitions: bool) -> Dict:
    duration = max(2000, int(speech.get("durationMs", 0)))
    start_limit = _safe_start_limit(duration)
    end_limit = _safe_end_limit(duration)
    max_by_duration = max(1, (end_limit - start_limit) // 2500)
    target = max(1, min(target_count, max_by_duration))

    normalized = _normalize_shots(list(llm_shots), materials, duration, transitions)
    # 模型给多了：均匀抽样保留，避免全部集中在开头。
    if len(normalized) > target:
        sampled: List[Dict] = []
        step = float(len(normalized)) / target
        for index in range(target):
            source_index = max(0, min(int(index * step), len(normalized) - 1))
            sampled.append(normalized[source_index])
        normalized = _normalize_shots(sampled, materials, duration, transitions)

    final_shots = _fill_shots(
        speech, semantics, materials, target, transitions, normalized
    )
    return {
        "density": density,
        "targetCount": len(final_shots),
        "shots": final_shots,
    }
