"""智能混剪六步流水线。

严格对应 LiveMix/src/mixcut/MixcutPipelineService.cpp：
1. 素材整理：视频场景切片、图片分析、本地画面特征、大模型标签与质量评分；
2. 语音理解：脚本 → TTS 配音 → ASR → 语义分段、关键词、情绪、叙事结构；
3. 镜头规划：语音片段与素材匹配、主镜头顺序/时长、画中画布局；
4. 智能包装：字幕、动画、转场、BGM、音效、特效与滤镜；
5. 时间轴编排：固化成 Edit Plan / Timeline JSON；
6. 合成：调用 capcut-mate 落轨、云渲染、下载成片与剪映草稿。
"""

from __future__ import annotations

import os
import shutil
import sys
import time
from dataclasses import dataclass, field
from datetime import datetime
from typing import Any, Callable, Dict, List, Optional, Tuple

import asr
import assets
import capcut
import draft_download
import ffmpeg
import http_client
import llm
import media
import plan as plan_module
import sfx_catalog
import shots as shots_module
import studio
import subtitles as subtitles_module
import tts
import util
from config import MixcutConfig

STAGE_PARSE = "素材整理"
STAGE_VOICE = "语音理解"
STAGE_MATCH = "镜头规划"
STAGE_DESIGN = "智能包装"
STAGE_TIMELINE = "时间轴"
STAGE_RENDER = "合成草稿"

OVERLAY_SCALE = 0.42
SFX_VOLUME = 0.18
BGM_VOLUME = 0.12
MAX_SFX_COUNT = 8
MAX_LLM_CLIP_ANALYSIS = 32
MAX_VISION_BATCH = 8
RENDER_POLL_SECONDS = 4
RENDER_TIMEOUT_SECONDS = 30 * 60

IMAGE_SUFFIXES = {"jpg", "jpeg", "png", "webp", "heic", "gif"}
VIDEO_SUFFIXES = {"mp4", "mov", "m4v", "webm", "avi", "mkv"}


class PipelineError(RuntimeError):
    pass


@dataclass
class MixcutOptions:
    script: str
    materials: List[Dict[str, Any]] = field(default_factory=list)
    prompt: str = ""
    voice_id: str = studio.DEFAULT_VOICE_ID
    style: str = studio.DEFAULT_STYLE
    ratio: str = studio.DEFAULT_RATIO
    transitions: bool = True
    effects: bool = True
    filters: bool = True
    bgm: bool = True
    sfx: bool = True
    download_draft: bool = True
    output_dir: str = ""
    cache_dir: str = ""
    draft_dir: str = ""
    api_key: str = ""
    api_url: str = ""
    run_id: int = 1
    ffmpeg_path: str = ""
    keep_work: bool = False

    @classmethod
    def from_config(cls, config: MixcutConfig, script: str,
                    materials: List[Dict[str, Any]], **overrides: Any
                    ) -> "MixcutOptions":
        options = cls(
            script=(script or "").strip(),
            materials=materials,
            voice_id=studio.DEFAULT_VOICE_ID,
            style=studio.DEFAULT_STYLE,
            ratio=studio.DEFAULT_RATIO,
            output_dir=config.output_dir,
            cache_dir=config.cache_dir,
            draft_dir=config.draft_dir,
            api_key=config.api_key,
            api_url=config.api_url,
            ffmpeg_path=config.ffmpeg_path,
        )
        for key, value in overrides.items():
            if hasattr(options, key):
                setattr(options, key, value)
        options.style = studio.normalize_style(options.style)
        options.script = (options.script or "").strip()
        options.prompt = str(options.prompt or "").strip()
        return options


def is_material_file(path: str) -> bool:
    suffix = os.path.splitext(path)[1].lstrip(".").lower()
    return suffix in IMAGE_SUFFIXES or suffix in VIDEO_SUFFIXES


def make_materials(paths: List[str]) -> Tuple[List[Dict[str, Any]], List[str]]:
    """把本地文件转换成客户端 MixcutMaterial 结构。"""
    materials: List[Dict[str, Any]] = []
    skipped: List[str] = []
    now_ms = util.current_ms()
    for path in paths:
        absolute = os.path.abspath(os.path.expanduser(path))
        if not os.path.isfile(absolute):
            skipped.append(path)
            continue
        suffix = os.path.splitext(absolute)[1].lstrip(".").lower()
        if suffix in IMAGE_SUFFIXES:
            kind = "image"
        elif suffix in VIDEO_SUFFIXES:
            kind = "video"
        else:
            skipped.append(path)
            continue
        index = len(materials)
        base_name = os.path.splitext(os.path.basename(absolute))[0]
        suffix_key = util.truncate_utf16(base_name, 8) or "material"
        materials.append({
            "id": f"mat-{now_ms}-{index}-{suffix_key}",
            "name": os.path.basename(absolute),
            "kind": kind,
            "filePath": absolute,
            "durationMs": 0,
            "resolution": "",
            "size": "",
            "shots": 0,
            "scenes": [],
            "topics": [],
        })
    return materials, skipped


def visible_char_count(text: str) -> int:
    return sum(1 for ch in (text or "") if not ch.isspace())


def split_script_sentences(script: str) -> List[str]:
    sentences: List[str] = []
    current: List[str] = []
    for ch in script or "":
        current.append(ch)
        if ch in "。！？!?；\n":
            sentence = "".join(current).strip()
            if sentence:
                sentences.append(sentence)
            current = []
    tail = "".join(current).strip()
    if tail:
        sentences.append(tail)
    return sentences


def _clip_by_id(library: List[Dict[str, Any]],
                clip_id: str) -> Optional[Dict[str, Any]]:
    for asset in library:
        for clip in asset.get("clips") or []:
            if str(clip.get("id", "")) == clip_id:
                return clip
    return None


def _style_display_name(style: str) -> str:
    return studio.style_meta(style).get("projectName", "智能混剪")


def safe_output_base_name(plan: Dict[str, Any]) -> str:
    semantics = plan.get("semantics") or {}
    base = str(semantics.get("title", "")).strip()
    if not base:
        base = _style_display_name(str(plan.get("style", "planting")))
    base = util.sanitize_file_component(base, 32)
    if not base:
        base = "智能混剪"
    base += "_" + datetime.now().strftime("%Y%m%d_%H%M%S")
    return base


def clamp_speech_to_duration(speech: Dict[str, Any], duration_ms: int) -> bool:
    """以配音时长为准裁剪 ASR 时间线，避免尾部静音导致字幕越过片尾。"""
    if not speech or duration_ms <= 0:
        return False
    speech["durationMs"] = duration_ms
    clamped: List[Dict[str, Any]] = []
    for utterance in speech.get("utterances") or []:
        if int(utterance.get("startMs", 0)) >= duration_ms:
            continue
        utterance["endMs"] = min(int(utterance.get("endMs", 0)), duration_ms)
        if int(utterance["endMs"]) <= int(utterance.get("startMs", 0)):
            continue
        for word in utterance.get("words") or []:
            word["startMs"] = min(int(word.get("startMs", 0)), utterance["endMs"])
            word["endMs"] = min(int(word.get("endMs", 0)), utterance["endMs"])
        clamped.append(utterance)
    if not clamped:
        return False
    speech["utterances"] = clamped
    return True


def _effect_title_for_style(style: str) -> str:
    if style == studio.STYLE_REVIEW:
        return "变清晰"
    if style == studio.STYLE_STORY:
        return "秋日暖黄"
    return "细闪 II"


def _filter_title_for_style(style: str) -> str:
    if style == studio.STYLE_REVIEW:
        return "电影画质"
    if style == studio.STYLE_STORY:
        return "电影柔光"
    return "清透感"


def _filter_intensity_for_style(style: str) -> float:
    if style == studio.STYLE_REVIEW:
        return 22.0
    if style == studio.STYLE_STORY:
        return 42.0
    return 32.0


