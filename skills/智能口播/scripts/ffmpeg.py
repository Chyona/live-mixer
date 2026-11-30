"""ffmpeg 封装：与 LiveMix/src/media/FfmpegUtils.cpp 逐参数对齐。

智能口播用到的能力：
- 提取 16kHz 单声道 MP3（与源视频等长，供 ASR 使用）；
- 按保留区间一次性 select/aselect 裁剪拼接（剪气口）；
- 提取首帧 / 关键帧 / 成片预览帧；
- 图片按画布等比铺满并居中裁剪；视频按画布缩放裁剪并循环；
- 降噪阶段解码 / 封装 f32le 人声音轨。
"""

from __future__ import annotations

import os
import subprocess
from typing import List, Sequence, Tuple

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
    command = [ffmpeg, *args]
    try:
        completed = subprocess.run(
            command, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            timeout=max(1.0, timeout_ms / 1000.0), check=False,
        )
    except subprocess.TimeoutExpired:
        raise FfmpegError("ffmpeg 执行超时。")
    except OSError as error:
        raise FfmpegError(f"无法启动 ffmpeg：{error}")
    if completed.returncode != 0:
        text = completed.stderr.decode("utf-8", errors="replace").strip()
        if not text:
            text = "ffmpeg 执行失败。"
        raise FfmpegError(text[-800:])


def run_ffmpeg_bytes(args: List[str], timeout_ms: int,
                     ffmpeg_configured: str = "") -> bytes:
    """执行 ffmpeg 并读取 stdout（用于取原始像素）。"""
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


def extract_mp3(input_path: str, output_path: str,
                ffmpeg_configured: str = "") -> None:
    """提取 16kHz 单声道 64kbps MP3，并保证与源视频等长。"""
    if not os.path.isfile(input_path):
        raise FfmpegError(f"源文件不存在：{input_path}")
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)

    target_duration_ms = probe.media_duration_ms(
        input_path, ffmpeg_configured=ffmpeg_configured
    )
    has_duration = bool(target_duration_ms and target_duration_ms > 0)

    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-i", input_path, "-map", "0:a:0",
    ]
    if has_duration:
        args += [
            "-af", "aresample=async=1:first_pts=0,apad",
            "-t", f"{target_duration_ms / 1000.0:.3f}",
        ]
    else:
        args += ["-af", "aresample=async=1:first_pts=0"]
    args += [
        "-ac", "1", "-ar", "16000",
        "-c:a", "libmp3lame", "-b:a", "64k",
        output_path,
    ]
    run_ffmpeg(args, 30 * 60 * 1000, ffmpeg_configured)

    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("音频提取失败，未生成有效文件。")

    if has_duration:
        output_duration_ms = probe.media_duration_ms(
            output_path, ffmpeg_configured=ffmpeg_configured
        )
        if output_duration_ms:
            difference = abs(output_duration_ms - target_duration_ms)
            if difference > 500:
                raise FfmpegError(
                    f"音频时长与源视频不一致（源 {target_duration_ms}ms，"
                    f"音频 {output_duration_ms}ms）。"
                )
            if difference > 100:
                print(
                    f"[warn] 提取的 MP3 与源视频时长相差 {difference}ms",
                    flush=True,
                )


