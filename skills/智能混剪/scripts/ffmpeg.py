"""ffmpeg 封装：与 LiveMix/src/media/FfmpegUtils.cpp 逐参数对齐。

智能混剪用到的能力：
- 多段 TTS 音频按顺序拼接成一条 24kHz 单声道 MP3；
- 指定时间点抽帧（场景镜头关键帧）与成片预览帧；
- 图片按画布等比铺满并居中裁剪；视频截取指定时长后缩放裁剪并循环；
- 读取成片编码。
"""

from __future__ import annotations

import os
import subprocess
from typing import List, Sequence

import locator
import probe


class FfmpegError(RuntimeError):
    pass


def run_ffmpeg(args: List[str], timeout_ms: int,
               ffmpeg_configured: str = "") -> None:
    ffmpeg = locator.ffmpeg_path(ffmpeg_configured)
    if not ffmpeg:
        raise FfmpegError(
            "未找到 ffmpeg，请安装后重试，或设置 LIVEMIX_FFMPEG_DIR。"
        )
    try:
        completed = subprocess.run(
            [ffmpeg, *args], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            timeout=max(1.0, timeout_ms / 1000.0), check=False,
        )
    except subprocess.TimeoutExpired:
        raise FfmpegError("ffmpeg 执行超时。")
    except OSError as error:
        raise FfmpegError(f"无法启动 ffmpeg：{error}")
    if completed.returncode != 0:
        text = completed.stderr.decode("utf-8", errors="replace").strip()
        raise FfmpegError(text[-800:] or "ffmpeg 执行失败。")


def run_ffmpeg_bytes(args: List[str], timeout_ms: int,
                     ffmpeg_configured: str = "") -> bytes:
    """执行 ffmpeg 并读取 stdout（用于取原始像素与关键帧数据）。"""
    ffmpeg = locator.ffmpeg_path(ffmpeg_configured)
    if not ffmpeg:
        raise FfmpegError("未找到 ffmpeg，请安装后重试。")
    try:
        completed = subprocess.run(
            [ffmpeg, *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            timeout=max(1.0, timeout_ms / 1000.0), check=False,
        )
    except subprocess.TimeoutExpired:
        raise FfmpegError("ffmpeg 执行超时。")
    except OSError as error:
        raise FfmpegError(f"无法启动 ffmpeg：{error}")
    if completed.returncode != 0:
        text = completed.stderr.decode("utf-8", errors="replace").strip()
        raise FfmpegError(text[-800:] or "ffmpeg 执行失败。")
    return completed.stdout


def _concat_audio(parts: Sequence[str], output_path: str,
                  ffmpeg_configured: str = "") -> None:
    if not parts:
        raise FfmpegError("没有可拼接的音频片段。")
    if len(parts) == 1:
        if os.path.abspath(parts[0]) == os.path.abspath(output_path):
            return
        try:
            os.makedirs(os.path.dirname(os.path.abspath(output_path)) or ".",
                        exist_ok=True)
            with open(parts[0], "rb") as source:
                payload = source.read()
            with open(output_path, "wb") as target:
                target.write(payload)
        except OSError as error:
            raise FfmpegError(f"音频复制失败：{error}")
        return
    os.makedirs(os.path.dirname(os.path.abspath(output_path)) or ".",
                exist_ok=True)
    args: List[str] = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
    ]
    for part in parts:
        args += ["-i", part]
    filter_text = "".join(f"[{index}:a]" for index in range(len(parts)))
    filter_text += f"concat=n={len(parts)}:v=0:a=1[out]"
    args += [
        "-filter_complex", filter_text,
        "-map", "[out]",
        "-c:a", "libmp3lame",
        "-b:a", "128k",
        "-ar", "24000",
        "-ac", "1",
        output_path,
    ]
    run_ffmpeg(args, 10 * 60 * 1000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("音频拼接失败，未生成有效文件。")


def concat_audio(parts: Sequence[str], output_path: str,
                 ffmpeg_configured: str = "") -> None:
    _concat_audio(parts, output_path, ffmpeg_configured)


def extract_frame_at(video_path: str, position_ms: int, output_path: str,
                     ffmpeg_configured: str = "") -> None:
    """在视频指定时间点抽一帧 JPG（最长边 640）。"""
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-ss", f"{max(0, int(position_ms)) / 1000.0:.3f}",
        "-i", video_path,
        "-frames:v", "1",
        "-vf", "scale='min(640,iw)':-2",
        "-q:v", "3",
        output_path,
    ]
    run_ffmpeg(args, 60000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("关键帧抽取失败。")


def extract_thumbnail(video_path: str, position_ms: int, output_path: str,
                      ffmpeg_configured: str = "") -> None:
    """成片预览：指定秒数的一帧，640 宽。"""
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-ss", f"{max(0, int(position_ms)) / 1000.0:.3f}",
        "-i", video_path,
        "-frames:v", "1",
        "-vf", "scale=640:-2",
        output_path,
    ]
    run_ffmpeg(args, 30000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("预览帧抽取失败。")


def prepare_canvas_image(input_path: str, width: int, height: int,
                         output_path: str, ffmpeg_configured: str = "") -> None:
    """等比铺满画布 + 居中裁剪，保存为 JPG。"""
    if width <= 0 or height <= 0:
        raise FfmpegError("画布尺寸无效。")
    if not os.path.isfile(input_path):
        raise FfmpegError(f"无法读取图片：{os.path.basename(input_path)}")
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    filter_text = (
        f"scale={width}:{height}:force_original_aspect_ratio=increase,"
        f"crop={width}:{height}"
    )
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-i", input_path,
        "-vf", filter_text,
        "-frames:v", "1",
        "-q:v", "2",
        output_path,
    ]
    run_ffmpeg(args, 120000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError(f"无法保存画布图片：{output_path}")


def prepare_canvas_video(input_path: str, source_in_ms: int, duration_ms: int,
                         width: int, height: int, fps: int,
                         output_path: str, ffmpeg_configured: str = "") -> None:
    """截取视频指定时长并缩放/裁剪成画布尺寸；素材短时循环。"""
    if duration_ms <= 0 or width <= 0 or height <= 0:
        raise FfmpegError("视频片段参数无效。")
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    fps_value = max(1, min(60, int(fps)))
    filter_text = (
        f"scale={width}:{height}:force_original_aspect_ratio=increase,"
        f"crop={width}:{height},fps={fps_value}"
    )
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-stream_loop", "-1",
        "-i", input_path,
        "-ss", f"{max(0, int(source_in_ms)) / 1000.0:.3f}",
        "-t", f"{int(duration_ms) / 1000.0:.3f}",
        "-an",
        "-vf", filter_text,
        "-c:v", "libx264", "-preset", "veryfast", "-crf", "20",
        "-pix_fmt", "yuv420p",
        "-movflags", "+faststart",
        output_path,
    ]
    run_ffmpeg(args, 10 * 60 * 1000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("视频预处理失败，未生成有效文件。")


def video_codec_name(path: str, ffmpeg_configured: str = "") -> str:
    return probe.video_codec_name(path, ffmpeg_configured=ffmpeg_configured)
