"""ffprobe 封装：读取视频/图片尺寸、时长与音频参数。"""

from __future__ import annotations

import json
import os
import subprocess
from typing import Any, Dict, List, Optional, Tuple

import locator


def probe_json(file_path: str, timeout_seconds: float = 30,
               ffmpeg_configured: str = "") -> Optional[Dict[str, Any]]:
    ffprobe = locator.ffprobe_path(ffmpeg_configured)
    if not ffprobe or not os.path.isfile(file_path):
        return None
    args = [
        ffprobe, "-v", "error", "-print_format", "json",
        "-show_format", "-show_streams", file_path,
    ]
    try:
        completed = subprocess.run(
            args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            timeout=timeout_seconds, check=False,
        )
    except (subprocess.TimeoutExpired, OSError):
        return None
    if completed.returncode != 0:
        return None
    try:
        root = json.loads(completed.stdout.decode("utf-8", errors="replace"))
    except ValueError:
        return None
    return root if isinstance(root, dict) else None


def _streams(root: Optional[Dict[str, Any]]) -> List[Dict[str, Any]]:
    if not isinstance(root, dict):
        return []
    values = root.get("streams")
    return [value for value in values if isinstance(value, dict)] if isinstance(values, list) else []


def _is_attached_pic(stream: Dict[str, Any]) -> bool:
    disposition = stream.get("disposition")
    if not isinstance(disposition, dict):
        return False
    try:
        return int(disposition.get("attached_pic", 0) or 0) == 1
    except (TypeError, ValueError):
        return False


def video_size(file_path: str, ffmpeg_configured: str = "") -> Optional[Tuple[int, int]]:
    """第一条真实视频流的宽高（忽略 attached_pic 封面图）。"""
    root = probe_json(file_path, ffmpeg_configured=ffmpeg_configured)
    for stream in _streams(root):
        if stream.get("codec_type") != "video" or _is_attached_pic(stream):
            continue
        try:
            width = int(stream.get("width", 0) or 0)
            height = int(stream.get("height", 0) or 0)
        except (TypeError, ValueError):
            continue
        if width > 0 and height > 0:
            return width, height
    return None


def image_size(file_path: str, ffmpeg_configured: str = "") -> Optional[Tuple[int, int]]:
    """图片尺寸；ffprobe 把图片也报告为 video 流。"""
    root = probe_json(file_path, ffmpeg_configured=ffmpeg_configured)
    for stream in _streams(root):
        if stream.get("codec_type") != "video":
            continue
        try:
            width = int(stream.get("width", 0) or 0)
            height = int(stream.get("height", 0) or 0)
        except (TypeError, ValueError):
            continue
        if width > 0 and height > 0:
            return width, height
    return None


def media_duration_ms(file_path: str, timeout_seconds: float = 30,
                      ffmpeg_configured: str = "") -> Optional[int]:
    """对应 FfmpegUtils::mediaDurationMs；失败返回 None。"""
    ffprobe = locator.ffprobe_path(ffmpeg_configured)
    if not ffprobe:
        return None
    args = [
        ffprobe, "-v", "error", "-show_entries", "format=duration",
        "-of", "default=nw=1:nk=1", file_path,
    ]
    try:
        completed = subprocess.run(
            args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            timeout=timeout_seconds, check=False,
        )
    except (subprocess.TimeoutExpired, OSError):
        return None
    if completed.returncode != 0:
        return None
    try:
        seconds = float(completed.stdout.decode("ascii", errors="ignore").strip())
    except ValueError:
        return None
    if seconds <= 0:
        return None
    return int(seconds * 1000.0 + 0.5)


def audio_stream_info(file_path: str, ffmpeg_configured: str = ""
                      ) -> Optional[Tuple[int, int]]:
    """返回 (sample_rate, channels)；对应 FfmpegUtils::audioStreamInfo。"""
    ffprobe = locator.ffprobe_path(ffmpeg_configured)
    if not ffprobe:
        return None
    args = [
        ffprobe, "-v", "error", "-select_streams", "a:0",
        "-show_entries", "stream=sample_rate,channels",
        "-of", "csv=p=0", file_path,
    ]
    try:
        completed = subprocess.run(
            args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            timeout=15, check=False,
        )
    except (subprocess.TimeoutExpired, OSError):
        return None
    if completed.returncode != 0:
        return None
    fields = completed.stdout.decode("ascii", errors="ignore").strip().split(",")
    try:
        sample_rate = int(fields[0].strip())
        channels = int(fields[1].strip())
    except (IndexError, ValueError):
        return None
    if sample_rate <= 0 or channels <= 0:
        return None
    return sample_rate, channels


def video_codec_name(file_path: str, ffmpeg_configured: str = "") -> str:
    ffprobe = locator.ffprobe_path(ffmpeg_configured)
    if not ffprobe or not file_path:
        return ""
    args = [
        ffprobe, "-v", "error", "-select_streams", "v:0",
        "-show_entries", "stream=codec_name",
        "-of", "default=nw=1:nk=1", file_path,
    ]
    try:
        completed = subprocess.run(
            args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            timeout=15, check=False,
        )
    except (subprocess.TimeoutExpired, OSError):
        return ""
    if completed.returncode != 0:
        return ""
    codec = completed.stdout.decode("ascii", errors="ignore").strip().lower()
    if codec == "h264":
        return "H.264"
    if codec in ("hevc", "h265"):
        return "H.265"
    if codec == "av1":
        return "AV1"
    return codec.upper() if codec else ""
