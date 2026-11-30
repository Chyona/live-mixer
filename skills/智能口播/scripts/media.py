"""本地媒体工具：素材探测、关键帧、画面特征与画布预处理。

对应 LiveMix/src/oral/OralMediaUtils.cpp。
"""

from __future__ import annotations

import array
import base64
import os
import struct
import sys
from typing import Any, Dict, List, Optional, Tuple

import ffmpeg
import probe
import util


def probe_image(path: str, ffmpeg_configured: str = "") -> Optional[Tuple[int, int]]:
    return probe.image_size(path, ffmpeg_configured=ffmpeg_configured)


def probe_video(path: str, ffmpeg_configured: str = ""
                ) -> Optional[Tuple[int, int, int]]:
    """返回 (width, height, duration_ms)；读取失败返回 None。"""
    size = probe.video_size(path, ffmpeg_configured=ffmpeg_configured)
    duration = probe.media_duration_ms(path, ffmpeg_configured=ffmpeg_configured)
    if not size or not duration or duration <= 0:
        return None
    return size[0], size[1], duration


def extract_keyframes(path: str, kind: str, duration_ms: int,
                      work_dir: str, ffmpeg_configured: str = ""
                      ) -> List[str]:
    """图片直接返回原路径；视频抽取 15% / 50% / 85% 三帧（640 宽）。"""
    if kind != "video":
        return [path]
    os.makedirs(work_dir, exist_ok=True)
    base = util.sanitize_file_component(
        os.path.splitext(os.path.basename(path))[0], 24
    )
    frames: List[str] = []
    for index, ratio in enumerate((0.15, 0.5, 0.85)):
        position = max(0, util.qt_round(duration_ms * ratio))
        output = os.path.join(work_dir, f"frame_{base}_{index}.jpg")
        try:
            ffmpeg.extract_thumbnail(path, position, output,
                                     ffmpeg_configured=ffmpeg_configured)
        except ffmpeg.FfmpegError:
            continue
        if os.path.isfile(output) and os.path.getsize(output) > 0:
            frames.append(output)
    return frames


