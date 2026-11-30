"""字幕系统：断句、逐词时间对齐、关键词高亮与片头标题。

对应 LiveMix/src/oral/OralEditPlanBuilder.cpp 的 buildSubtitles。
"""

from __future__ import annotations

from typing import Dict, List, Optional, Tuple

import util

_BREAK_MARKS = "，。！？；、,.!?;：:…\n"

_GENERIC_KEYWORDS = {
    "这个", "那个", "然后", "就是", "可以", "我们", "你们", "他们",
    "因为", "所以", "但是", "如果", "还是", "已经", "真的", "比较",
    "非常", "一个", "什么", "怎么", "时候", "现在", "感觉", "其实",
    "东西", "大家", "今天",
}


def _is_break(ch: str) -> bool:
    return ch in _BREAK_MARKS


def _strip_trailing_punctuation(text: str) -> str:
    while text and _is_break(text[-1]):
        text = text[:-1]
    return text.strip()


def _strip_all_spaces(text: str) -> str:
    return text.replace(" ", "").replace("\t", "").replace("\n", "")


def _build_char_timings(utterance: Dict) -> List[Tuple[int, int]]:
    text = str(utterance.get("text", ""))
    timings: List[Tuple[int, int]] = [(-1, -1)] * len(text)
    words = utterance.get("words") or []
    if not words:
        return timings

    cursor = 0
    mapped = 0
    for word in words:
        cleaned = _strip_all_spaces(str(word.get("text", "")))
        if not cleaned:
            continue
        position = text.find(cleaned, cursor)
        if position < 0:
            position = text.find(cleaned)
        if position < 0:
            continue
        length = min(len(cleaned), len(text) - position)
        start_ms = int(word.get("startMs", 0))
        end_ms = int(word.get("endMs", 0))
        word_duration = max(1, end_ms - start_ms)
        for index in range(length):
            timings[position + index] = (
                start_ms + word_duration * index // max(1, length),
                start_ms + word_duration * (index + 1) // max(1, length),
            )
            mapped += 1
        cursor = position + length
    if mapped * 2 < len(text):
        return [(-1, -1)] * len(text)
    return timings


def _split_into_chunks(text: str, max_chars: int) -> List[Dict]:
    chunks: List[Dict] = []
    start = 0
    count = 0
    length = len(text)
    for index, ch in enumerate(text):
        count += 1
        punctuation = _is_break(ch)
        next_is_punctuation = index + 1 < length and _is_break(text[index + 1])
        if (punctuation and count >= 3) or (
            count >= max_chars and not next_is_punctuation
        ):
            chunks.append({
                "start": start,
                "end": index + 1,
                "text": text[start:index + 1],
            })
            start = index + 1
            count = 0
    if start < length:
        chunks.append({"start": start, "end": length, "text": text[start:]})

    cleaned: List[Dict] = []
    for chunk in chunks:
        while chunk["start"] < chunk["end"] and (
            not chunk["text"].strip() or _is_break(chunk["text"][0])
        ):
            chunk["start"] += 1
            chunk["text"] = text[chunk["start"]:chunk["end"]]
        chunk["text"] = _strip_trailing_punctuation(chunk["text"])
        if chunk["text"]:
            cleaned.append(chunk)

    merged: List[Dict] = []
    for chunk in cleaned:
        if (
            merged
            and len(chunk["text"]) <= 2
            and len(merged[-1]["text"]) + len(chunk["text"]) <= max_chars + 4
        ):
            merged[-1]["end"] = chunk["end"]
            merged[-1]["text"] += chunk["text"]
        else:
            merged.append(chunk)
    return merged


def _max_chars_for_preset(preset: str, canvas: Dict) -> int:
    portrait = int(canvas.get("height", 0)) >= int(canvas.get("width", 0))
    if preset == "keyword":
        return 13 if portrait else 17
    if preset == "big":
        return 10 if portrait else 13
    return 15 if portrait else 19


def _animation_for_preset(preset: str) -> str:
    if preset == "big":
        return "弹近"
    return "渐显"


def _segment_at(semantics: Dict, time_ms: int) -> Optional[Dict]:
    segments = semantics.get("segments") or []
    for segment in segments:
        if int(segment.get("startMs", 0)) <= time_ms <= int(segment.get("endMs", 0)):
            return segment
    return segments[0] if segments else None


