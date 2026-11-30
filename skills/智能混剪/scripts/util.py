"""通用工具：时间、文件名、指纹、哈希与 JSON，语义对齐 LiveMix Qt 客户端。"""

from __future__ import annotations

import hashlib
import json
import math
import os
import tempfile
import time
import unicodedata
from datetime import datetime
from typing import Any


def current_ms() -> int:
    """当前 Unix 毫秒时间戳（对应 QDateTime::currentMSecsSinceEpoch）。"""
    return int(time.time() * 1000)


def qt_round(value: float) -> int:
    """Qt qRound / qRound64 语义：四舍五入，0.5 远离零。"""
    if value >= 0:
        return int(math.floor(value + 0.5))
    return int(math.ceil(value - 0.5))


def clamp(value: float, low: float, high: float) -> float:
    return max(low, min(high, value))


def format_elapsed(milliseconds: int) -> str:
    """对应 StudioData::formatElapsed：MM:SS，分钟可超过 60。"""
    total_seconds = max(0, int(milliseconds)) // 1000
    return f"{total_seconds // 60:02d}:{total_seconds % 60:02d}"


def iso_now() -> str:
    """对应 QDateTime::toString(Qt::ISODate)（本地时间，无毫秒）。"""
    return datetime.now().strftime("%Y-%m-%dT%H:%M:%S")


def utf16_len(text: str) -> int:
    """按 Qt QString（UTF-16 code unit）计算长度；emoji 计 2。"""
    return len(text.encode("utf-16-le", errors="surrogatepass")) // 2


def truncate_utf16(text: str, max_units: int) -> str:
    """对应 QString::left(n)：按 UTF-16 code unit 截断，不留下半个代理对。"""
    if max_units <= 0 or not text:
        return ""
    data = text.encode("utf-16-le", errors="surrogatepass")
    limit = max_units * 2
    if len(data) <= limit:
        return text
    data = data[:limit]
    # 如果正好切在代理对中间，回退一个 code unit，避免产生半个 emoji。
    if len(data) >= 2:
        last_unit = int.from_bytes(data[-2:], "little")
        if 0xD800 <= last_unit <= 0xDBFF:
            data = data[:-2]
    return data.decode("utf-16-le", errors="surrogatepass")


def sanitize_file_component(value: str, max_length: int = 100) -> str:
    """对应 MediaUtils::sanitizeFileComponent。"""
    result = []
    for ch in value:
        if unicodedata.category(ch) == "Cc" or ch in '/\\:*?"<>|%':
            result.append("_")
        else:
            result.append(ch)
    simplified = " ".join("".join(result).split())
    simplified = simplified.lstrip(".")
    if not simplified:
        simplified = "recording"
    return simplified[: max(1, max_length)]


def is_http_url(value: str) -> bool:
    lowered = (value or "").lower()
    return lowered.startswith("http://") or lowered.startswith("https://")


def sha1_hex(text: str) -> str:
    return hashlib.sha1(text.encode("utf-8")).hexdigest()


def file_fingerprint(path: str) -> str:
    """绑定绝对路径、字节数与修改时间毫秒；源文件/素材变化会让缓存失效。"""
    absolute = os.path.abspath(path)
    try:
        stat = os.stat(absolute)
    except OSError:
        return absolute + "|missing"
    mtime_ms = qt_round(stat.st_mtime * 1000.0)
    return f"{absolute}|{stat.st_size}|{mtime_ms}"


def read_json(path: str, default: Any = None) -> Any:
    try:
        with open(path, "r", encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, ValueError):
        return default


def write_json_atomic(path: str, payload: Any, *, indent: int = 4,
                      sort_keys: bool = False) -> None:
    """先写同目录临时文件，再原子改名（对应 QSaveFile）。"""
    directory = os.path.dirname(os.path.abspath(path)) or "."
    os.makedirs(directory, exist_ok=True)
    fd, temp_path = tempfile.mkstemp(prefix=".tmp-", dir=directory)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            json.dump(payload, handle, ensure_ascii=False, indent=indent,
                      sort_keys=sort_keys)
            handle.write("\n")
        os.replace(temp_path, path)
    except Exception:
        try:
            os.unlink(temp_path)
        except OSError:
            pass
        raise


def json_compact(payload: Any) -> str:
    """对应 QJsonDocument::Compact（不转义中文、无空格）。"""
    return json.dumps(payload, ensure_ascii=False, separators=(",", ":"))


def format_file_size(byte_count: int) -> str:
    """对应 OralMediaUtils::formatFileSize。"""
    if byte_count <= 0:
        return "—"
    mb = float(byte_count) / (1024.0 * 1024.0)
    if mb >= 1.0:
        return f"{mb:.1f} MB"
    return f"{float(byte_count) / 1024.0:.0f} KB"


def format_clock(milliseconds: int) -> str:
    """对应 OralLlmClient 的 formatClock：MM:SS。"""
    seconds = max(0, int(milliseconds)) // 1000
    return f"{seconds // 60:02d}:{seconds % 60:02d}"


class Progress:
    """进度输出：写 stderr，避免污染 stdout 的结果 JSON。"""

    def __init__(self, enabled: bool = True) -> None:
        self.enabled = enabled

    def __call__(self, message: str) -> None:
        if self.enabled:
            print(message, file=__import__("sys").stderr, flush=True)

    def stage(self, stage: str, message: str) -> None:
        self(f"[{stage}] {message}")


def remove_file_quietly(path: str) -> None:
    try:
        os.unlink(path)
    except OSError:
        pass


def ensure_dir(path: str) -> bool:
    try:
        os.makedirs(path, exist_ok=True)
        return True
    except OSError:
        return False


def short_hash16(text: str) -> str:
    return sha1_hex(text)[:16]


def optional_float(value: Any, fallback: float = 0.0) -> float:
    try:
        return float(value)
    except (TypeError, ValueError):
        return fallback


def optional_int(value: Any, fallback: int = 0) -> int:
    if isinstance(value, bool):
        return fallback
    try:
        return int(value)
    except (TypeError, ValueError):
        return fallback


def non_empty_string(value: Any, fallback: str = "") -> str:
    if isinstance(value, str):
        text = value.strip()
        if text:
            return text
    return fallback
