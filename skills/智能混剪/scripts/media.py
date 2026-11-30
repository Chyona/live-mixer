"""本地媒体工具：素材探测、场景切片、关键帧、画面特征与质量评分。

对应 LiveMix/src/mixcut/MixcutMediaUtils.cpp 与
LiveMix/src/oral/OralMediaUtils.cpp：
- 视频用 scene 滤镜检测场景切换点（缩小到 320 宽加速）；
- 过短镜头合并、超量镜头合并最短板（单视频最多 8 个镜头）；
- 每个镜头抽关键帧与运动参考帧，计算主色 / 亮度 / 饱和度 / 对比度 /
  细节密度 / 运动量；
- 没有大模型结果时，用本地特征给出质量分与标签。
"""

from __future__ import annotations

import base64
import os
import re
import subprocess
from typing import Any, Dict, List, Optional, Tuple

import ffmpeg
import locator
import probe
import util


class MediaError(RuntimeError):
    pass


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


# ----------------------------------------------------------------------
# 场景检测与区间整理
# ----------------------------------------------------------------------

def detect_scene_cuts(video_path: str, duration_ms: int,
                      ffmpeg_configured: str = "") -> List[int]:
    """检测场景切换点，返回素材内绝对毫秒（不含片头片尾 400ms）。

    对应 Mixcut::detectSceneCuts：showinfo 的日志写 stderr，缩小到 320 宽
    再检测可显著加快长素材。
    """
    if not video_path or duration_ms <= 0:
        raise MediaError("场景检测参数无效。")
    ffmpeg_path = locator.ffmpeg_path(ffmpeg_configured)
    if not ffmpeg_path:
        raise MediaError("未找到 ffmpeg，请重新安装应用。")
    args = [
        ffmpeg_path,
        "-hide_banner", "-nostats", "-loglevel", "info",
        "-i", video_path,
        "-an",
        "-vf", "scale=320:-2,select='gt(scene,0.30)',showinfo",
        "-f", "null", "-",
    ]
    timeout_s = max(60.0, min(600.0, duration_ms * 4 / 1000.0 + 30.0))
    try:
        process = subprocess.Popen(
            args, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )
    except OSError as error:
        raise MediaError(f"无法启动 ffmpeg：{error}")
    try:
        _, stderr = process.communicate(timeout=timeout_s)
    except subprocess.TimeoutExpired:
        process.kill()
        try:
            _, stderr = process.communicate(timeout=5)
        except (subprocess.TimeoutExpired, OSError):
            stderr = b""
    log = stderr.decode("utf-8", errors="replace") if stderr else ""
    cuts: List[int] = []
    last = 0
    margin_ms = 400
    for match in re.finditer(r"pts_time:([0-9]+(?:\.[0-9]+)?)", log):
        try:
            seconds = float(match.group(1))
        except ValueError:
            continue
        at_ms = util.qt_round(seconds * 1000.0)
        if at_ms <= margin_ms or at_ms >= duration_ms - margin_ms:
            continue
        # 间隔小于 1.2 秒的切换点大概率是同一场景内的运动，忽略。
        if at_ms - last < 1200:
            continue
        last = at_ms
        cuts.append(at_ms)
    return cuts


def normalize_scene_ranges(cuts: List[int], duration_ms: int,
                           max_clips: int = 8) -> List[Tuple[int, int]]:
    """把按场景切出来的原始区间整理成可剪辑的镜头区间。

    对应 Mixcut::normalizeSceneRanges：
    - 过短镜头（< 1.2 秒）并入相邻镜头；
    - 镜头数超过 maxClips 时合并最短板。
    """
    if duration_ms <= 0:
        return []
    ranges: List[Tuple[int, int]] = []
    start = 0
    for cut in cuts:
        clamped = max(0, min(int(cut), duration_ms))
        if clamped - start >= 600:
            ranges.append((start, clamped))
            start = clamped
    if duration_ms - start >= 200:
        ranges.append((start, duration_ms))
    if not ranges:
        ranges.append((0, duration_ms))

    merged: List[Tuple[int, int]] = []
    for first, second in ranges:
        length = second - first
        if merged and length < 1200:
            merged[-1] = (merged[-1][0], second)
        elif not merged and length < 600 and len(ranges) > 1:
            merged.append((first, second))
        else:
            merged.append((first, second))

    cleaned: List[Tuple[int, int]] = []
    for first, second in merged:
        if second - first <= 0:
            continue
        # 只合并真正重叠的区间；首尾相接的相邻镜头必须保持独立。
        if cleaned and first < cleaned[-1][1]:
            cleaned[-1] = (cleaned[-1][0], max(cleaned[-1][1], second))
        else:
            cleaned.append((first, second))
    if not cleaned:
        cleaned.append((0, duration_ms))

    cap = max(1, int(max_clips))
    while len(cleaned) > cap:
        shortest = 0
        for index in range(1, len(cleaned)):
            if (cleaned[index][1] - cleaned[index][0]
                    < cleaned[shortest][1] - cleaned[shortest][0]):
                shortest = index
        if shortest == 0:
            cleaned[1] = (cleaned[0][0], cleaned[1][1])
            cleaned.pop(0)
        else:
            cleaned[shortest - 1] = (
                cleaned[shortest - 1][0], cleaned[shortest][1]
            )
            cleaned.pop(shortest)
    return cleaned


