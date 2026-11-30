"""技能配置：读取客户端 config.json，并给出智能混剪的默认目录。

配置优先级：命令行参数 > 环境变量 > ~/.livemix/config.json > 内置默认值。
智能混剪的内容参数全部使用 LiveMix 客户端默认值，这里只处理服务地址、
密钥、ffmpeg 与输出 / 草稿 / 缓存目录。
"""

from __future__ import annotations

import os
import stat
import sys
from dataclasses import dataclass
from typing import Any, Dict, Optional

import util

DEFAULT_API_URL = "https://api.jcaigc.cn/v1"
DEFAULT_CONFIG_VERSION = 4


def _home() -> str:
    return os.path.expanduser("~")


def _default_movies() -> str:
    # 与 QStandardPaths::MoviesLocation 一致：macOS 用 ~/Movies，
    # Windows / Linux 用 ~/Videos（存在时优先）。
    names = ["Movies", "Videos"] if sys.platform == "darwin" else ["Videos", "Movies"]
    candidates = [os.path.join(_home(), name) for name in names]
    for candidate in candidates:
        if os.path.isdir(candidate):
            return candidate
    return candidates[0]


def _default_cache_root() -> str:
    if sys.platform == "darwin":
        return os.path.join(_home(), "Library", "Caches", "LiveMix")
    if sys.platform.startswith("win"):
        base = os.environ.get("LOCALAPPDATA") or os.path.join(
            _home(), "AppData", "Local"
        )
        return os.path.join(base, "LiveMix", "cache")
    return os.path.join(_home(), ".cache", "livemix")


def default_config_path() -> str:
    override = os.environ.get("LIVEMIX_CONFIG_PATH", "").strip()
    if override:
        return os.path.abspath(os.path.expanduser(override))
    return os.path.join(_home(), ".livemix", "config.json")


def default_output_dir() -> str:
    # 与客户端 MixcutPage 一致：<Movies>/LiveMix/混剪成片。
    return os.path.join(_default_movies(), "LiveMix", "混剪成片")


def default_draft_dir() -> str:
    return os.path.join(_default_movies(), "LiveMix", "CapDraft")


def default_cache_dir() -> str:
    return os.path.join(_default_cache_root(), "mixcut")


@dataclass
class MixcutConfig:
    api_url: str = DEFAULT_API_URL
    api_key: str = ""
    ffmpeg_path: str = ""
    output_dir: str = ""
    draft_dir: str = ""
    cache_dir: str = ""
    config_path: str = ""
    # 客户端「设置 → 成片设置」的全局开关；客户端的默认值全部开启。
    finish_transitions: bool = True
    finish_effects: bool = True
    finish_filters: bool = True
    finish_bgm: bool = True
    finish_sfx: bool = True

    def __post_init__(self) -> None:
        if not self.output_dir:
            self.output_dir = default_output_dir()
        if not self.draft_dir:
            self.draft_dir = default_draft_dir()
        if not self.cache_dir:
            self.cache_dir = default_cache_dir()
        if not self.config_path:
            self.config_path = default_config_path()

    def to_dict(self, mask_secrets: bool = True) -> Dict[str, Any]:
        key = self.api_key
        if mask_secrets and key:
            key = key[:4] + "…" + key[-4:] if len(key) > 10 else "已配置"
        return {
            "api_url": self.api_url,
            "api_key": key,
            "api_key_configured": bool(self.api_key),
            "ffmpeg_path": self.ffmpeg_path,
            "output_dir": self.output_dir,
            "draft_dir": self.draft_dir,
            "cache_dir": self.cache_dir,
            "config_path": self.config_path,
            "finish": {
                "transitions": self.finish_transitions,
                "effects": self.finish_effects,
                "filters": self.finish_filters,
                "bgm": self.finish_bgm,
                "sfx": self.finish_sfx,
            },
        }


