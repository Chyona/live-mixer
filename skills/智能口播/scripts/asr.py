"""智能口播语音识别（OpenAI 兼容 /audio/transcriptions）。

对应 LiveMix/src/oral/OralAsrClient.cpp：
- 首选 volc.bigasr.auc_turbo（本地 MP3，multipart file）；
- 未开通时调用方可回退 volc.seedasr.auc（公网 URL）或
  qwen3-asr-flash（本地文件，≤7MB）；
- 解析 segments / utterances / text，统一输出毫秒时间线。
"""

from __future__ import annotations

import os
from typing import Any, Dict, List, Optional, Tuple

import http_client as http
import util

PRIMARY_MODEL = "volc.bigasr.auc_turbo"
FALLBACK_URL_MODEL = "volc.seedasr.auc"
FALLBACK_FILE_MODEL = "qwen3-asr-flash"
ASR_TIMEOUT_SECONDS = 35 * 60


class AsrError(RuntimeError):
    pass


def _transcriptions_url(base_url: str) -> str:
    base = (base_url or "").strip().rstrip("/")
    if not base:
        raise AsrError("API 地址无效。")
    return base + "/audio/transcriptions"


def _error_message(response: http.HttpResponse) -> str:
    payload = response.json if isinstance(response.json, dict) else {}
    error = payload.get("error")
    if isinstance(error, dict):
        message = str(error.get("message", "")).strip()
        if message:
            return message
    message = str(payload.get("message", "")).strip()
    if message:
        return message
    if response.error:
        return response.error
    return f"HTTP {response.status}"


def _seconds_to_ms(value: Any) -> int:
    if isinstance(value, bool):
        return 0
    if isinstance(value, (int, float)):
        return util.qt_round(float(value) * 1000.0)
    if isinstance(value, str):
        try:
            return util.qt_round(float(value) * 1000.0)
        except ValueError:
            return 0
    return 0


def _speaker_id(obj: Dict[str, Any]) -> str:
    for key in ("speaker", "speaker_id", "speakerId", "spk", "channel"):
        value = obj.get(key)
        if isinstance(value, str) and value.strip():
            return value.strip()
        if isinstance(value, (int, float)) and not isinstance(value, bool):
            return str(int(value))
    return ""


def _char_count(text: str) -> int:
    return sum(1 for ch in text if not ch.isspace())


def is_resource_access_error(error: str) -> bool:
    lowered = (error or "").lower()
    return any(
        token in lowered
        for token in (
            "not granted",
            "not_supported",
            "model_not_supported",
            "resource",
            "permission",
            "forbidden",
        )
    )


