"""智能混剪 AI 配音客户端。

对应 LiveMix/src/mixcut/MixcutTtsClient.cpp：
- 走语音网关 POST /v1/audio/speech（OpenAI 兼容），模型固定 seed-tts-2.0；
- 音色为豆包 *_uranus_bigtts 音色；
- 长文案按句子切成不超过 600 字的片段分别合成，再用 ffmpeg 拼成一条 MP3；
- 合成结果按「模型 + 音色 + 文案」缓存在本地，重复混剪不再重复计费。
"""

from __future__ import annotations

import hashlib
import json
import os
import time
from typing import Callable, List, Optional, Tuple

import ffmpeg
import http_client as http
import probe
import util

TTS_MODEL = "seed-tts-2.0"
SPEECH_TIMEOUT_SECONDS = 10 * 60
MAX_CHARS = 600
StatusCallback = Optional[Callable[[str], None]]


class TtsError(RuntimeError):
    pass


def model_name() -> str:
    return TTS_MODEL


def _speech_url(base_url: str) -> str:
    base = (base_url or "").strip().rstrip("/")
    if not base:
        raise TtsError("API 地址无效。")
    return base + "/audio/speech"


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


def voice_matches_model(voice_id: str) -> bool:
    return (voice_id or "").strip().endswith("_uranus_bigtts")


def split_tts_text(text: str, max_chars: int = MAX_CHARS) -> List[str]:
    """对应 Mixcut::splitTtsText：先按句号/问号/感叹号/换行切句，再尽量合并。"""
    limit = max(80, int(max_chars))
    cleaned = (text or "").strip()
    if not cleaned:
        return []
    sentences: List[str] = []
    current: List[str] = []
    for ch in cleaned:
        current.append(ch)
        if ch in "。！？!?；\n":
            sentence = "".join(current).strip()
            if sentence:
                sentences.append(sentence)
            current = []
    tail = "".join(current).strip()
    if tail:
        sentences.append(tail)
    if not sentences:
        sentences.append(cleaned)

    chunks: List[str] = []
    buffer = ""
    for part in sentences:
        if len(part) > limit:
            if buffer:
                chunks.append(buffer)
                buffer = ""
            for start in range(0, len(part), limit):
                piece = part[start:start + limit].strip()
                if piece:
                    chunks.append(piece)
            continue
        if not buffer:
            buffer = part
        elif len(buffer) + len(part) <= limit:
            buffer += part
        else:
            chunks.append(buffer)
            buffer = part
    if buffer:
        chunks.append(buffer)
    return chunks


def _synthesize_chunk(base_url: str, api_key: str, text: str, voice_id: str,
                      output_path: str, on_status: StatusCallback = None) -> None:
    url = _speech_url(base_url)
    payload = {
        "model": TTS_MODEL,
        "voice": voice_id,
        "input": text,
        "response_format": "mp3",
    }
    last_error = ""
    for attempt in range(3):
        if attempt > 0 and on_status:
            on_status(f"配音连接波动，正在重试（{attempt}/2）…")
        response = http.post_json(
            url, payload, authorization=f"Bearer {api_key}",
            timeout=SPEECH_TIMEOUT_SECONDS,
        )
        if response.is_http_ok and response.body:
            trimmed = response.body.strip()
            # 失败时网关返回 JSON 错误体（即便是 HTTP 200），成功时是音频二进制。
            if trimmed.startswith(b"{"):
                try:
                    parsed = json.loads(trimmed.decode("utf-8"))
                except (ValueError, UnicodeDecodeError):
                    parsed = None
                if isinstance(parsed, dict):
                    error = parsed.get("error")
                    if isinstance(error, dict):
                        last_error = str(error.get("message", "")).strip()
                    if not last_error:
                        last_error = str(parsed.get("message", "")).strip()
                    if not last_error:
                        last_error = "配音服务返回了错误。"
            else:
                try:
                    with open(output_path, "wb") as handle:
                        handle.write(response.body)
                except OSError:
                    raise TtsError(f"无法写入配音文件：{output_path}")
                if os.path.getsize(output_path) > 0:
                    return
                last_error = "配音服务返回了空音频。"
        else:
            last_error = _error_message(response)
        retryable = (
            response.status == 429
            or response.status >= 500
            or not response.network_ok
            or "空音频" in last_error
        )
        if not retryable:
            break
        if attempt < 2:
            time.sleep(1.0 * (2 ** attempt))
    raise TtsError(last_error or "配音服务调用失败。")


