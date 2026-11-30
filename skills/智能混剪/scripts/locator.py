"""ffmpeg / ffprobe 定位（对应 FfmpegLocator）。"""

from __future__ import annotations

import os
import shutil
import sys
from typing import Optional


def _executable_name(base: str) -> str:
    return base + ".exe" if sys.platform.startswith("win") else base


def _is_executable(path: str) -> bool:
    return bool(path) and os.path.isfile(path) and os.access(path, os.X_OK)


def resolve(base_name: str, configured_path: str = "") -> str:
    """按客户端优先级查找可执行文件。

    1. 配置中的 ffmpegPath（仅当它本身就是可执行文件）；
    2. LIVEMIX_FFMPEG_DIR 环境变量；
    3. 脚本目录旁的 ffmpeg/ 与当前工作目录；
    4. PATH；
    5. macOS Homebrew 常见目录。
    """
    name = _executable_name(base_name)
    configured = (configured_path or "").strip()
    if configured:
        # 配置项可能指向 ffmpeg 可执行文件，也可能指向其所在目录。
        if os.path.isdir(configured):
            candidate = os.path.join(configured, name)
            if _is_executable(candidate):
                return os.path.realpath(candidate)
        elif _is_executable(configured):
            if os.path.basename(configured).lower() == name.lower():
                return os.path.abspath(configured)
            sibling = os.path.join(os.path.dirname(configured), name)
            if _is_executable(sibling):
                return os.path.realpath(sibling)

    candidates = []
    override_dir = os.environ.get("LIVEMIX_FFMPEG_DIR", "").strip()
    if override_dir:
        candidates.append(os.path.join(override_dir, name))

    script_dir = os.path.dirname(os.path.abspath(__file__))
    candidates.append(os.path.join(script_dir, "ffmpeg", name))
    candidates.append(os.path.join(os.getcwd(), name))

    found = shutil.which(base_name)
    if found:
        candidates.append(found)

    if sys.platform == "darwin":
        candidates.append(os.path.join("/opt/homebrew/bin", name))
        candidates.append(os.path.join("/usr/local/bin", name))

    for candidate in candidates:
        if _is_executable(candidate):
            return os.path.realpath(candidate)
    return ""


def ffmpeg_path(configured_path: str = "") -> str:
    return resolve("ffmpeg", configured_path)


def ffprobe_path(configured_path: str = "") -> str:
    return resolve("ffprobe", configured_path)


def ffmpeg_dir(configured_path: str = "") -> Optional[str]:
    path = ffmpeg_path(configured_path)
    return os.path.dirname(path) if path else None