def cut_keep_ranges(input_path: str,
                    ranges: Sequence[Tuple[int, int]],
                    output_path: str,
                    ffmpeg_configured: str = "") -> None:
    """按保留区间裁剪 + 拼接成一条连续视频（与 FfmpegUtils::cutKeepRanges 一致）。"""
    normalized: List[Tuple[int, int]] = []
    for start_ms, end_ms in ranges:
        start = max(0, int(start_ms))
        end = int(end_ms)
        if end > start:
            normalized.append((start, end))
    normalized.sort(key=lambda item: (item[0], item[1]))
    merged: List[Tuple[int, int]] = []
    for start, end in normalized:
        if merged and start <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], end))
        else:
            merged.append((start, end))
    if not merged:
        raise FfmpegError("没有可用的保留区间。")

    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    terms = [
        f"gte(t,{start / 1000.0:.3f})*lt(t,{end / 1000.0:.3f})"
        for start, end in merged
    ]
    expression = "+".join(terms)
    filter_graph = (
        f"[0:v:0]select='{expression}',setpts=N/FRAME_RATE/TB[v];"
        f"[0:a:0]aselect='{expression}',asetpts=N/SR/TB[a]"
    )
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-i", input_path,
        "-filter_complex", filter_graph,
        "-map", "[v]", "-map", "[a]",
        "-c:v", "libx264", "-preset", "veryfast", "-crf", "20",
        "-pix_fmt", "yuv420p",
        "-c:a", "aac", "-b:a", "128k",
        "-movflags", "+faststart",
        output_path,
    ]
    run_ffmpeg(args, 30 * 60 * 1000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("视频裁剪拼接失败，未生成有效文件。")


def audio_stream_info(file_path: str, ffmpeg_configured: str = ""
                      ) -> Tuple[int, int]:
    info = probe.audio_stream_info(file_path, ffmpeg_configured=ffmpeg_configured)
    if not info:
        raise FfmpegError("视频没有可处理的音轨。")
    return info


def decode_audio_f32(input_path: str, output_path: str, sample_rate: int,
                     channels: int, ffmpeg_configured: str = "") -> None:
    if sample_rate <= 0 or channels <= 0:
        raise FfmpegError("音频参数无效。")
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-i", input_path,
        "-map", "0:a:0",
        "-af", "aresample=async=1:first_pts=0",
        "-ac", str(channels), "-ar", str(sample_rate),
        "-f", "f32le",
        output_path,
    ]
    run_ffmpeg(args, 30 * 60 * 1000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("音频解码失败，未生成有效数据。")


def mux_audio_f32(video_path: str, raw_audio_path: str, sample_rate: int,
                  channels: int, duration_ms: int, output_path: str,
                  ffmpeg_configured: str = "") -> None:
    if sample_rate <= 0 or channels <= 0:
        raise FfmpegError("音频参数无效。")
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-f", "f32le", "-ar", str(sample_rate), "-ac", str(channels),
        "-i", raw_audio_path,
        "-i", video_path,
        "-map", "0:a:0", "-map", "1:v:0?",
        "-c:v", "copy",
    ]
    if duration_ms > 0:
        args += [
            "-af", f"apad,atrim=start=0:end={duration_ms / 1000.0:.6f}",
        ]
    args += [
        "-c:a", "aac", "-b:a", "192k",
        "-movflags", "+faststart",
        output_path,
    ]
    run_ffmpeg(args, 30 * 60 * 1000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("降噪封装失败，未生成有效文件。")


def extract_first_frame(video_path: str, output_path: str,
                        ffmpeg_configured: str = "") -> None:
    if not os.path.isfile(video_path):
        raise FfmpegError(f"口播视频不存在：{video_path}")
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-ss", "0", "-i", video_path,
        "-frames:v", "1", "-q:v", "2",
        output_path,
    ]
    run_ffmpeg(args, 30000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("口播首帧为空。")


def extract_thumbnail(input_path: str, position_ms: int, output_path: str,
                      ffmpeg_configured: str = "") -> None:
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    seconds = max(0, position_ms) / 1000.0
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-ss", f"{seconds:.3f}", "-i", input_path,
        "-frames:v", "1", "-vf", "scale=640:-2", output_path,
    ]
    run_ffmpeg(args, 30000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("封面截帧失败。")


def extract_poster_frame(video_path: str, output_path: str,
                         ffmpeg_configured: str = "") -> None:
    """结果页预览：成片 0 秒帧，640 宽 PNG。"""
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    args = [
        "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-ss", "0", "-i", video_path,
        "-frames:v", "1", "-vf", "scale=640:-2",
        output_path,
    ]
    run_ffmpeg(args, 30000, ffmpeg_configured)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise FfmpegError("首帧预览生成失败。")


def prepare_canvas_image(input_path: str, width: int, height: int,
                         output_path: str, ffmpeg_configured: str = "") -> None:
    """等比铺满画布 + 居中裁剪，保存为 JPG（质量约 92）。"""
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
    """把视频素材截取指定时长并缩放/裁剪成画布尺寸；素材短时循环。"""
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
        "-ss", f"{max(0, source_in_ms) / 1000.0:.3f}",
        "-t", f"{duration_ms / 1000.0:.3f}",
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


def poster_frame_cache_path(cache_dir: str, video_path: str) -> str:
    """对应 FfmpegUtils::posterFrameCachePath。"""
    try:
        mtime_ms = int(round(os.path.getmtime(video_path) * 1000.0))
    except OSError:
        mtime_ms = 0
    key = f"{os.path.abspath(video_path)}:{mtime_ms}"
    digest = __import__("hashlib").sha1(key.encode("utf-8")).hexdigest()[:16]
    return os.path.join(cache_dir, "previews", f"{digest}-poster.png")