def parse_transcript(payload: Dict[str, Any]) -> Dict[str, Any]:
    """把 verbose_json 响应解析为 SpeechAnalysis 字典。"""
    language = str(payload.get("language", "zh") or "zh")
    text = str(payload.get("text", "")).strip()

    raw_speakers: List[str] = []
    speakers_value = payload.get("speakers")
    if isinstance(speakers_value, list):
        for value in speakers_value:
            speaker = ""
            if isinstance(value, str):
                speaker = value.strip()
            elif isinstance(value, dict):
                speaker = _speaker_id(value)
            if speaker and speaker not in raw_speakers:
                raw_speakers.append(speaker)

    segments_value = payload.get("segments")
    segments = segments_value if isinstance(segments_value, list) else []
    for value in segments:
        if isinstance(value, dict):
            speaker = _speaker_id(value)
            if speaker and speaker not in raw_speakers:
                raw_speakers.append(speaker)

    sorted_speakers = sorted(raw_speakers)
    speaker_names = {
        raw: f"说话人 {index + 1}" for index, raw in enumerate(sorted_speakers)
    }
    speakers = sorted(speaker_names.values())

    utterances: List[Dict[str, Any]] = []

    def append_utterance(segment: Dict[str, Any]) -> None:
        utterance_text = str(segment.get("text", "")).strip()
        if not utterance_text:
            return
        start_ms = _seconds_to_ms(segment.get("start"))
        end_ms = _seconds_to_ms(segment.get("end"))
        raw_speaker = _speaker_id(segment)
        if raw_speaker:
            speaker = speaker_names.get(raw_speaker, raw_speaker)
        elif speakers:
            speaker = speakers[0]
        else:
            speaker = "说话人 1"
        try:
            confidence = float(segment.get("confidence", -1.0))
        except (TypeError, ValueError):
            confidence = -1.0

        words: List[Dict[str, Any]] = []
        words_value = segment.get("words")
        if isinstance(words_value, list):
            for word_value in words_value:
                if not isinstance(word_value, dict):
                    continue
                word_text = str(
                    word_value.get("word", word_value.get("text", "")) or ""
                ).strip()
                if not word_text:
                    continue
                words.append({
                    "text": word_text,
                    "startMs": _seconds_to_ms(word_value.get("start")),
                    "endMs": _seconds_to_ms(word_value.get("end")),
                })
        if end_ms <= start_ms and words:
            start_ms = int(words[0].get("startMs", 0))
            end_ms = int(words[-1].get("endMs", 0))
        if end_ms <= start_ms:
            end_ms = start_ms + 1000
        utterances.append({
            "text": utterance_text,
            "speaker": speaker,
            "startMs": start_ms,
            "endMs": end_ms,
            "words": words,
            "confidence": confidence,
        })

    for value in segments:
        if isinstance(value, dict):
            append_utterance(value)
    utterances_value = payload.get("utterances")
    if isinstance(utterances_value, list):
        for value in utterances_value:
            if isinstance(value, dict):
                append_utterance(value)

    if not utterances and text:
        utterances.append({
            "text": text,
            "speaker": "说话人 1",
            "startMs": 0,
            "endMs": max(1000, _seconds_to_ms(payload.get("duration"))),
            "words": [],
            "confidence": -1.0,
        })
    if not utterances:
        raise AsrError(
            "语音识别没有返回可用内容，请确认口播视频包含清晰人声。"
        )
    if not speakers:
        speakers = ["说话人 1"]
    if not text:
        text = "\n".join(
            str(utterance.get("text", "")) for utterance in utterances
        )
    duration_ms = max(
        _seconds_to_ms(payload.get("duration")),
        int(utterances[-1].get("endMs", 0)),
    )
    utterances.sort(key=lambda utterance: int(utterance.get("startMs", 0)))
    return {
        "text": text,
        "language": language,
        "durationMs": duration_ms,
        "charCount": _char_count(text),
        "speakers": speakers,
        "utterances": utterances,
    }


def _post_and_parse(url: str, fields: List[Tuple[str, str]], api_key: str,
                    file_path: Optional[str]) -> Dict[str, Any]:
    response = http.post_multipart(
        url,
        fields,
        file_path=file_path,
        file_field="file",
        file_name="upload.mp3" if file_path else None,
        file_mime="audio/mpeg" if file_path else None,
        authorization=f"Bearer {api_key}",
        timeout=ASR_TIMEOUT_SECONDS,
    )
    if not response.is_http_ok or (
        isinstance(response.json, dict) and "error" in response.json
    ):
        raise AsrError(f"语音识别失败：{_error_message(response)}")
    if not isinstance(response.json, dict):
        raise AsrError("语音识别返回格式异常。")
    return parse_transcript(response.json)


def transcribe_with_model(audio_path: str, model: str, gateway_base_url: str,
                          api_key: str) -> Dict[str, Any]:
    if not os.path.isfile(audio_path) or os.path.getsize(audio_path) <= 0:
        raise AsrError(f"待识别音频不存在：{audio_path}")
    if model == FALLBACK_FILE_MODEL and os.path.getsize(audio_path) > 7 * 1024 * 1024:
        raise AsrError(
            "口播音频超过回退模型 7MB 上限，请开通豆包极速版或标准版。"
        )
    if not (api_key or "").strip():
        raise AsrError("ASR 需要 API 密钥，请先在设置中填写。")
    url = _transcriptions_url(gateway_base_url)
    fields = [
        ("model", model),
        ("language", "zh"),
        ("response_format", "verbose_json"),
        ("timestamp_granularities[]", "word"),
    ]
    return _post_and_parse(url, fields, api_key, audio_path)


def transcribe(audio_path: str, gateway_base_url: str,
               api_key: str) -> Dict[str, Any]:
    return transcribe_with_model(
        audio_path, PRIMARY_MODEL, gateway_base_url, api_key
    )


def transcribe_url(audio_url: str, model: str, gateway_base_url: str,
                   api_key: str) -> Dict[str, Any]:
    if not (audio_url or "").strip() or not (api_key or "").strip():
        raise AsrError("ASR 需要音频地址与 API 密钥。")
    url = _transcriptions_url(gateway_base_url)
    fields = [
        ("file_url", audio_url.strip()),
        ("model", model),
        ("language", "zh"),
        ("response_format", "verbose_json"),
        ("timestamp_granularities[]", "word"),
    ]
    return _post_and_parse(url, fields, api_key, None)