def extract_frame_at(video_path: str, position_ms: int, output_path: str,
                     ffmpeg_configured: str = "") -> None:
    ffmpeg.extract_frame_at(
        video_path, position_ms, output_path,
        ffmpeg_configured=ffmpeg_configured,
    )


# ----------------------------------------------------------------------
# 画面特征
# ----------------------------------------------------------------------

def _scaled_sample_size(width: int, height: int) -> Tuple[int, int]:
    """对应 QSize::scale(64, 64, KeepAspectRatio)：最长边 64。"""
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


def _features_from_images(images: List[Tuple[int, int, bytes]]
                          ) -> Dict[str, Any]:
    features: Dict[str, Any] = {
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

    sorted_colors = sorted(buckets.items(), key=lambda item: item[1],
                           reverse=True)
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
                            ffmpeg_configured: str = "") -> Dict[str, Any]:
    images: List[Tuple[int, int, bytes]] = []
    for frame in frames:
        loaded = _load_rgb_image(frame, ffmpeg_configured=ffmpeg_configured)
        if loaded:
            images.append(loaded)
        if len(images) >= 2 and is_video:
            # 视频只需要两帧计算运动量。
            break
    return _features_from_images(images)


def default_visual_features() -> Dict[str, Any]:
    return {
        "dominantColor1": "#000000",
        "dominantColor2": "#000000",
        "dominantColor3": "#000000",
        "brightness": 0.0,
        "saturation": 0.0,
        "contrast": 0.0,
        "detail": 0.0,
        "motion": 0.0,
        "keyframeCount": 0,
    }


def image_data_url(path: str, ffmpeg_configured: str = "") -> str:
    """把关键帧压缩成 data URL：最长边 ≤512，JPEG。"""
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
                "-q:v", "4",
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


# ----------------------------------------------------------------------
# 本地质量分与标签
# ----------------------------------------------------------------------

def local_quality_score(features: Dict[str, Any], width: int, height: int,
                        video: bool) -> int:
    """本地画面质量评分（0–100），大模型不可用时兜底。"""
    brightness = float(features.get("brightness", 0.0) or 0.0)
    detail = float(features.get("detail", 0.0) or 0.0)
    saturation = float(features.get("saturation", 0.0) or 0.0)
    contrast = float(features.get("contrast", 0.0) or 0.0)
    motion = float(features.get("motion", 0.0) or 0.0)

    brightness_penalty = util.clamp(
        abs(brightness - 0.55) - 0.20, 0.0, 1.0
    ) * 55.0
    detail_bonus = util.clamp(detail, 0.0, 1.0) * 28.0
    saturation_bonus = (1.0 - abs(saturation - 0.42)) * 12.0
    contrast_bonus = util.clamp(contrast, 0.0, 1.0) * 8.0
    min_side = min(width, height)
    resolution_bonus = 8.0 if min_side >= 1080 else (4.0 if min_side >= 720 else 0.0)
    motion_bonus = motion * 5.0 if video else 0.0

    score = (42.0 + detail_bonus + saturation_bonus + contrast_bonus
             + resolution_bonus + motion_bonus - brightness_penalty)
    return max(10, min(98, util.qt_round(score)))


def video_codec_name(path: str, ffmpeg_configured: str = "") -> str:
    return probe.video_codec_name(path, ffmpeg_configured=ffmpeg_configured)


def local_scene_tags(file_name: str, kind: str,
                     features: Dict[str, Any]) -> List[str]:
    tags: List[str] = ["视频镜头" if kind == "video" else "图片素材"]
    brightness = float(features.get("brightness", 0.0) or 0.0)
    saturation = float(features.get("saturation", 0.0) or 0.0)
    detail = float(features.get("detail", 0.0) or 0.0)
    motion = float(features.get("motion", 0.0) or 0.0)
    if brightness >= 0.68:
        tags.append("明亮")
    elif brightness <= 0.28:
        tags.append("暗调")
    if saturation >= 0.55:
        tags.append("色彩浓")
    elif saturation <= 0.16:
        tags.append("低饱和")
    if detail >= 0.42:
        tags.append("细节丰富")
    if motion >= 0.30:
        tags.append("动态")

    stem = os.path.splitext(os.path.basename(file_name))[0]
    for part in re.split(r"[_\-\s.]+", stem):
        if len(part) < 2 or len(part) > 12 or part in tags:
            continue
        # 纯数字或版本号不作为标签。
        try:
            if int(part) > 0:
                continue
        except ValueError:
            pass
        tags.append(part)
        if len(tags) >= 6:
            break
    return tags
