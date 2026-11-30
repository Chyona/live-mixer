"""剪气口：根据逐词时间线与语气词区间计算保留区间。

对应 LiveMix/src/oral/OralTrimPlan.cpp：
1. 语气词/口头禅按词删除；
2. 相邻语音之间超过 0.5 秒的间隔视为静音并删除；
3. 语音两侧各保留 200ms 余量，两段语音之间保留 0.4 秒自然换气；
4. 语气词删除总量超过总时长 25% 时整体放弃，避免误删。
"""

from __future__ import annotations

from typing import Dict, List, Tuple

SILENCE_MIN_MS = 500
SPEECH_EDGE_GUARD_MS = 200
FILLER_EDGE_PAD_MS = 80
MIN_KEEP_MS = 120
MAX_FILLER_RATIO = 0.25


def flatten_speech_words(speech: Dict) -> List[Dict]:
    words: List[Dict] = []
    for utterance in speech.get("utterances") or []:
        for word in utterance.get("words") or []:
            words.append(word)
    return words


def _clamp_range(start_ms: int, end_ms: int, duration_ms: int) -> Tuple[int, int]:
    return (
        max(0, min(int(start_ms), duration_ms)),
        max(0, min(int(end_ms), duration_ms)),
    )


def _merge_ranges(ranges: List[Tuple[int, int]]) -> List[Tuple[int, int]]:
    if not ranges:
        return []
    ordered = sorted(ranges, key=lambda item: (item[0], item[1]))
    merged = [ordered[0]]
    for start, end in ordered[1:]:
        current_start, current_end = merged[-1]
        if start <= current_end:
            merged[-1] = (current_start, max(current_end, end))
        else:
            merged.append((start, end))
    return merged


def _union_duration(ranges: List[Tuple[int, int]]) -> int:
    return sum(max(0, end - start) for start, end in _merge_ranges(ranges))


def _speech_ranges(speech: Dict, duration_ms: int) -> List[Tuple[int, int]]:
    ranges: List[Tuple[int, int]] = []
    for utterance in speech.get("utterances") or []:
        word_ranges: List[Tuple[int, int]] = []
        for word in utterance.get("words") or []:
            start, end = _clamp_range(
                word.get("startMs", 0), word.get("endMs", 0), duration_ms
            )
            if end > start:
                word_ranges.append((start, end))
        if word_ranges:
            ranges.extend(word_ranges)
            continue
        start, end = _clamp_range(
            utterance.get("startMs", 0), utterance.get("endMs", 0), duration_ms
        )
        if end > start:
            ranges.append((start, end))
    if not ranges:
        for utterance in speech.get("utterances") or []:
            start, end = _clamp_range(
                utterance.get("startMs", 0), utterance.get("endMs", 0), duration_ms
            )
            if end > start:
                ranges.append((start, end))
    return _merge_ranges(ranges)


def _silence_delete_ranges(speech_ranges: List[Tuple[int, int]],
                           duration_ms: int) -> List[Tuple[int, int]]:
    deletes: List[Tuple[int, int]] = []
    if not speech_ranges:
        return deletes
    if speech_ranges[0][0] > SILENCE_MIN_MS:
        end = speech_ranges[0][0] - SPEECH_EDGE_GUARD_MS
        if end > 0:
            deletes.append((0, end))
    for index in range(1, len(speech_ranges)):
        previous = speech_ranges[index - 1]
        current = speech_ranges[index]
        if current[0] - previous[1] <= SILENCE_MIN_MS:
            continue
        start = previous[1] + SPEECH_EDGE_GUARD_MS
        end = current[0] - SPEECH_EDGE_GUARD_MS
        if end > start:
            deletes.append((start, end))
    if duration_ms - speech_ranges[-1][1] > SILENCE_MIN_MS:
        start = speech_ranges[-1][1] + SPEECH_EDGE_GUARD_MS
        if start < duration_ms:
            deletes.append((start, duration_ms))
    return deletes


