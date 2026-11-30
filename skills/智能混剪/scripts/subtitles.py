"""字幕系统：断句、逐词时间线对齐与关键词高亮。

对应 LiveMix/src/mixcut/MixcutEditPlanBuilder.cpp 的 buildSubtitles：
- 按标点与最大字数拆分 ASR 句段，1–2 字短尾并入前一条；
- 优先使用 ASR 逐词时间线，缺失时按字符比例估算；
- 智能关键词样式自动高亮语义段落与重点句中的关键词。
"""

from __future__ import annotations

from typing import Any, Dict, List, Optional

import util

BREAK_PUNCTUATION = "，。！？；、,.!?;：:…\n"

_GENERIC_KEYWORDS = {
    "这个", "那个", "然后", "就是", "可以", "我们", "你们", "他们", "因为",
    "所以", "但是", "如果", "还是", "已经", "真的", "比较", "非常", "一个",
    "什么", "怎么", "时候", "现在", "感觉", "其实", "东西", "大家", "今天",
}


def _is_break_punctuation(ch: str) -> bool:
    return ch in BREAK_PUNCTUATION


def _strip_trailing_punctuation(text: str) -> str:
    while text and _is_break_punctuation(text[-1]):
        text = text[:-1]
    return text.strip()


def _strip_all_spaces(text: str) -> str:
    return text.replace(" ", "").replace("\t", "").replace("\n", "")


def _build_char_timings(utterance: Dict[str, Any]
                        ) -> List[ Dict[str, int] ]:
    text = str(utterance.get("text", ""))
    timings = [{"startMs": -1, "endMs": -1} for _ in range(len(text))]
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
        word_start = int(word.get("startMs", 0))
        word_end = int(word.get("endMs", 0))
        word_duration = max(1, word_end - word_start)
        for index in range(length):
            timings[position + index] = {
                "startMs": word_start + word_duration * index // max(1, length),
                "endMs": word_start + word_duration * (index + 1) // max(1, length),
            }
            mapped += 1
        cursor = position + length
    if mapped * 2 < len(text):
        return [{"startMs": -1, "endMs": -1} for _ in range(len(text))]
    return timings


def _split_into_chunks(text: str, max_chars: int) -> List[Dict[str, Any]]:
    chunks: List[Dict[str, Any]] = []
    start = 0
    count = 0
    length = len(text)
    for index in range(length):
        count += 1
        ch = text[index]
        punctuation = _is_break_punctuation(ch)
        next_is_punctuation = (
            index + 1 < length and _is_break_punctuation(text[index + 1])
        )
        if ((punctuation and count >= 3)
                or (count >= max_chars and not next_is_punctuation)):
            chunks.append({
                "start": start,
                "end": index + 1,
                "text": text[start:index + 1],
            })
            start = index + 1
            count = 0
    if start < length:
        chunks.append({"start": start, "end": length, "text": text[start:]})

    cleaned: List[Dict[str, Any]] = []
    for chunk in chunks:
        while (chunk["start"] < chunk["end"]
               and (not chunk["text"].strip()
                    or _is_break_punctuation(chunk["text"][0]))):
            chunk["start"] += 1
            chunk["text"] = text[chunk["start"]:chunk["end"]]
        chunk["text"] = _strip_trailing_punctuation(chunk["text"])
        if chunk["text"]:
            cleaned.append(chunk)

    merged: List[Dict[str, Any]] = []
    for chunk in cleaned:
        if (merged and len(chunk["text"]) <= 2
                and len(merged[-1]["text"]) + len(chunk["text"]) <= max_chars + 4):
            merged[-1]["end"] = chunk["end"]
            merged[-1]["text"] += chunk["text"]
        else:
            merged.append(chunk)
    return merged


def _max_chars_for_preset(preset: str, canvas: Dict[str, Any]) -> int:
    portrait = int(canvas.get("height", 0)) >= int(canvas.get("width", 0))
    if preset == "big":
        return 10 if portrait else 13
    if preset == "minimal":
        return 15 if portrait else 19
    return 13 if portrait else 17


def _animation_for_preset(preset: str) -> str:
    if preset == "big":
        return "弹近"
    return "渐显"


def _is_generic_keyword(keyword: str) -> bool:
    return len(keyword) < 2 or keyword in _GENERIC_KEYWORDS


def segment_at(semantics: Dict[str, Any],
               time_ms: int) -> Optional[Dict[str, Any]]:
    segments = semantics.get("segments") or []
    for segment in segments:
        if (time_ms >= int(segment.get("startMs", 0))
                and time_ms <= int(segment.get("endMs", 0))):
            return segment
    return segments[0] if segments else None


def subtitle_preset_name(preset: str) -> str:
    if preset == "big":
        return "大字强调"
    if preset == "minimal":
        return "极简白字"
    return "智能关键词"


def subtitle_preset_for_style(style: str) -> str:
    if style == "review":
        return "big"
    if style == "story":
        return "minimal"
    return "keyword"


def build_subtitles(speech: Dict[str, Any], semantics: Dict[str, Any],
                    preset: str, canvas: Dict[str, Any],
                    title_fx: bool = True) -> Dict[str, Any]:
    duration_ms = int(speech.get("durationMs", 0) or 0)
    title_text = str(semantics.get("title", "")).strip()
    if not title_text and semantics.get("segments"):
        title_text = str(semantics["segments"][0].get("title", "")).strip()
    title_text = util.truncate_utf16(title_text, 20)
    title_end = max(
        1800,
        min(util.qt_round(duration_ms * 0.18), 2800),
    )

    plan: Dict[str, Any] = {
        "preset": preset,
        "titleFx": bool(title_fx),
        "titleText": title_text,
        "titleStartMs": 0,
        "titleEndMs": title_end,
        "cues": [],
    }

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
                timing = timings[index]
                if timing["startMs"] >= 0:
                    if start < 0 or timing["startMs"] < start:
                        start = timing["startMs"]
                    end = max(end, timing["endMs"])
            if start < 0 or end <= start:
                start = (
                    utterance_start
                    + utterance_duration * chunk["start"] // max(1, len(text))
                )
                end = (
                    utterance_start
                    + utterance_duration * chunk["end"] // max(1, len(text))
                )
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
            cue: Dict[str, Any] = {
                "startMs": start,
                "endMs": end,
                "text": clean_text,
                "keywords": [],
                "emphasis": False,
                "animation": animation,
            }

            if highlight_keywords:
                segment = segment_at(semantics, (start + end) // 2)
                candidates: List[str] = list(
                    (segment or {}).get("keywords") or []
                )
                candidates += list(semantics.get("keywords") or [])
                for emphasis in semantics.get("emphasis") or []:
                    if (end >= int(emphasis.get("startMs", 0))
                            and start <= int(emphasis.get("endMs", 0))):
                        candidates += list(emphasis.get("words") or [])
                        cue["emphasis"] = True
                hits: List[str] = []
                for candidate in candidates:
                    if not candidate or _is_generic_keyword(candidate):
                        continue
                    if candidate in cue["text"] and candidate not in hits:
                        hits.append(candidate)
                    if len(hits) >= 2:
                        break
                cue["keywords"] = hits

            previous_end = cue["endMs"]
            plan["cues"].append(cue)

    plan["cues"].sort(key=lambda cue: int(cue["startMs"]))
    cleaned_cues: List[Dict[str, Any]] = []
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
        cleaned_cues.append(cue)
        cursor = cue["endMs"]
    plan["cues"] = cleaned_cues
    plan["titleEndMs"] = min(
        plan["titleEndMs"], max(0, duration_ms)
    )
    return plan