class MixcutPipeline:
    def __init__(self, options: MixcutOptions, config: MixcutConfig,
                 progress: Optional[Callable[[str], None]] = None,
                 quiet: bool = False) -> None:
        self.options = options
        self.config = config
        self.run_id = options.run_id or util.current_ms()
        self.started_at = util.current_ms()
        self.logs: List[Dict[str, Any]] = []
        self.progress = progress
        self.quiet = quiet
        self.work_dir = ""
        self.plan_path = ""
        self.draft_id = ""
        self.draft_url = ""
        self.plan: Dict[str, Any] = {}
        self.log_sequence = 0

    # ------------------------------------------------------------------
    # 日志与目录
    # ------------------------------------------------------------------

    def _log(self, stage: str, text: str, tone: str = "info") -> None:
        self.log_sequence += 1
        entry = {
            "id": f"{self.run_id}-{self.log_sequence}",
            "stage": stage,
            "atMs": util.current_ms() - self.started_at,
            "text": text,
            "tone": tone,
        }
        self.logs.append(entry)
        # 与客户端一致：最多保留最近 500 条，避免长任务日志无限增长。
        if len(self.logs) > 500:
            del self.logs[:len(self.logs) - 500]
        prefix = ""
        if tone == "ai":
            prefix = "AI · "
        elif tone == "ok":
            prefix = "完成 · "
        elif tone == "muted":
            prefix = "提示 · "
        line = f"[{stage}] {prefix}{text}"
        if self.progress is not None:
            self.progress(line)
        elif not self.quiet:
            print(line, file=sys.stderr, flush=True)

    def _ffmpeg_kwargs(self) -> Dict[str, str]:
        return {"ffmpeg_configured": self.options.ffmpeg_path}

    # ------------------------------------------------------------------
    # 主流程
    # ------------------------------------------------------------------

    def run(self) -> Dict[str, Any]:
        if not (self.options.api_key or "").strip():
            raise PipelineError(
                "请先配置 API 密钥（LIVEMIX_API_KEY 或 ~/.livemix/config.json）。"
            )
        if not self.options.script.strip():
            raise PipelineError("口播文案为空，请先生成或填写文案。")
        if not self.options.materials:
            raise PipelineError("请先上传视频或图片素材。")
        voice = studio.get_voice(self.options.voice_id)
        self._log(
            STAGE_PARSE,
            "开始智能混剪：%d 个素材 · %d 字文案 · %s 音色"
            % (
                len(self.options.materials),
                visible_char_count(self.options.script),
                voice.get("name", ""),
            ),
        )

        self.work_dir = os.path.join(
            self.options.cache_dir, f"work_{self.run_id}"
        )
        if not util.ensure_dir(self.work_dir):
            raise PipelineError(f"无法创建混剪工作目录：{self.work_dir}")

        canvas = studio.canvas_for_ratio(self.options.ratio)
        self.plan = {
            "version": 1,
            "createdAt": util.iso_now(),
            "canvas": canvas,
            "durationMs": 0,
            "style": self.options.style,
            "script": self.options.script,
            "scriptPrompt": self.options.prompt,
            "voiceId": voice.get("id", studio.DEFAULT_VOICE_ID),
            "ttsPath": "",
            "speech": {},
            "semantics": {},
            "library": [],
            "shots": [],
            "overlays": [],
            "subtitles": {},
            "audio": {
                "bgmEnabled": self.options.bgm,
                "sfxEnabled": self.options.sfx,
                "bgm": {
                    "kind": "bgm", "name": "", "url": "",
                    "startMs": 0, "endMs": 0, "durationMs": 0,
                    "volume": BGM_VOLUME, "loop": True,
                },
                "sfx": [],
            },
            "effects": [],
            "filters": [],
            "draftUrl": "",
            "draftId": "",
        }

        self._analyze_materials()
        self._log(
            STAGE_PARSE,
            "素材整理完成：%d 个视频 / %d 张图片，共 %d 个镜头"
            % (
                sum(1 for asset in self.plan["library"]
                    if asset.get("kind") == "video"),
                sum(1 for asset in self.plan["library"]
                    if asset.get("kind") == "image"),
                sum(len(asset.get("clips") or [])
                    for asset in self.plan["library"]),
            ),
            "ok",
        )

        self._understand_speech()
        self._log(
            STAGE_VOICE,
            "语音理解完成：%s · 叙事「%s」"
            % (
                util.format_elapsed(int(self.plan["durationMs"])),
                str((self.plan.get("semantics") or {}).get("narrative", "")),
            ),
            "ok",
        )

        self._plan_timeline()
        self._log(
            STAGE_MATCH,
            "镜头规划完成：主画面 %d 个镜头，画中画 %d 处"
            % (len(self.plan["shots"]), len(self.plan["overlays"])),
            "ok",
        )

        self._build_packaging()
        self._log(
            STAGE_DESIGN,
            "智能包装完成：%d 条字幕 · %s · %d 处音效 · %s"
            % (
                len(self.plan["subtitles"].get("cues") or []),
                subtitles_module.subtitle_preset_name(
                    str(self.plan["subtitles"].get("preset", "keyword"))
                ),
                len(self.plan["audio"].get("sfx") or []),
                (
                    "BGM 未启用"
                    if not (self.plan["audio"].get("bgm") or {}).get("url")
                    else "BGM「%s」" % (
                        self.plan["audio"]["bgm"].get("name", "")
                    )
                ),
            ),
            "ok",
        )

        self._finalize_timeline()
        self._log(STAGE_TIMELINE, "Timeline JSON 已保存", "ok")

        draft_url = self._compose_draft()
        output_dir = self.options.output_dir
        if not util.ensure_dir(output_dir):
            raise PipelineError(f"无法创建成片输出目录：{output_dir}")
        output_path = os.path.join(
            output_dir, safe_output_base_name(self.plan) + ".mp4"
        )
        output_path, draft_path, preview_path = self._render_and_download(
            draft_url, output_path
        )
        result = self._make_result(
            self.plan, output_path, draft_path, preview_path
        )
        if (self.work_dir and not self.options.keep_work
                and not str(self.plan.get("ttsPath", "")).startswith(
                    self.work_dir + os.sep)):
            shutil.rmtree(self.work_dir, ignore_errors=True)
        message = "智能混剪成片已生成并自动下载"
        if draft_path:
            message += "，剪映草稿已写入本地目录"
        return {
            "ok": True,
            "message": message,
            "result": result,
            "edit_plan_path": self.plan_path,
            "draft_url": self.draft_url,
            "draft_id": self.draft_id,
            "logs": self.logs,
        }

    # ------------------------------------------------------------------
    # 1. 素材整理
    # ------------------------------------------------------------------

    def _analyze_materials(self) -> None:
        materials = self.options.materials
        if not materials:
            raise PipelineError("请先上传视频或图片素材。")
        library: List[Dict[str, Any]] = []
        frame_root = os.path.join(self.work_dir, "frames")
        util.ensure_dir(frame_root)
        keyword_pool: List[str] = []

        for index, material in enumerate(materials, start=1):
            file_path = str(material.get("filePath", "")).strip()
            name = str(material.get("name", "") or os.path.basename(file_path))
            if not file_path or not os.path.isfile(file_path):
                raise PipelineError(f"素材「{name}」文件不存在，请重新上传。")
            self._log(STAGE_PARSE, f"正在分析素材「{name}」…")
            asset: Dict[str, Any] = {
                "id": str(material.get("id", "")).strip() or f"mat-{index}",
                "name": name,
                "path": file_path,
                "kind": str(material.get("kind", "video")),
                "width": 0,
                "height": 0,
                "durationMs": 0,
                "sizeBytes": os.path.getsize(file_path),
                "clips": [],
                "tags": [],
                "scenes": [],
            }

            if asset["kind"] == "image":
                size = media.probe_image(
                    file_path, **self._ffmpeg_kwargs()
                )
                if not size:
                    self._log(
                        STAGE_PARSE,
                        f"图片「{name}」读取失败，已跳过。", "muted",
                    )
                    continue
                width, height = size
                asset["width"] = width
                asset["height"] = height
                visual = media.analyze_visual_features(
                    [file_path], False, **self._ffmpeg_kwargs()
                )
                clip = {
                    "id": asset["id"] + "-c0",
                    "assetId": asset["id"],
                    "assetName": asset["name"],
                    "path": asset["path"],
                    "kind": "image",
                    "sourceInMs": 0,
                    "sourceOutMs": 0,
                    "durationMs": 3600,
                    "width": width,
                    "height": height,
                    "description": f"{name} · 图片素材",
                    "role": "other",
                    "tags": media.local_scene_tags(name, "image", visual),
                    "bestFor": [],
                    "quality": media.local_quality_score(
                        visual, width, height, False
                    ),
                    "emotion": "neutral",
                    "keyframePath": file_path,
                    "visual": visual,
                }
                clip["bestFor"] = list(clip["tags"][:2])
                asset["clips"].append(clip)
                asset["tags"] = list(clip["tags"])
                asset["scenes"] = list(clip["tags"][:4])
                library.append(asset)
                keyword_pool.extend(clip["tags"])
                self._log(
                    STAGE_PARSE,
                    "图片「%s」· %d×%d · 质量 %d"
                    % (name, width, height, clip["quality"]),
                )
                continue

            info = media.probe_video(file_path, **self._ffmpeg_kwargs())
            if not info:
                self._log(
                    STAGE_PARSE,
                    f"视频「{name}」读取失败，已跳过。", "muted",
                )
                continue
            width, height, duration_ms = info
            asset["width"] = width
            asset["height"] = height
            asset["durationMs"] = duration_ms

            cuts: List[int] = []
            try:
                cuts = media.detect_scene_cuts(
                    file_path, duration_ms, **self._ffmpeg_kwargs()
                )
            except Exception as error:
                self._log(
                    STAGE_PARSE,
                    f"场景检测失败，按整段使用：{error}", "muted",
                )
            ranges = media.normalize_scene_ranges(cuts, duration_ms, 8)
            clip_dir = os.path.join(
                frame_root, util.sanitize_file_component(asset["id"], 24)
            )
            util.ensure_dir(clip_dir)
            clip_index = 0
            for first, second in ranges:
                clip_duration = second - first
                if clip_duration < 600:
                    continue
                key_pos = first + clip_duration // 2
                key_path = os.path.join(clip_dir, f"clip_{clip_index}.jpg")
                motion_pos = first + clip_duration * 3 // 4
                motion_path = os.path.join(
                    clip_dir, f"clip_{clip_index}_m.jpg"
                )
                frames: List[str] = []
                try:
                    media.extract_frame_at(
                        file_path, key_pos, key_path, **self._ffmpeg_kwargs()
                    )
                    frames.append(key_path)
                except Exception:
                    pass
                try:
                    media.extract_frame_at(
                        file_path, motion_pos, motion_path,
                        **self._ffmpeg_kwargs()
                    )
                    frames.append(motion_path)
                except Exception:
                    pass
                visual = media.analyze_visual_features(
                    frames, True, **self._ffmpeg_kwargs()
                )
                clip = {
                    "id": f"{asset['id']}-c{clip_index}",
                    "assetId": asset["id"],
                    "assetName": asset["name"],
                    "path": asset["path"],
                    "kind": "video",
                    "sourceInMs": first,
                    "sourceOutMs": second,
                    "durationMs": clip_duration,
                    "width": width,
                    "height": height,
                    "description": "%s · 镜头 %d" % (name, clip_index + 1),
                    "role": "other",
                    "tags": media.local_scene_tags(name, "video", visual),
                    "bestFor": [],
                    "quality": media.local_quality_score(
                        visual, width, height, True
                    ),
                    "emotion": "neutral",
                    "keyframePath": key_path if os.path.isfile(key_path) else "",
                    "visual": visual,
                }
                clip["bestFor"] = list(clip["tags"][:2])
                asset["clips"].append(clip)
                keyword_pool.extend(clip["tags"])
                clip_index += 1
            if not asset["clips"]:
                visual = media.default_visual_features()
                clip = {
                    "id": asset["id"] + "-c0",
                    "assetId": asset["id"],
                    "assetName": asset["name"],
                    "path": asset["path"],
                    "kind": "video",
                    "sourceInMs": 0,
                    "sourceOutMs": duration_ms,
                    "durationMs": duration_ms,
                    "width": width,
                    "height": height,
                    "description": name,
                    "role": "other",
                    "tags": media.local_scene_tags(name, "video", visual),
                    "bestFor": [],
                    "quality": 60,
                    "emotion": "neutral",
                    "keyframePath": "",
                    "visual": visual,
                }
                clip["bestFor"] = list(clip["tags"][:2])
                asset["clips"].append(clip)
            for clip in asset["clips"]:
                for tag in clip.get("tags") or []:
                    if tag not in asset["tags"]:
                        asset["tags"].append(tag)
            asset["scenes"] = list(asset["tags"][:4])
            library.append(asset)
            self._log(
                STAGE_PARSE,
                "视频「%s」· %s · 切出 %d 个镜头"
                % (name, util.format_elapsed(duration_ms),
                   len(asset["clips"])),
                "ok",
            )

        if not library:
            raise PipelineError("没有可用的视频或图片素材，请重新上传。")
        self.plan["library"] = library
        self._fallback_clip_analysis(library)

        clips_snapshot = [
            clip for asset in library for clip in asset.get("clips") or []
        ]
        if len(clips_snapshot) > MAX_LLM_CLIP_ANALYSIS:
            self._log(
                STAGE_PARSE,
                "镜头较多（%d 个），仅前 %d 个做 AI 画面理解，"
                "其余使用本地特征标签，控制分析耗时与费用"
                % (len(clips_snapshot), MAX_LLM_CLIP_ANALYSIS),
                "muted",
            )
        analyzed = 0
        for start in range(0, len(clips_snapshot), MAX_VISION_BATCH):
            if analyzed >= MAX_LLM_CLIP_ANALYSIS:
                break
            batch: List[Dict[str, Any]] = []
            for index in range(
                start, min(start + MAX_VISION_BATCH, len(clips_snapshot))
            ):
                if analyzed >= MAX_LLM_CLIP_ANALYSIS:
                    break
                found = _clip_by_id(library, str(clips_snapshot[index]["id"]))
                if found:
                    batch.append(dict(found))
                analyzed += 1
            if not batch:
                continue
            try:
                llm.analyze_materials(
                    self.options.api_url, self.options.api_key, batch,
                    on_status=lambda status: self._log(
                        STAGE_PARSE, status, "ai"
                    ),
                )
            except Exception as error:
                self._log(
                    STAGE_PARSE,
                    f"画面上传/理解失败，使用本地特征兜底：{error}",
                    "muted",
                )
                continue
            by_id = {str(clip.get("id", "")): clip for clip in batch}
            for asset in library:
                for index, clip in enumerate(asset.get("clips") or []):
                    updated = by_id.get(str(clip.get("id", "")))
                    if updated:
                        asset["clips"][index] = updated

        self._fallback_clip_analysis(library)

        # 素材级标签汇总，供后续镜头匹配与过程展示。
        for asset in library:
            asset["tags"] = []
            for clip in asset.get("clips") or []:
                for tag in clip.get("tags") or []:
                    if tag not in asset["tags"]:
                        asset["tags"].append(tag)
            asset["scenes"] = list(asset["tags"][:4])
        keyword_pool = []
        for asset in library:
            for clip in asset.get("clips") or []:
                for tag in clip.get("tags") or []:
                    if tag not in keyword_pool:
                        keyword_pool.append(tag)
        if keyword_pool:
            self._log(
                STAGE_PARSE,
                "内容标签：%s" % "、".join(keyword_pool[:6]),
                "ai",
            )

    def _fallback_clip_analysis(self, library: List[Dict[str, Any]]) -> None:
        for asset in library:
            for clip in asset.get("clips") or []:
                if not str(clip.get("description", "")).strip():
                    clip["description"] = str(clip.get("assetName", ""))
                if not clip.get("tags"):
                    clip["tags"] = media.local_scene_tags(
                        str(clip.get("assetName", "")),
                        str(clip.get("kind", "video")),
                        clip.get("visual") or {},
                    )
                if not clip.get("bestFor"):
                    clip["bestFor"] = list(clip.get("tags") or [])[:2]
                if int(clip.get("quality", 0) or 0) <= 0:
                    clip["quality"] = media.local_quality_score(
                        clip.get("visual") or {},
                        int(clip.get("width", 0) or 0),
                        int(clip.get("height", 0) or 0),
                        clip.get("kind") == "video",
                    )
                if clip.get("role") == "other":
                    joined = " ".join(str(tag) for tag in clip.get("tags") or [])
                    if "产品" in joined or "特写" in joined:
                        clip["role"] = "product"
                    elif "人" in joined:
                        clip["role"] = "person"
                    elif "场景" in joined or "街" in joined:
                        clip["role"] = "scene"
                    elif "细节" in joined or "质地" in joined:
                        clip["role"] = "detail"
                    elif "文字" in joined or "截图" in joined:
                        clip["role"] = "text"

    # ------------------------------------------------------------------
    # 2. AI 语音理解
    # ------------------------------------------------------------------

    def _understand_speech(self) -> None:
        self._log(STAGE_VOICE, "合成 AI 配音")
        try:
            tts_path, duration_ms = tts.synthesize(
                self.options.api_url, self.options.api_key,
                self.plan["script"], self.plan["voiceId"],
                self.options.cache_dir, self.work_dir,
                ffmpeg_configured=self.options.ffmpeg_path,
                on_status=lambda status: self._log(STAGE_VOICE, status, "ai"),
            )
        except tts.TtsError as error:
            raise PipelineError(str(error))
        voice = studio.get_voice(self.plan["voiceId"])
        self.plan["ttsPath"] = tts_path
        self.plan["durationMs"] = duration_ms
        self.plan["speech"] = {"durationMs": duration_ms}
        self._log(
            STAGE_VOICE,
            "配音已合成：%s · %s · %s"
            % (
                voice.get("name", ""),
                voice.get("label", ""),
                util.format_elapsed(duration_ms),
            ),
            "ok",
        )
        self._log(STAGE_VOICE, "识别配音时间线")
        self._transcribe_speech()
        self._log(STAGE_VOICE, "理解语义、情绪与叙事结构")
        self._analyze_semantics()
        self._log(STAGE_VOICE, "对齐字幕与配音")

    def _transcribe_speech(self) -> None:
        plan = self.plan
        self._log(
            STAGE_VOICE,
            f"正在调用 ASR（{asr.PRIMARY_MODEL}）…",
        )
        speech: Dict[str, Any] = {}
        primary_error = ""
        ok = False
        try:
            speech = asr.transcribe(
                plan["ttsPath"], self.options.api_url, self.options.api_key
            )
            ok = True
        except asr.AsrError as error:
            primary_error = str(error)
        except Exception as error:
            primary_error = str(error)
        if not ok and asr.is_resource_access_error(primary_error):
            self._log(
                STAGE_VOICE,
                f"豆包极速版未开通，正在回退本地文件模型 "
                f"{asr.FALLBACK_FILE_MODEL}…",
                "muted",
            )
            try:
                speech = asr.transcribe_with_model(
                    plan["ttsPath"], asr.FALLBACK_FILE_MODEL,
                    self.options.api_url, self.options.api_key,
                )
                ok = True
            except Exception as error:
                primary_error += f"；回退也失败：{error}"
        if (ok and clamp_speech_to_duration(speech, plan["durationMs"])
                and speech.get("utterances")):
            speech["text"] = str(speech.get("text", "")).strip()
            plan["speech"] = speech
            self._log(
                STAGE_VOICE,
                "语音识别完成：%d 句 · %d 字"
                % (len(speech["utterances"]), int(speech.get("charCount", 0))),
                "ok",
            )
            return
        self._log(
            STAGE_VOICE,
            "语音识别不可用，按文案字数估算时间轴：%s"
            % (
                "识别结果与配音时长不匹配" if ok else primary_error
            ),
            "muted",
        )
        self._build_fallback_speech()

    def _build_fallback_speech(self) -> None:
        plan = self.plan
        sentences = split_script_sentences(plan["script"])
        total_ms = max(1, int(plan["durationMs"]))
        speech: Dict[str, Any] = {
            "durationMs": total_ms,
            "language": "zh",
            "text": plan["script"],
            "charCount": visible_char_count(plan["script"]),
            "speakers": [],
            "utterances": [],
        }
        weights = [max(1, visible_char_count(sentence)) for sentence in sentences]
        total_weight = sum(weights)
        if not sentences or total_weight <= 0:
            speech["utterances"].append({
                "text": plan["script"],
                "speaker": "",
                "startMs": 0,
                "endMs": total_ms,
                "confidence": -1.0,
                "words": [],
            })
        else:
            cursor = 0
            accumulated = 0
            for index, sentence in enumerate(sentences):
                accumulated += weights[index]
                end = (
                    total_ms if index == len(sentences) - 1
                    else min(
                        total_ms,
                        util.qt_round(total_ms * accumulated / total_weight),
                    )
                )
                utterance = {
                    "text": sentence,
                    "speaker": "",
                    "startMs": cursor,
                    "endMs": min(total_ms, max(cursor + 300, end)),
                    "confidence": -1.0,
                    "words": [],
                }
                if utterance["endMs"] <= utterance["startMs"]:
                    utterance["endMs"] = total_ms
                speech["utterances"].append(utterance)
                cursor = utterance["endMs"]
        plan["speech"] = speech

    def _analyze_semantics(self) -> None:
        plan = self.plan
        try:
            semantics = llm.analyze_semantics(
                self.options.api_url, self.options.api_key, plan["speech"],
                on_status=lambda status: self._log(
                    STAGE_VOICE, status, "ai"
                ),
            )
        except Exception as error:
            self._log(
                STAGE_VOICE,
                f"语义分析失败，使用本地兜底：{error}",
                "muted",
            )
            self._build_fallback_semantics()
            return
        # 确保分段覆盖全片：模型给的时间可能没有对齐到片尾。
        if semantics.get("segments"):
            semantics["segments"][0]["startMs"] = 0
            semantics["segments"][-1]["endMs"] = plan["durationMs"]
        plan["semantics"] = semantics
        keywords = semantics.get("keywords") or []
        self._log(
            STAGE_VOICE,
            "语义分析完成：%d 个段落 · 关键词 %d 个%s"
            % (
                len(semantics.get("segments") or []),
                len(keywords),
                (
                    "（%s）" % "、".join(str(item) for item in keywords[:5])
                    if keywords else ""
                ),
            ),
            "ok",
        )

    def _build_fallback_semantics(self) -> None:
        plan = self.plan
        meta = studio.style_meta(plan["style"])
        semantics: Dict[str, Any] = {
            "title": meta.get("title", ""),
            "description": meta.get("description", ""),
            "tags": list(meta.get("tags") or []),
            "topics": list(meta.get("keywords") or [])[:4],
            "keywords": list(meta.get("keywords") or []),
            "narrative": "钩子 → 痛点 → 方案 → 证据 → 行动",
            "emotion": "neutral",
            "segments": [],
            "emphasis": [],
        }
        if not semantics["description"]:
            semantics["description"] = util.truncate_utf16(plan["script"], 120)
        if not semantics["title"]:
            semantics["title"] = "智能混剪"
        if not semantics["tags"]:
            semantics["tags"] = ["#智能混剪", "#AI成片", "#短视频"]

        duration = max(2000, int(plan["durationMs"]))
        count = max(3, min(6, duration // 15000))
        types = ["hook", "pain", "point", "example", "evidence", "cta"]
        narratives = ["hook", "conflict", "setup", "turn", "payoff", "cta"]
        for index in range(count):
            start = duration * index // count
            end = duration if index == count - 1 else duration * (index + 1) // count
            semantics["segments"].append({
                "startMs": start,
                "endMs": end,
                "title": f"段落 {index + 1}",
                "summary": semantics["description"],
                "type": types[min(index, 5)],
                "keywords": list(semantics["keywords"])[:3],
                "visualHint": "",
                "emotion": semantics["emotion"],
                "narrative": narratives[min(index, 5)],
            })
        plan["semantics"] = semantics

    # ------------------------------------------------------------------
    # 3. AI 镜头规划
    # ------------------------------------------------------------------

    def _plan_timeline(self) -> None:
        plan = self.plan
        target = shots_module.target_main_shot_count(int(plan["durationMs"]))
        self._log(STAGE_MATCH, "匹配语音片段与素材")
        llm_shots: List[Dict[str, Any]] = []
        llm_overlays: List[Dict[str, Any]] = []
        try:
            llm_shots, llm_overlays = llm.plan_timeline(
                self.options.api_url, self.options.api_key,
                plan["speech"], plan["semantics"], plan["library"], target,
                on_status=lambda status: self._log(
                    STAGE_MATCH, status, "ai"
                ),
            )
            self._log(
                STAGE_MATCH,
                "大模型给出 %d 个主镜头、%d 处画中画，正在本地校验"
                % (len(llm_shots), len(llm_overlays)),
                "ai",
            )
        except Exception as error:
            self._log(
                STAGE_MATCH,
                "镜头规划模型不可用，按语句与素材标签本地规划：%s" % error,
                "muted",
            )
        self._log(STAGE_MATCH, "校验镜头顺序与时长")
        plan["shots"] = shots_module.normalize_main_shots(
            llm_shots, plan["library"], plan["speech"], plan["semantics"],
            self.options.transitions,
        )
        plan["overlays"] = shots_module.normalize_overlays(
            llm_overlays, plan["shots"], plan["library"], plan["speech"],
            plan["semantics"],
        )
        if not plan["shots"]:
            raise PipelineError("没有规划出可用镜头，请更换素材后重试。")
        self._log(
            STAGE_MATCH,
            "镜头校验完成：主画面连续覆盖 %s，共 %d 个镜头"
            % (
                util.format_elapsed(plan["durationMs"]),
                len(plan["shots"]),
            ),
            "ok",
        )

    # ------------------------------------------------------------------
    # 4. 智能包装
    # ------------------------------------------------------------------

    def _build_packaging(self) -> None:
        plan = self.plan
        self._log(STAGE_DESIGN, "生成字幕系统")
        preset = subtitles_module.subtitle_preset_for_style(plan["style"])
        plan["subtitles"] = subtitles_module.build_subtitles(
            plan["speech"], plan["semantics"], preset, plan["canvas"], True
        )
        self._log(
            STAGE_DESIGN,
            "字幕：%d 条 · %s · 关键词自动高亮"
            % (
                len(plan["subtitles"].get("cues") or []),
                subtitles_module.subtitle_preset_name(preset),
            ),
            "ai",
        )
        self._log(STAGE_DESIGN, "匹配 BGM 与音效")
        self._build_audio_plan()
        self._log(STAGE_DESIGN, "应用转场、动画与画面特效")
        self._build_effects_and_filters()
        if plan["effects"]:
            effect = plan["effects"][0]
            self._log(
                STAGE_DESIGN,
                "画面特效「%s」· %s–%s"
                % (
                    effect["title"],
                    util.format_elapsed(effect["startMs"]),
                    util.format_elapsed(effect["endMs"]),
                ),
            )
        if plan["filters"]:
            cue = plan["filters"][0]
            self._log(
                STAGE_DESIGN,
                "滤镜「%s」· 全片 · 强度 %d"
                % (cue["title"], util.qt_round(cue["intensity"])),
            )

    def _build_audio_plan(self) -> None:
        plan = self.plan
        audio: Dict[str, Any] = {
            "bgmEnabled": self.options.bgm,
            "sfxEnabled": self.options.sfx,
            "bgm": {
                "kind": "bgm", "name": "", "url": "",
                "startMs": 0, "endMs": 0, "durationMs": 0,
                "volume": BGM_VOLUME, "loop": True,
            },
            "sfx": [],
        }
        plan["audio"] = audio
        if self.options.bgm:
            try:
                track = assets.random_bgm()
            except Exception as error:
                self._log(
                    STAGE_DESIGN,
                    f"BGM 获取失败，成片继续输出：{error}", "muted",
                )
            else:
                url = str(track.get("url", "")).strip()
                if url:
                    audio["bgm"] = {
                        "kind": "bgm",
                        "resourceId": str(track.get("resourceId", "") or ""),
                        "name": str(track.get("name", "")).strip() or "背景音乐",
                        "url": url,
                        "startMs": 0,
                        "endMs": int(plan["durationMs"]),
                        "durationMs": int(track.get("durationMs", 0) or 0),
                        "volume": BGM_VOLUME,
                        "loop": True,
                    }
                    self._log(
                        STAGE_DESIGN,
                        "BGM 已匹配「%s」· 音量 %d"
                        % (audio["bgm"]["name"], util.qt_round(BGM_VOLUME * 100)),
                    )
                else:
                    self._log(
                        STAGE_DESIGN,
                        "BGM 获取失败，成片继续输出：素材服务返回空地址",
                        "muted",
                    )

        cues = plan["subtitles"].get("cues") or []
        if not self.options.sfx or not cues:
            return
        try:
            sfx_assets = assets.list_sfx()
        except Exception as error:
            self._log(
                STAGE_DESIGN,
                f"音效素材获取失败，已跳过音效：{error}", "muted",
            )
            return
        resolved = sfx_catalog.resolve_sfx(sfx_assets)
        if not resolved:
            self._log(STAGE_DESIGN, "音效目录为空，已跳过音效", "muted")
            return
        categories = [
            {"name": item.get("name", ""), "usageHint": item.get("usageHint", "")}
            for item in resolved
        ]
        selected = False
        categories_by_cue: List[int] = [-1] * len(cues)
        try:
            categories_by_cue = llm.select_sfx(
                self.options.api_url, self.options.api_key, cues, categories,
                on_status=lambda status: self._log(
                    STAGE_DESIGN, status, "ai"
                ),
            )
            selected = True
        except Exception:
            selected = False
        if not selected:
            categories_by_cue = [-1] * len(cues)
            # 本地兜底：均匀挑 3 条字幕，优先带数字/强调的句子。
            added = 0
            stride = max(1, len(cues) // 3)
            index = 0
            while index < len(cues) and added < 3:
                categories_by_cue[index] = (added * 3) % len(resolved)
                added += 1
                index += stride
            self._log(
                STAGE_DESIGN,
                "音效选点模型不可用，已按字幕节奏均匀选点",
                "muted",
            )

        previous_end = 0
        for index, cue in enumerate(cues):
            if len(audio["sfx"]) >= MAX_SFX_COUNT:
                break
            category = (
                categories_by_cue[index]
                if index < len(categories_by_cue) else -1
            )
            if category < 0 or category >= len(resolved):
                continue
            sfx = resolved[category]
            start = max(0, int(cue["startMs"]) + 30)
            if start < previous_end:
                start = previous_end + 40
            length = max(
                700,
                int(sfx.get("durationMs", 0) or 0)
                if int(sfx.get("durationMs", 0) or 0) > 0 else 1200,
            )
            end = min(int(plan["durationMs"]), start + length)
            if end - start < 300:
                continue
            audio["sfx"].append({
                "kind": "sfx",
                "resourceId": str(sfx.get("resourceId", "") or ""),
                "name": str(sfx.get("name", "")),
                "url": str(sfx.get("url", "")),
                "startMs": start,
                "endMs": end,
                "durationMs": int(sfx.get("durationMs", 0) or 0),
                "volume": SFX_VOLUME,
                "loop": False,
            })
            previous_end = end
        if audio["sfx"]:
            self._log(
                STAGE_DESIGN,
                "已选 %d 处音效" % len(audio["sfx"]),
            )

    def _build_effects_and_filters(self) -> None:
        plan = self.plan
        duration = int(plan["durationMs"])
        if duration <= 0:
            return
        if self.options.effects:
            segment = None
            segments = plan["semantics"].get("segments") or []
            if segments:
                segment = segments[0]
            for candidate in segments:
                if candidate.get("type") == "hook":
                    segment = candidate
                    break
            start = (
                int(segment.get("startMs", 0)) + 300 if segment else 300
            )
            start = max(0, min(start, max(0, duration - 1500)))
            end = min(duration, start + 3000)
            if end - start >= 1500:
                plan["effects"].append({
                    "title": _effect_title_for_style(plan["style"]),
                    "startMs": start,
                    "endMs": end,
                })
        if self.options.filters:
            plan["filters"].append({
                "title": _filter_title_for_style(plan["style"]),
                "startMs": 0,
                "endMs": duration,
                "intensity": _filter_intensity_for_style(plan["style"]),
            })

    # ------------------------------------------------------------------
    # 5. 时间轴编排
    # ------------------------------------------------------------------

    def _finalize_timeline(self) -> None:
        plan = self.plan
        duration = int(plan["durationMs"])
        # 最后再校验一次：主镜头必须从 0 连续覆盖到片尾。
        cursor = 0
        coverage_ok = True
        for shot in plan["shots"]:
            if int(shot["startMs"]) > cursor + 150:
                coverage_ok = False
                break
            cursor = max(cursor, int(shot["endMs"]))
        if not coverage_ok or cursor < duration - 300:
            self._log(
                STAGE_TIMELINE, "主镜头存在空档，正在本地补齐", "muted"
            )
            plan["shots"] = shots_module.normalize_main_shots(
                plan["shots"], plan["library"], plan["speech"],
                plan["semantics"], self.options.transitions,
            )
        try:
            saved = plan_module.save_plan(
                plan, self.options.cache_dir, self.run_id, self.plan_path
            )
        except OSError as error:
            raise PipelineError(f"无法写入剪辑计划：{error}")
        self.plan_path = saved["plan_path"]
        audio_count = (
            (0 if not (plan["audio"].get("bgm") or {}).get("url") else 1)
            + len(plan["audio"].get("sfx") or [])
            + 1
        )
        self._log(
            STAGE_TIMELINE,
            "时间轴：主画面 %d 段 · 画中画 %d 段 · 字幕 %d 条 · 音频 %d 条"
            % (
                len(plan["shots"]),
                len(plan["overlays"]),
                len(plan["subtitles"].get("cues") or []),
                audio_count,
            ),
            "ok",
        )
        self._log(
            STAGE_TIMELINE,
            "Timeline JSON 已保存：%s" % self.plan_path,
        )

    # ------------------------------------------------------------------
    # 6. 合成
    # ------------------------------------------------------------------

    def _compose_draft(self) -> str:
        canvas = self.plan["canvas"]
        try:
            draft = capcut.create_draft(
                int(canvas["width"]), int(canvas["height"])
            )
        except capcut.CapCutError as error:
            raise PipelineError(str(error))
        self.draft_url = draft["url"]
        self.draft_id = draft["id"]
        self.plan["draftUrl"] = draft["url"]
        self.plan["draftId"] = draft["id"]
        self._log(
            STAGE_RENDER,
            "已创建剪映草稿：%d×%d" % (canvas["width"], canvas["height"]),
        )
        self._add_main_tracks()
        self._add_overlay_tracks()
        self._add_subtitle_tracks()
        self._add_audio_tracks()
        self._add_effect_tracks()
        return draft["url"]

    def _add_main_tracks(self) -> None:
        plan = self.plan
        draft_url = self.draft_url
        shots = plan["shots"]
        uploaded_images: Dict[str, str] = {}
        videos: List[Dict[str, Any]] = []
        images: List[Dict[str, Any]] = []
        image_durations: List[int] = []

        for index, shot in enumerate(shots):
            clip = _clip_by_id(plan["library"], str(shot.get("clipId", "")))
            if not clip:
                continue
            next_clip = None
            next_contiguous = False
            if index + 1 < len(shots):
                next_clip = _clip_by_id(
                    plan["library"], str(shots[index + 1].get("clipId", ""))
                )
                next_contiguous = bool(
                    next_clip
                    and abs(int(shots[index + 1]["startMs"])
                            - int(shot["endMs"])) < 120
                )
            if clip.get("kind") == "video":
                prepared_path = os.path.join(
                    self.work_dir, f"main_{index:03d}.mp4"
                )
                try:
                    ffmpeg.prepare_canvas_video(
                        str(clip["path"]), int(shot.get("sourceInMs", 0)),
                        int(shot["endMs"]) - int(shot["startMs"]),
                        int(plan["canvas"]["width"]),
                        int(plan["canvas"]["height"]),
                        int(plan["canvas"]["fps"]), prepared_path,
                        **self._ffmpeg_kwargs(),
                    )
                except Exception as error:
                    self._log(
                        STAGE_RENDER,
                        "视频「%s」预处理失败，已跳过：%s"
                        % (clip.get("assetName", ""), error),
                        "muted",
                    )
                    continue
                try:
                    url = capcut.upload_file(
                        prepared_path, self.options.api_key
                    )
                except Exception as error:
                    raise PipelineError(str(error))
                video = {
                    "url": url,
                    "width": int(plan["canvas"]["width"]),
                    "height": int(plan["canvas"]["height"]),
                    "startUs": int(shot["startMs"]) * 1000,
                    "endUs": int(shot["endMs"]) * 1000,
                    "volume": 0.0,
                }
                if (self.options.transitions and next_clip
                        and next_clip.get("kind") == "video"
                        and next_contiguous and shot.get("transition")):
                    video["transition"] = str(shot["transition"])
                    video["transitionDurationUs"] = (
                        int(shot.get("transitionMs", 400) or 400) * 1000
                    )
                videos.append(video)
            else:
                cache_key = str(clip.get("id", ""))
                url = uploaded_images.get(cache_key, "")
                if not url:
                    prepared_path = os.path.join(
                        self.work_dir,
                        "main_i_%s.jpg"
                        % util.sanitize_file_component(cache_key, 24),
                    )
                    try:
                        ffmpeg.prepare_canvas_image(
                            str(clip["path"]),
                            int(plan["canvas"]["width"]),
                            int(plan["canvas"]["height"]),
                            prepared_path, **self._ffmpeg_kwargs(),
                        )
                    except Exception as error:
                        self._log(
                            STAGE_RENDER,
                            "图片「%s」预处理失败，已跳过：%s"
                            % (clip.get("assetName", ""), error),
                            "muted",
                        )
                        continue
                    try:
                        url = capcut.upload_file(
                            prepared_path, self.options.api_key
                        )
                    except Exception as error:
                        raise PipelineError(str(error))
                    uploaded_images[cache_key] = url
                image = {
                    "url": url,
                    "width": int(plan["canvas"]["width"]),
                    "height": int(plan["canvas"]["height"]),
                    "startUs": int(shot["startMs"]) * 1000,
                    "endUs": int(shot["endMs"]) * 1000,
                }
                # 片头第一张图片不做淡入，避免配音已经开始但画面还是黑场。
                if int(shot["startMs"]) > 0:
                    image["inAnimation"] = "渐显"
                    image["inAnimationDurationUs"] = 300000
                image["outAnimation"] = "渐隐"
                image["outAnimationDurationUs"] = 300000
                if (self.options.transitions and next_clip
                        and next_clip.get("kind") != "video"
                        and next_contiguous and shot.get("transition")):
                    image["transition"] = str(shot["transition"])
                    image["transitionDurationUs"] = (
                        int(shot.get("transitionMs", 400) or 400) * 1000
                    )
                images.append(image)
                image_durations.append(
                    int(shot["endMs"]) - int(shot["startMs"])
                )

        if not videos and not images:
            raise PipelineError("没有成功预处理的主画面素材。")
        if videos:
            try:
                segment_ids = capcut.add_videos(
                    draft_url, videos, 1.0, 1.0, 1.0, 0, 0
                )
            except Exception as error:
                raise PipelineError(str(error))
            self._log(
                STAGE_RENDER,
                "主视频轨：%d 段" % len(videos), "ok",
            )
        if images:
            try:
                segment_ids = capcut.add_images(draft_url, images, 1.0, 0, 0)
            except Exception as error:
                raise PipelineError(str(error))
            self._log(
                STAGE_RENDER,
                "主图片轨：%d 张" % len(images), "ok",
            )
            # 静态图片轻微推近，避免画面死板。
            keyframes: List[Dict[str, Any]] = []
            for index in range(min(len(segment_ids), len(image_durations))):
                segment_id = segment_ids[index]
                duration_us = image_durations[index] * 1000
                keyframes.extend([
                    {"segmentId": segment_id, "property": "KFTypeScaleX",
                     "offsetUs": 0, "value": 1.0},
                    {"segmentId": segment_id, "property": "KFTypeScaleY",
                     "offsetUs": 0, "value": 1.0},
                    {"segmentId": segment_id, "property": "KFTypeScaleX",
                     "offsetUs": duration_us, "value": 1.05},
                    {"segmentId": segment_id, "property": "KFTypeScaleY",
                     "offsetUs": duration_us, "value": 1.05},
                ])
            if keyframes:
                try:
                    capcut.add_keyframes(draft_url, keyframes)
                except Exception as error:
                    self._log(
                        STAGE_RENDER,
                        "图片推近关键帧写入失败，画面保持静态：%s" % error,
                        "muted",
                    )

    def _add_overlay_tracks(self) -> None:
        plan = self.plan
        if not plan["overlays"]:
            return
        # 按「位置 + 类型」分组，每组一次 add_videos / add_images 调用。
        group_keys: List[Tuple[str, str]] = []
        groups: Dict[int, List[int]] = {}
        for index, overlay in enumerate(plan["overlays"]):
            clip = _clip_by_id(
                plan["library"], str(overlay.get("clipId", ""))
            )
            if not clip:
                continue
            key = (str(overlay.get("position", "top_right")),
                   str(clip.get("kind", "video")))
            if key not in group_keys:
                group_keys.append(key)
            group_index = group_keys.index(key)
            groups.setdefault(group_index, []).append(index)

        canvas_width = int(plan["canvas"]["width"])
        canvas_height = int(plan["canvas"]["height"])
        prepared = 0
        for group_index, key in enumerate(group_keys):
            position, _kind = key
            transform_x, transform_y = self._overlay_transform(
                position, canvas_width, canvas_height
            )
            videos: List[Dict[str, Any]] = []
            images: List[Dict[str, Any]] = []
            for overlay_index in groups.get(group_index, []):
                overlay = plan["overlays"][overlay_index]
                clip = _clip_by_id(
                    plan["library"], str(overlay.get("clipId", ""))
                )
                if not clip:
                    continue
                if clip.get("kind") == "video":
                    prepared_path = os.path.join(
                        self.work_dir, f"overlay_{overlay_index}.mp4"
                    )
                    try:
                        ffmpeg.prepare_canvas_video(
                            str(clip["path"]), int(overlay.get("sourceInMs", 0)),
                            int(overlay["endMs"]) - int(overlay["startMs"]),
                            canvas_width, canvas_height,
                            int(plan["canvas"]["fps"]), prepared_path,
                            **self._ffmpeg_kwargs(),
                        )
                    except Exception as error:
                        self._log(
                            STAGE_RENDER,
                            "画中画「%s」预处理失败，已跳过：%s"
                            % (clip.get("assetName", ""), error),
                            "muted",
                        )
                        continue
                    try:
                        url = capcut.upload_file(
                            prepared_path, self.options.api_key
                        )
                    except Exception as error:
                        raise PipelineError(str(error))
                    videos.append({
                        "url": url,
                        "width": canvas_width,
                        "height": canvas_height,
                        "startUs": int(overlay["startMs"]) * 1000,
                        "endUs": int(overlay["endMs"]) * 1000,
                        "volume": 0.0,
                    })
                else:
                    prepared_path = os.path.join(
                        self.work_dir, f"overlay_i_{overlay_index}.jpg"
                    )
                    try:
                        ffmpeg.prepare_canvas_image(
                            str(clip["path"]), canvas_width, canvas_height,
                            prepared_path, **self._ffmpeg_kwargs(),
                        )
                    except Exception as error:
                        self._log(
                            STAGE_RENDER,
                            "画中画「%s」预处理失败，已跳过：%s"
                            % (clip.get("assetName", ""), error),
                            "muted",
                        )
                        continue
                    try:
                        url = capcut.upload_file(
                            prepared_path, self.options.api_key
                        )
                    except Exception as error:
                        raise PipelineError(str(error))
                    images.append({
                        "url": url,
                        "width": canvas_width,
                        "height": canvas_height,
                        "startUs": int(overlay["startMs"]) * 1000,
                        "endUs": int(overlay["endMs"]) * 1000,
                        "inAnimation": "渐显",
                        "inAnimationDurationUs": 220000,
                        "outAnimation": "渐隐",
                        "outAnimationDurationUs": 220000,
                    })
                prepared += 1
            if videos:
                try:
                    capcut.add_videos(
                        self.draft_url, videos, OVERLAY_SCALE, OVERLAY_SCALE,
                        1.0, transform_x, transform_y,
                    )
                except Exception as error:
                    self._log(
                        STAGE_RENDER,
                        "画中画视频轨写入失败，已跳过：%s" % error,
                        "muted",
                    )
            if images:
                try:
                    capcut.add_images(
                        self.draft_url, images, OVERLAY_SCALE,
                        transform_x, transform_y,
                    )
                except Exception as error:
                    self._log(
                        STAGE_RENDER,
                        "画中画图片轨写入失败，已跳过：%s" % error,
                        "muted",
                    )
        if prepared > 0:
            self._log(
                STAGE_RENDER,
                "画中画就绪：%d 处 · 缩放 %s" % (prepared, OVERLAY_SCALE),
                "ok",
            )

    @staticmethod
    def _overlay_transform(position: str, canvas_width: int,
                           canvas_height: int) -> Tuple[int, int]:
        margin = util.qt_round(min(canvas_width, canvas_height) * 0.04)
        half_width = util.qt_round(canvas_width * OVERLAY_SCALE / 2.0)
        half_height = util.qt_round(canvas_height * OVERLAY_SCALE / 2.0)
        x = max(margin, canvas_width // 2 - half_width - margin)
        y = max(margin, canvas_height // 2 - half_height - margin)
        if position == "top_left":
            return -x, y
        if position == "bottom_left":
            return -x, -y
        if position == "bottom_right":
            return x, -y
        return x, y

    def _add_subtitle_tracks(self) -> None:
        plan = self.plan
        subtitles = plan["subtitles"]
        draft_url = self.draft_url
        if subtitles.get("titleFx") and subtitles.get("titleText"):
            style = {
                "font": capcut.DEFAULT_CAPTION_FONT,
                "fontSize": 14,
                "textColor": "#FFFFFF",
                "borderColor": "#000000",
                "borderAlpha": 0.35,
                "borderWidth": 20.0,
                "alignment": 1,
                "transformY": int(plan["canvas"]["height"]) * 0.30,
                "bold": True,
                "hasBackground": True,
                "backgroundColor": "#000000",
                "backgroundAlpha": 0.35,
            }
            title = {
                "startUs": int(subtitles.get("titleStartMs", 0)) * 1000,
                "endUs": int(subtitles.get("titleEndMs", 0)) * 1000,
                "text": str(subtitles.get("titleText", "")),
                "inAnimation": "渐显",
                "inAnimationDurationUs": 200000,
            }
            try:
                capcut.add_captions(draft_url, [title], style)
            except Exception as error:
                self._log(
                    STAGE_RENDER,
                    "标题花字写入失败，已跳过：%s" % error, "muted",
                )
        cues = subtitles.get("cues") or []
        if not cues:
            return

        height = int(plan["canvas"]["height"])
        width = int(plan["canvas"]["width"])
        portrait = height >= width
        preset = str(subtitles.get("preset", "keyword"))
        style: Dict[str, Any] = {
            "font": capcut.DEFAULT_CAPTION_FONT,
            "alignment": 1,
        }
        if preset == "big":
            style.update({
                "fontSize": 16 if portrait else 14,
                "textColor": "#FFFFFF",
                "borderColor": "#000000",
                "borderAlpha": 0.45,
                "borderWidth": 26.0,
                "transformY": -height * 0.36,
                "bold": True,
            })
        elif preset == "minimal":
            style.update({
                "fontSize": 9 if portrait else 8,
                "textColor": "#FFFFFF",
                "hasShadow": True,
                "transformY": -height * 0.41,
            })
        else:
            style.update({
                "fontSize": 11 if portrait else 10,
                "textColor": "#FFFFFF",
                "borderColor": "#000000",
                "borderAlpha": 0.35,
                "borderWidth": 18.0,
                "transformY": -height * 0.40,
            })
        captions: List[Dict[str, Any]] = []
        for cue in cues:
            caption = {
                "startUs": int(cue["startMs"]) * 1000,
                "endUs": int(cue["endMs"]) * 1000,
                "text": str(cue.get("text", "")),
                "inAnimation": str(cue.get("animation", "")),
                "inAnimationDurationUs": 180000,
            }
            keywords = cue.get("keywords") or []
            if keywords:
                caption["keyword"] = "|".join(str(item) for item in keywords)
                caption["keywordColor"] = "#FFD166"
                if preset == "keyword":
                    caption["keywordFontSize"] = 13 if portrait else 12
            captions.append(caption)
        try:
            capcut.add_captions(draft_url, captions, style)
        except Exception as error:
            raise PipelineError(str(error))
        self._log(
            STAGE_RENDER,
            "字幕轨：%d 条 · %s"
            % (len(captions),
               subtitles_module.subtitle_preset_name(preset)),
            "ok",
        )

    def _add_audio_tracks(self) -> None:
        plan = self.plan
        draft_url = self.draft_url
        tts_path = str(self.plan.get("ttsPath", ""))
        if not tts_path or not os.path.isfile(tts_path):
            raise PipelineError("配音文件不存在，无法写入音频轨。")
        try:
            voice_url = capcut.upload_file(
                tts_path, self.options.api_key
            )
        except Exception as error:
            raise PipelineError(str(error))
        duration_us = int(plan["durationMs"]) * 1000
        voice = {
            "url": voice_url,
            "startUs": 0,
            "endUs": duration_us,
            "durationUs": duration_us,
            "volume": 1.0,
        }
        try:
            capcut.add_audios(draft_url, [voice])
        except Exception as error:
            raise PipelineError(str(error))
        self._log(
            STAGE_RENDER,
            "配音轨已写入 · %s" % util.format_elapsed(plan["durationMs"]),
            "ok",
        )

        audio_plan = plan["audio"]
        # 素材服务签名 URL 只有 24 小时有效期：写轨前按 resourceId 实时重新
        # 通过 AK/SK 获取最新地址，禁止复用旧计划/上一轮成片保存的 URL。
        if audio_plan.get("sfxEnabled") and audio_plan.get("sfx"):
            sfx: List[Dict[str, Any]] = []
            fresh_catalog: Optional[List[Dict[str, Any]]] = None
            for cue in audio_plan["sfx"]:
                if int(cue["endMs"]) <= int(cue["startMs"]):
                    continue
                rid = str(cue.get("resourceId", "") or "").strip()
                fresh_url = ""
                try:
                    if rid:
                        fresh_url = assets.resource_url(rid)
                    else:
                        if fresh_catalog is None:
                            fresh_catalog = assets.list_sfx()
                        for item in fresh_catalog:
                            if item.get("name") == cue.get("name"):
                                fresh_url = str(item.get("url", "") or "")
                                cue["resourceId"] = str(item.get("resourceId", "") or "")
                                break
                        if not fresh_url:
                            raise assets.AssetsError("音效目录中找不到同名资源")
                except Exception as error:
                    self._log(
                        STAGE_RENDER,
                        "音效「%s」地址重新获取失败，已跳过：%s"
                        % (cue.get("name", ""), error), "muted",
                    )
                    continue
                cue["url"] = fresh_url
                sfx.append({
                    "url": fresh_url,
                    "startUs": int(cue["startMs"]) * 1000,
                    "endUs": int(cue["endMs"]) * 1000,
                    "durationUs": max(0, int(cue.get("durationMs", 0) or 0)) * 1000,
                    "volume": float(cue.get("volume", SFX_VOLUME)),
                })
            if sfx:
                try:
                    capcut.add_audios(draft_url, sfx)
                except Exception as error:
                    self._log(
                        STAGE_RENDER,
                        "音效写入失败，已跳过：%s" % error, "muted",
                    )
                else:
                    self._log(
                        STAGE_RENDER,
                        "音效轨：%d 处" % len(sfx),
                    )

        bgm = audio_plan.get("bgm") or {}
        has_bgm = bool(bgm.get("resourceId") or bgm.get("url") or bgm.get("name"))
        if audio_plan.get("bgmEnabled") and has_bgm:
            fresh_url = ""
            rid = str(bgm.get("resourceId", "") or "").strip()
            try:
                if rid:
                    fresh_url = assets.resource_url(rid)
                else:
                    track = assets.random_bgm()
                    fresh_url = str(track.get("url", "") or "").strip()
                    if not fresh_url:
                        raise assets.AssetsError("素材服务返回空地址")
                    bgm["resourceId"] = str(track.get("resourceId", "") or "")
                    if track.get("name"):
                        bgm["name"] = track.get("name")
                    if int(track.get("durationMs", 0) or 0) > 0:
                        bgm["durationMs"] = int(track.get("durationMs", 0) or 0)
            except Exception as error:
                self._log(
                    STAGE_RENDER,
                    "BGM 地址重新获取失败，已跳过：%s" % error, "muted",
                )
            else:
                bgm["url"] = fresh_url
                track_ms = int(bgm.get("durationMs", 0) or 0)
                bgm_audios: List[Dict[str, Any]] = []
                if track_ms <= 0:
                    bgm_audios.append({
                        "url": fresh_url,
                        "startUs": 0,
                        "endUs": int(plan["durationMs"]) * 1000,
                        "volume": float(bgm.get("volume", BGM_VOLUME)),
                    })
                else:
                    # BGM 短于成片时循环铺满；每段首尾相接，避免同一批音频重叠。
                    cursor = 0
                    while cursor < int(plan["durationMs"]):
                        end = min(int(plan["durationMs"]), cursor + track_ms)
                        bgm_audios.append({
                            "url": fresh_url,
                            "startUs": cursor * 1000,
                            "endUs": end * 1000,
                            "durationUs": (end - cursor) * 1000,
                            "volume": float(bgm.get("volume", BGM_VOLUME)),
                        })
                        cursor = end
                if bgm_audios:
                    try:
                        capcut.add_audios(draft_url, bgm_audios)
                    except Exception as error:
                        self._log(
                            STAGE_RENDER,
                            "BGM 写入失败，已跳过：%s" % error, "muted",
                        )
                    else:
                        self._log(
                            STAGE_RENDER,
                            "BGM 轨：%d 段 · 音量 %d"
                            % (
                                len(bgm_audios),
                                util.qt_round(
                                    float(bgm.get("volume", BGM_VOLUME)) * 100
                                ),
                            ),
                        )

    def _add_effect_tracks(self) -> None:
        plan = self.plan
        if not plan["filters"] and not plan["effects"]:
            return
        if plan["effects"]:
            effects = [
                {
                    "title": cue["title"],
                    "startUs": int(cue["startMs"]) * 1000,
                    "endUs": int(cue["endMs"]) * 1000,
                }
                for cue in plan["effects"]
            ]
            try:
                capcut.add_effects(self.draft_url, effects)
            except Exception as error:
                self._log(
                    STAGE_RENDER,
                    "视频特效写入失败，已跳过：%s" % error, "muted",
                )
            else:
                self._log(
                    STAGE_RENDER,
                    "视频特效：%d 个" % len(effects),
                )
        if plan["filters"]:
            filters = [
                {
                    "title": cue["title"],
                    "startUs": int(cue["startMs"]) * 1000,
                    "endUs": int(cue["endMs"]) * 1000,
                    "intensity": float(cue.get("intensity", 35.0)),
                }
                for cue in plan["filters"]
            ]
            try:
                capcut.add_filters(self.draft_url, filters)
            except Exception as error:
                self._log(
                    STAGE_RENDER,
                    "滤镜写入失败，已跳过：%s" % error, "muted",
                )
            else:
                self._log(
                    STAGE_RENDER,
                    "滤镜：%s" % str(plan["filters"][0]["title"]),
                )

    def _render_and_download(self, draft_url: str, output_path: str
                             ) -> Tuple[str, str, str]:
        try:
            capcut.gen_video(draft_url, self.options.api_key)
        except Exception as error:
            raise PipelineError(str(error))
        canvas = self.plan["canvas"]
        self._log(
            STAGE_RENDER,
            "已提交云渲染：%d×%d · %dfps · %s"
            % (
                canvas["width"], canvas["height"], canvas["fps"],
                util.format_elapsed(self.plan["durationMs"]),
            ),
        )
        started = time.monotonic()
        last_reported = -1
        completed = False
        while time.monotonic() - started < RENDER_TIMEOUT_SECONDS:
            try:
                status = capcut.gen_video_status(draft_url)
            except Exception as error:
                self._log(
                    STAGE_RENDER, f"查询渲染状态失败：{error}", "muted"
                )
            else:
                if status.get("status") == "failed":
                    raise PipelineError(
                        "云渲染失败：%s"
                        % (status.get("errorMessage") or "未知原因")
                    )
                if status.get("status") == "completed":
                    completed = True
                    break
                progress = int(status.get("progress", 0) or 0)
                if progress >= last_reported + 20:
                    last_reported = progress
                    self._log(
                        STAGE_RENDER,
                        "云渲染 %d%%" % progress,
                    )
            time.sleep(RENDER_POLL_SECONDS)
        if not completed:
            raise PipelineError(
                "云渲染超时（超过 30 分钟），请稍后在剪映草稿中查看。"
            )
        try:
            final_status = capcut.gen_video_status(draft_url)
        except Exception as error:
            raise PipelineError(str(error))
        video_url = str(final_status.get("videoUrl", "")).strip()
        if not video_url:
            raise PipelineError("云渲染完成但未返回成片地址。")
        self._log(STAGE_RENDER, "渲染完成，正在下载成片…", "ok")
        ok, error = http_client.download_to_file(
            video_url, output_path, timeout=30 * 60
        )
        if not ok:
            raise PipelineError(f"成片下载失败：{error}")
        self._log(
            STAGE_RENDER,
            "成片已保存：%s · %s"
            % (output_path, util.format_file_size(os.path.getsize(output_path))),
            "ok",
        )

        draft_path = ""
        if self.options.download_draft:
            self._log(STAGE_RENDER, "正在下载剪映草稿…")
            title = str(
                (self.plan.get("semantics") or {}).get("title", "")
            ).strip() or "智能混剪"
            try:
                draft_path = draft_download.download_draft(
                    self.draft_id, title, self.options.draft_dir,
                    progress=lambda text: self._log(
                        STAGE_RENDER, text, "info"
                    ),
                )
                self._log(
                    STAGE_RENDER,
                    "剪映草稿已写入：%s" % draft_path,
                    "ok",
                )
            except Exception as error:
                self._log(
                    STAGE_RENDER,
                    "剪映草稿下载失败，成片可正常使用：%s" % error,
                    "muted",
                )

        preview_path = ""
        preview_dir = os.path.join(self.options.cache_dir, "previews")
        util.ensure_dir(preview_dir)
        preview_file = os.path.join(
            preview_dir, f"preview_{util.current_ms()}.jpg"
        )
        preview_at = min(
            1200, max(300, int(self.plan["durationMs"]) // 3)
        )
        try:
            ffmpeg.extract_thumbnail(
                output_path, preview_at, preview_file, **self._ffmpeg_kwargs()
            )
            preview_path = preview_file
        except Exception as error:
            self._log(
                STAGE_RENDER,
                "成片首帧预览生成失败：%s" % error,
                "muted",
            )
        return output_path, draft_path, preview_path

    # ------------------------------------------------------------------
    # 结果
    # ------------------------------------------------------------------

    def _make_result(self, plan: Dict[str, Any], video_path: str,
                     draft_path: str, preview_path: str) -> Dict[str, Any]:
        now = util.current_ms()
        semantics = plan.get("semantics") or {}
        meta = studio.style_meta(str(plan.get("style", "planting")))
        voice = studio.get_voice(str(plan.get("voiceId", "")))
        result: Dict[str, Any] = {
            "id": f"mixcut-{now}",
            "projectName": str(meta.get("projectName", "")) + " · 智能混剪",
            "title": str(semantics.get("title", "")).strip() or meta.get("title", ""),
            "description": (
                str(semantics.get("description", "")).strip()
                or meta.get("description", "")
            ),
            "tags": list(semantics.get("tags") or []) or list(meta.get("tags") or []),
            "captionTitle": meta.get("captionTitle", ""),
            "voiceId": plan.get("voiceId", studio.DEFAULT_VOICE_ID),
            "style": studio.style_index(str(plan.get("style", "planting"))),
            "ratio": plan["canvas"]["ratio"],
            "durationLabel": util.format_elapsed(plan["durationMs"]),
            "fileSize": util.format_file_size(
                os.path.getsize(video_path) if os.path.isfile(video_path) else 0
            ),
            "generatedAt": now,
            "scriptPrompt": plan.get("scriptPrompt", ""),
            "script": plan.get("script", ""),
            "sceneCount": len(plan["shots"]) + len(plan["overlays"]),
            "subtitleCount": len(plan["subtitles"].get("cues") or []),
            "sfxCount": len(plan["audio"].get("sfx") or []),
            "bgm": (
                "未获取" if plan["audio"].get("bgmEnabled")
                else "未启用"
            ) if not (plan["audio"].get("bgm") or {}).get("url")
            else str(plan["audio"]["bgm"].get("name", "")),
            "draftGenerated": bool(draft_path),
            "filePath": video_path,
            "previewPath": preview_path,
            "draftPath": draft_path,
            "draftId": self.draft_id,
            "editPlanPath": self.plan_path,
            "videoCodec": media.video_codec_name(
                video_path, **self._ffmpeg_kwargs()
            ),
            "outputBoth": bool(self.options.download_draft),
            "materials": [],
            "highlights": [],
        }

        for material in self.options.materials:
            matched = None
            for asset in plan["library"]:
                if (asset.get("id") == material.get("id")
                        or asset.get("path") == material.get("filePath")):
                    matched = asset
                    break
            if not matched:
                continue
            item = dict(material)
            item["durationMs"] = (
                int(matched.get("durationMs", 0) or 0)
                if matched.get("kind") == "video" else 0
            )
            item["resolution"] = "%d×%d" % (
                int(matched.get("width", 0) or 0),
                int(matched.get("height", 0) or 0),
            )
            item["shots"] = len(matched.get("clips") or [])
            item["scenes"] = list(matched.get("scenes") or [])[:4]
            item["topics"] = list(matched.get("tags") or [])[:5]
            if not str(item.get("size", "")).strip():
                item["size"] = util.format_file_size(
                    os.path.getsize(str(matched.get("path", "")))
                    if os.path.isfile(str(matched.get("path", ""))) else 0
                )
            result["materials"].append(item)

        video_count = sum(
            1 for material in result["materials"]
            if material.get("kind") == "video"
        )
        image_count = sum(
            1 for material in result["materials"]
            if material.get("kind") == "image"
        )
        video_duration = sum(
            int(material.get("durationMs", 0) or 0)
            for material in result["materials"]
            if material.get("kind") == "video"
        )
        clip_count = sum(
            len(asset.get("clips") or []) for asset in plan["library"]
        )
        result["sourceLabel"] = (
            "素材 · %d 个（%d 视频 / %d 图片）· %d 个镜头"
            % (len(result["materials"]), video_count, image_count, clip_count)
        )
        if len(result["materials"]) == 1:
            first = result["materials"][0]
            result["sourceLabel"] = "%s · %s · %d 个镜头" % (
                first.get("name", ""),
                util.format_elapsed(video_duration)
                if first.get("kind") == "video"
                else str(first.get("resolution", "")),
                clip_count,
            )

        transition_count = sum(
            1 for shot in plan["shots"] if shot.get("transition")
        )
        result["highlights"] = [
            ["配音音色", "%s · %s" % (voice.get("name", ""), voice.get("label", ""))],
            ["镜头匹配", "%d 个 · %d 处画中画"
             % (len(plan["shots"]), len(plan["overlays"]))],
            ["智能字幕", "%d 条 · %s"
             % (
                 result["subtitleCount"],
                 subtitles_module.subtitle_preset_name(
                     str(plan["subtitles"].get("preset", "keyword"))
                 ),
             )],
            ["卡点音效", "%d 处" % result["sfxCount"]],
            ["智能包装", "%d 个转场%s"
             % (
                 transition_count,
                 "" if not plan["filters"]
                 else " · 滤镜「%s」" % plan["filters"][0].get("title", ""),
             )],
            ["BGM", result["bgm"]],
        ]
        return result