def _filler_delete_ranges(words: List[Dict], cuts: List[Dict],
                          applied_count: List[int]) -> List[Tuple[int, int]]:
    deletes: List[Tuple[int, int]] = []
    if not words:
        return deletes
    for cut in cuts:
        try:
            start_word = int(cut.get("startWord", -1))
            end_word = int(cut.get("endWord", start_word))
        except (TypeError, ValueError):
            continue
        if (
            start_word < 0
            or start_word >= len(words)
            or end_word < start_word
            or end_word >= len(words)
        ):
            continue
        start = None
        end = 0
        for index in range(start_word, end_word + 1):
            word = words[index]
            word_start = int(word.get("startMs", 0))
            word_end = int(word.get("endMs", 0))
            if word_end <= word_start:
                continue
            start = word_start if start is None else min(start, word_start)
            end = max(end, word_end)
        if start is None or start >= end:
            continue

        previous_end = 0
        if start_word > 0:
            previous = words[start_word - 1]
            previous_start = int(previous.get("startMs", 0))
            previous_word_end = int(previous.get("endMs", 0))
            if previous_word_end > previous_start:
                previous_end = previous_word_end
        next_start = None
        if end_word + 1 < len(words):
            following = words[end_word + 1]
            following_start = int(following.get("startMs", 0))
            following_end = int(following.get("endMs", 0))
            if following_end > following_start:
                next_start = following_start
        cut_start = max(previous_end, start - FILLER_EDGE_PAD_MS)
        cut_end = end + FILLER_EDGE_PAD_MS
        if next_start is not None:
            cut_end = min(cut_end, next_start)
        if cut_end > cut_start:
            deletes.append((cut_start, cut_end))
            applied_count[0] += 1
    return deletes


def _complement_keep_ranges(deletes: List[Tuple[int, int]], duration_ms: int
                            ) -> Tuple[List[Dict], int]:
    keep: List[Tuple[int, int]] = []
    cursor = 0
    for delete_start, delete_end in _merge_ranges(deletes):
        start = max(0, min(delete_start, duration_ms))
        end = max(0, min(delete_end, duration_ms))
        if end <= cursor:
            continue
        if start > cursor:
            keep_end = min(start, duration_ms)
            if keep_end > cursor:
                keep.append((cursor, keep_end))
        cursor = max(cursor, end)
    if cursor < duration_ms:
        keep.append((cursor, duration_ms))

    filtered: List[Dict] = []
    kept_ms = 0
    for start, end in keep:
        if end - start >= MIN_KEEP_MS:
            filtered.append({"startMs": start, "endMs": end})
            kept_ms += end - start
    return filtered, max(0, duration_ms - kept_ms)


def build_trim_keep_ranges(speech: Dict, filler_cuts: List[Dict],
                           duration_ms: int) -> Tuple[List[Dict], Dict]:
    """返回 (保留区间, TrimStats)。"""
    stats = {
        "fillerCount": 0,
        "silenceCount": 0,
        "removedMs": 0,
        "sourceDurationMs": duration_ms,
        "outputDurationMs": 0,
        "keepRangeCount": 0,
        "fillerCutsRejected": False,
    }
    if duration_ms <= 0:
        return [], stats

    speech_ranges = _speech_ranges(speech, duration_ms)
    if not speech_ranges:
        return [], stats

    silence_deletes = _silence_delete_ranges(speech_ranges, duration_ms)
    words = flatten_speech_words(speech)
    applied = [0]
    filler_deletes = _filler_delete_ranges(words, filler_cuts, applied)

    filler_rejected = False
    if (
        filler_deletes
        and _union_duration(filler_deletes) > int(duration_ms * MAX_FILLER_RATIO)
    ):
        filler_deletes = []
        applied[0] = 0
        filler_rejected = True

    deletes = silence_deletes + filler_deletes
    keep, removed_ms = _complement_keep_ranges(deletes, duration_ms)
    keep_duration = sum(item["endMs"] - item["startMs"] for item in keep)

    if not keep or keep_duration < 500:
        stats["outputDurationMs"] = duration_ms
        return [], stats

    stats["fillerCount"] = applied[0]
    stats["silenceCount"] = len(silence_deletes)
    stats["removedMs"] = removed_ms
    stats["outputDurationMs"] = keep_duration
    stats["keepRangeCount"] = len(keep)
    stats["fillerCutsRejected"] = filler_rejected
    return keep, stats