def _scaled_sample_size(width: int, height: int) -> Tuple[int, int]:
    """对应 QSize::scale(64, 64, KeepAspectRatio)：最长边 64，整数向下取整。"""
    if width <= 0 or height <= 0:
        return 0, 0
    if width > height:
        return 64, max(1, (64 * height) // width)
    return max(1, (64 * width) // height), 64


def _load_rgb_image(path: str, ffmpeg_configured: str = ""
                    ) -> Optional[Tuple[int, int, bytes]]:
    size = probe.image_size(path, ffmpeg_configured=ffmpeg_configured)
    if not size:
        return None
    target_width, target_height = _scaled_sample_size(size[0], size[1])
    if target_width <= 0 or target_height <= 0:
        return None
    try:
        data = ffmpeg.run_ffmpeg_bytes(
            [
                "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
                "-i", path,
                "-frames:v", "1",
                "-vf", f"scale={target_width}:{target_height}",
                "-pix_fmt", "rgb24", "-f", "rawvideo", "-",
            ],
            30000,
            ffmpeg_configured=ffmpeg_configured,
        )
    except ffmpeg.FfmpegError:
        return None
    expected = target_width * target_height * 3
    if len(data) < expected:
        return None
    return target_width, target_height, data[:expected]


def _luma(red: int, green: int, blue: int) -> float:
    return (0.2126 * red + 0.7152 * green + 0.0722 * blue) / 255.0


def _hsv_saturation(red: int, green: int, blue: int) -> float:
    maximum = max(red, green, blue)
    minimum = min(red, green, blue)
    if maximum <= 0:
        return 0.0
    return (maximum - minimum) / float(maximum)


def _features_from_images(images: List[Tuple[int, int, bytes]]) -> Dict[str, object]:
    features: Dict[str, object] = {
        "dominantColor1": "#000000",
        "dominantColor2": "#000000",
        "dominantColor3": "#000000",
        "brightness": 0.0,
        "saturation": 0.0,
        "contrast": 0.0,
        "detail": 0.0,
        "motion": 0.0,
        "keyframeCount": len(images),
    }
    if not images:
        return features
    width, height, data = images[0]
    if width <= 0 or height <= 0 or len(data) < width * height * 3:
        return features

    luma_sum = 0.0
    saturation_sum = 0.0
    luma_square_sum = 0.0
    gradient_sum = 0.0
    count = 0
    buckets: Dict[int, int] = {}

    for y in range(height):
        row = y * width * 3
        for x in range(width):
            offset = row + x * 3
            red, green, blue = data[offset], data[offset + 1], data[offset + 2]
            luma = _luma(red, green, blue)
            luma_sum += luma
            luma_square_sum += luma * luma
            saturation_sum += _hsv_saturation(red, green, blue)
            count += 1
            if x + 1 < width:
                next_offset = offset + 3
                gradient_sum += abs(
                    luma - _luma(data[next_offset], data[next_offset + 1],
                                 data[next_offset + 2])
                )
            if (x + y) % 4 == 0:
                key = (((red >> 5) << 5) << 16) | (((green >> 5) << 5) << 8) | (
                    (blue >> 5) << 5
                )
                buckets[key] = buckets.get(key, 0) + 1

    if count > 0:
        mean = luma_sum / count
        features["brightness"] = util.clamp(mean, 0.0, 1.0)
        features["saturation"] = util.clamp(saturation_sum / count, 0.0, 1.0)
        variance = max(0.0, luma_square_sum / count - mean * mean)
        features["contrast"] = util.clamp(variance ** 0.5, 0.0, 1.0)
        features["detail"] = util.clamp(gradient_sum / count * 4.0, 0.0, 1.0)

    sorted_colors = sorted(buckets.items(), key=lambda item: item[1], reverse=True)
    colors: List[str] = []
    for key, _count in sorted_colors:
        hex_value = f"#{key:06x}"
        if hex_value not in colors:
            colors.append(hex_value)
        if len(colors) >= 3:
            break
    while len(colors) < 3:
        colors.append("#000000")
    features["dominantColor1"] = colors[0]
    features["dominantColor2"] = colors[1]
    features["dominantColor3"] = colors[2]

    if len(images) > 1:
        second_width, second_height, second = images[1]
        if second_width == width and second_height == height and len(second) >= width * height * 3:
            diff_sum = 0.0
            diff_count = 0
            for y in range(0, height, 2):
                row = y * width * 3
                for x in range(0, width, 2):
                    offset = row + x * 3
                    a_red, a_green, a_blue = data[offset], data[offset + 1], data[offset + 2]
                    b_red, b_green, b_blue = (
                        second[offset], second[offset + 1], second[offset + 2]
                    )
                    diff_sum += (
                        abs(a_red - b_red) + abs(a_green - b_green)
                        + abs(a_blue - b_blue)
                    ) / (3.0 * 255.0)
                    diff_count += 1
            if diff_count > 0:
                features["motion"] = util.clamp(
                    diff_sum / diff_count * 3.0, 0.0, 1.0
                )
    return features


def analyze_visual_features(frames: List[str], is_video: bool,
                            ffmpeg_configured: str = "") -> Dict[str, object]:
    images: List[Tuple[int, int, bytes]] = []
    for frame in frames:
        loaded = _load_rgb_image(frame, ffmpeg_configured=ffmpeg_configured)
        if loaded:
            images.append(loaded)
        if len(images) >= 2 and is_video:
            # 视频只需要两帧计算运动量。
            break
    return _features_from_images(images)


def image_data_url(path: str, ffmpeg_configured: str = "") -> str:
    """把关键帧压缩成 data URL：最长边 ≤512，JPEG 质量约 72。"""
    size = probe.image_size(path, ffmpeg_configured=ffmpeg_configured)
    if not size:
        return ""
    width, height = size
    if max(width, height) > 512:
        if width > height:
            target_width = 512
            target_height = max(1, (512 * height) // width)
        else:
            target_height = 512
            target_width = max(1, (512 * width) // height)
        scale_filter = f"scale={target_width}:{target_height}"
    else:
        scale_filter = "null"
    try:
        data = ffmpeg.run_ffmpeg_bytes(
            [
                "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
                "-i", path,
                "-frames:v", "1",
                "-vf", scale_filter,
                "-q:v", "5",
                "-f", "image2pipe", "-vcodec", "mjpeg", "-",
            ],
            30000,
            ffmpeg_configured=ffmpeg_configured,
        )
    except ffmpeg.FfmpegError:
        return ""
    if not data:
        return ""
    return "data:image/jpeg;base64," + base64.b64encode(data).decode("ascii")


def prepare_canvas_image(input_path: str, width: int, height: int,
                         output_path: str, ffmpeg_configured: str = "") -> None:
    ffmpeg.prepare_canvas_image(
        input_path, width, height, output_path,
        ffmpeg_configured=ffmpeg_configured,
    )


def prepare_canvas_video(input_path: str, source_in_ms: int, duration_ms: int,
                         width: int, height: int, fps: int,
                         output_path: str, ffmpeg_configured: str = "") -> None:
    ffmpeg.prepare_canvas_video(
        input_path, source_in_ms, duration_ms, width, height, fps,
        output_path, ffmpeg_configured=ffmpeg_configured,
    )


def extract_first_frame(video_path: str, output_path: str,
                        ffmpeg_configured: str = "") -> None:
    ffmpeg.extract_first_frame(
        video_path, output_path, ffmpeg_configured=ffmpeg_configured
    )


def cover_scale(source_width: int, source_height: int,
                canvas_width: int, canvas_height: int) -> float:
    if source_width <= 0 or source_height <= 0 or canvas_width <= 0 or canvas_height <= 0:
        return 1.0
    return max(float(canvas_width) / source_width,
               float(canvas_height) / source_height)


def video_codec_name(path: str, ffmpeg_configured: str = "") -> str:
    return probe.video_codec_name(path, ffmpeg_configured=ffmpeg_configured)


def _read_f32_samples(path: str) -> Tuple[array.array, int]:
    """读 f32le PCM；用 array 紧凑存储，避免整段样本变成 Python float 列表。"""
    with open(path, "rb") as handle:
        data = handle.read()
    samples = array.array("f")
    samples.frombytes(data[: len(data) - (len(data) % 4)])
    if sys.byteorder != "little":
        samples.byteswap()
    return samples, len(samples)


def _write_f32_samples(path: str, samples: Any) -> None:
    if isinstance(samples, array.array):
        output = samples
        if sys.byteorder != "little":
            output = array.array("f", samples)
            output.byteswap()
        with open(path, "wb") as handle:
            handle.write(output.tobytes())
        return
    with open(path, "wb") as handle:
        for start in range(0, len(samples), 65536):
            chunk = samples[start:start + 65536]
            handle.write(struct.pack(f"<{len(chunk)}f", *chunk))


def apply_denoise(source_path: str, raw_input_path: str,
                  raw_output_path: str, strength: float, sample_rate: int,
                  channels: int, ffmpeg_configured: str = "") -> None:
    """读取 f32le、按声道降噪、写回 f32le（供 pipeline 调用）。"""
    import denoise

    raw_bytes = os.path.getsize(raw_input_path) if os.path.isfile(raw_input_path) else 0
    bytes_per_frame = 4 * channels
    if raw_bytes <= 0 or bytes_per_frame <= 0 or raw_bytes % bytes_per_frame != 0:
        raise RuntimeError("降噪音频数据格式异常。")
    samples, sample_count = _read_f32_samples(raw_input_path)
    if sample_count <= 0 or sample_count % channels != 0:
        raise RuntimeError("降噪音频数据格式异常。")
    frames = sample_count // channels
    processed = denoise.process(samples, frames, channels, strength)
    _write_f32_samples(raw_output_path, processed)