def _read_config_file(path: str) -> Dict[str, Any]:
    payload = util.read_json(path, {})
    return payload if isinstance(payload, dict) else {}


def load(
    config_path: Optional[str] = None,
    *,
    api_key_override: str = "",
    api_url_override: str = "",
    output_override: str = "",
    draft_override: str = "",
    cache_override: str = "",
) -> MixcutConfig:
    path = os.path.abspath(os.path.expanduser(config_path)) if config_path else default_config_path()
    payload = _read_config_file(path)
    service = payload.get("service") if isinstance(payload.get("service"), dict) else {}
    storage = payload.get("storage") if isinstance(payload.get("storage"), dict) else {}
    recording = payload.get("recording") if isinstance(payload.get("recording"), dict) else {}
    finish = payload.get("finish") if isinstance(payload.get("finish"), dict) else {}

    def finish_bool(key: str) -> bool:
        value = finish.get(key)
        return value if isinstance(value, bool) else True

    api_url = util.non_empty_string(service.get("apiUrl"), DEFAULT_API_URL)
    api_key = service.get("apiKey") if isinstance(service.get("apiKey"), str) else ""
    api_key = api_key.strip()

    env_url = os.environ.get("LIVEMIX_API_URL", "").strip()
    env_key = os.environ.get("LIVEMIX_API_KEY", "").strip()
    if env_url:
        api_url = env_url
    if env_key:
        api_key = env_key
    if (api_url_override or "").strip():
        api_url = api_url_override.strip()
    if (api_key_override or "").strip():
        api_key = api_key_override.strip()

    ffmpeg_path = util.non_empty_string(recording.get("ffmpegPath"))

    output_dir = default_output_dir()
    if (output_override or "").strip():
        output_dir = os.path.abspath(os.path.expanduser(output_override.strip()))
    elif os.environ.get("LIVEMIX_MIXCUT_OUTPUT_DIR", "").strip():
        output_dir = os.path.abspath(
            os.path.expanduser(os.environ["LIVEMIX_MIXCUT_OUTPUT_DIR"].strip())
        )

    draft_dir = util.non_empty_string(storage.get("draftDir"), default_draft_dir())
    if (draft_override or "").strip():
        draft_dir = os.path.abspath(os.path.expanduser(draft_override.strip()))

    if (cache_override or "").strip():
        cache_dir = os.path.abspath(os.path.expanduser(cache_override.strip()))
    else:
        # 与客户端 MixcutPage 一致：混剪缓存固定在系统缓存目录的 mixcut/，
        # 不使用设置页的 storage.cacheDir（那个目录供通用缓存清理使用）。
        cache_dir = default_cache_dir()

    return MixcutConfig(
        api_url=api_url.rstrip("/"),
        api_key=api_key,
        ffmpeg_path=ffmpeg_path,
        output_dir=os.path.abspath(output_dir),
        draft_dir=os.path.abspath(draft_dir),
        cache_dir=os.path.abspath(cache_dir),
        config_path=path,
        finish_transitions=finish_bool("transitions"),
        finish_effects=finish_bool("effects"),
        finish_filters=finish_bool("filters"),
        finish_bgm=finish_bool("bgm"),
        finish_sfx=finish_bool("sfx"),
    )


def save_default_config(path: str, *, force: bool = False) -> bool:
    """写入最小可用配置；已有文件且未 force 时返回 False。"""
    if os.path.isfile(path) and not force:
        return False
    config = {
        "version": DEFAULT_CONFIG_VERSION,
        "service": {"apiUrl": DEFAULT_API_URL, "apiKey": ""},
        "storage": {
            "draftDir": default_draft_dir(),
            "cacheDir": _default_cache_root(),
        },
        "recording": {"ffmpegPath": ""},
    }
    util.write_json_atomic(path, config, indent=4, sort_keys=True)
    try:
        os.chmod(path, stat.S_IRUSR | stat.S_IWUSR)
    except OSError:
        pass
    return True