def _is_generic_keyword(keyword: str) -> bool:
    return len(keyword) < 2 or keyword in _GENERIC_KEYWORDS


def build_subtitles(speech: Dict, semantics: Dict, preset: str,
                    canvas: Dict, title_fx: bool) -> Dict:
    plan: Dict = {
        "preset": preset,
        "titleFx": bool(title_fx),
        "titleText": "",
        "titleStartMs": 0,
        "titleEndMs": 0,
        "cues": [],
    }
    title_text = str(semantics.get("title", "")).strip()
    if not title_text:
        segments = semantics.get("segments") or []
        if segments:
            title_text = str(segments[0].get("title", ""))
    plan["titleText"] = util.truncate_utf16(title_text, 20)
    duration_ms = int(speech.get("durationMs", 0))
    title_end = util.qt_round(duration_ms * 0.18)
    plan["titleEndMs"] = min(
        max(1800, min(title_end, 2800)), max(0, duration_ms)
    )

    max_chars = _max_chars_for_preset(preset, canvas)
    animation = _animation_for_preset(preset)
    highlight_keywords = preset == "keyword"

    previous_end = 0
    for utterance in speech.get("utterances") or []:
        text = str(utterance.get("text", "")).replace("\n", " ").strip()
        if not text:
            continue
        timings = _build_char_timings(utterance)
        chunks = _split_into_chunks(text, max_chars)
        utterance_start = int(utterance.get("startMs", 0))
        utterance_end = int(utterance.get("endMs", 0))
        utterance_duration = max(1, utterance_end - utterance_start)
        for chunk in chunks:
            cue_text = chunk["text"]
            start = -1
            end = -1
            for index in range(chunk["start"], chunk["end"]):
                if index < 0 or index >= len(timings):
                    continue
                timing_start, timing_end = timings[index]
                if timing_start >= 0:
                    if start < 0 or timing_start < start:
                        start = timing_start
                    end = max(end, timing_end)
            if start < 0 or end <= start:
                denominator = max(1, len(text))
                start = utterance_start + utterance_duration * chunk["start"] // denominator
                end = utterance_start + utterance_duration * chunk["end"] // denominator
            start = max(utterance_start, min(start, utterance_end))
            end = max(start + 300, min(end, max(start + 300, utterance_end)))
            if start < previous_end:
                start = previous_end
                end = max(end, start + 300)
            if end <= start:
                continue

            clean_text = _strip_trailing_punctuation(cue_text)
            if not clean_text:
                continue

            cue: Dict = {
                "startMs": start,
                "endMs": end,
                "text": clean_text,
                "keywords": [],
                "emphasis": False,
                "animation": animation,
            }
            if highlight_keywords:
                segment = _segment_at(semantics, (start + end) // 2)
                candidates: List[str] = list(segment.get("keywords") or []) if segment else []
                candidates += list(semantics.get("keywords") or [])
                for emphasis in semantics.get("emphasis") or []:
                    if (
                        end >= int(emphasis.get("startMs", 0))
                        and start <= int(emphasis.get("endMs", 0))
                    ):
                        candidates += list(emphasis.get("words") or [])
                        cue["emphasis"] = True
                hits: List[str] = []
                for candidate in candidates:
                    if _is_generic_keyword(candidate):
                        continue
                    if candidate in cue["text"] and candidate not in hits:
                        hits.append(candidate)
                    if len(hits) >= 2:
                        break
                cue["keywords"] = hits
            previous_end = cue["endMs"]
            plan["cues"].append(cue)

    # 字幕轨道不允许时间重叠：逐条向后顺延；放不下的短句直接丢弃。
    plan["cues"].sort(key=lambda cue: cue["startMs"])
    cleaned: List[Dict] = []
    cursor = 0
    duration_limit = max(0, duration_ms)
    for cue in plan["cues"]:
        if cue["startMs"] < cursor:
            cue["startMs"] = cursor
        if duration_limit > 0:
            cue["endMs"] = min(cue["endMs"], duration_limit)
            if cue["startMs"] >= duration_limit - 120:
                continue
        if cue["endMs"] <= cue["startMs"] + 120:
            continue
        cleaned.append(cue)
        cursor = cue["endMs"]
    plan["cues"] = cleaned
    plan["titleEndMs"] = min(plan["titleEndMs"], max(0, duration_ms))
    return plan