def synthesize(base_url: str, api_key: str, text: str, voice_id: str,
               cache_dir: str, work_dir: str, ffmpeg_configured: str = "",
               on_status: StatusCallback = None) -> Tuple[str, int]:
    """合成整段配音，返回 (可复用 MP3 路径, 实际时长毫秒)。"""
    script = (text or "").strip()
    if not script:
        raise TtsError("口播文案为空，无法合成配音。")
    if not (api_key or "").strip():
        raise TtsError("配音需要 API 密钥，请先在设置中填写。")
    if not (voice_id or "").strip():
        raise TtsError("请选择配音音色。")
    if not voice_matches_model(voice_id):
        raise TtsError(
            f"音色「{voice_id}」与配音模型 {TTS_MODEL} 不配套，"
            "请在音色库重新选择豆包音色。"
        )
    _speech_url(base_url)

    # 配音按「模型 + 音色 + 文案」缓存：重新混剪同一份文案不重复计费。
    key = hashlib.sha1(
        f"{TTS_MODEL}|{voice_id}|{script}".encode("utf-8")
    ).hexdigest()
    tts_dir = os.path.join(cache_dir, "tts")
    cached_path = os.path.join(tts_dir, f"{key}.mp3")
    cached_duration = (
        probe.media_duration_ms(cached_path, ffmpeg_configured=ffmpeg_configured)
        if os.path.isfile(cached_path) else None
    )
    if cached_duration and cached_duration > 0:
        if on_status:
            on_status("复用已合成的配音，跳过重复合成")
        return cached_path, cached_duration
    try:
        os.makedirs(tts_dir, exist_ok=True)
    except OSError:
        raise TtsError(f"无法创建配音缓存目录：{tts_dir}")

    chunks = split_tts_text(script)
    if not chunks:
        raise TtsError("口播文案没有可合成的文字。")
    part_dir = os.path.join(work_dir, f"tts_{key[:10]}")
    try:
        os.makedirs(part_dir, exist_ok=True)
    except OSError:
        raise TtsError(f"无法创建配音临时目录：{part_dir}")

    parts: List[str] = []
    for index, chunk in enumerate(chunks):
        if on_status:
            on_status(f"正在合成配音 {index + 1}/{len(chunks)}…")
        part_path = os.path.join(part_dir, f"part_{index:03d}.mp3")
        try:
            _synthesize_chunk(
                base_url, api_key, chunk, voice_id, part_path, on_status
            )
        except TtsError as error:
            raise TtsError(f"配音合成失败：{error}")
        parts.append(part_path)

    temp_path = cached_path + ".part.mp3"
    util.remove_file_quietly(temp_path)
    try:
        ffmpeg.concat_audio(
            parts, temp_path, ffmpeg_configured=ffmpeg_configured
        )
    except ffmpeg.FfmpegError as error:
        raise TtsError(f"配音拼接失败：{error}")
    total_duration = probe.media_duration_ms(
        temp_path, ffmpeg_configured=ffmpeg_configured
    )
    if not total_duration or total_duration <= 0:
        util.remove_file_quietly(temp_path)
        raise TtsError("合成的配音无法读取时长，请稍后重试。")
    util.remove_file_quietly(cached_path)
    try:
        os.replace(temp_path, cached_path)
        output_path = cached_path
    except OSError:
        # 缓存目录不可写时仍把本次结果交给流水线使用。
        output_path = temp_path
    return output_path, total_duration
