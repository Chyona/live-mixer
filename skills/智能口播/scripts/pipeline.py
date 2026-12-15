"""智能口播一键包装流水线。

严格对应 LiveMix/src/oral/OralPipelineService.cpp：
1. 人声处理：剪气口（默认开启）→ 降噪（默认关闭）；
2. 理解：ASR → 语义分析 → 素材理解 → 镜头规划 → 字幕系统；
3. 生成：固化成 Edit Plan / Timeline JSON；
4. 合成：剪映小助手落轨、封面图生图、云渲染、下载成片；
5. 输出「成片 + 剪映草稿」（默认只输出成片，草稿保留在服务端）。
"""

from __future__ import annotations

import copy
import os
import shutil
import sys
import time
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional, Tuple

import asr
import assets
import capcut
import cover as cover_client
import ffmpeg
import http_client
import llm
import media
import plan as plan_module
import probe
import shots as shots_module
import sfx_catalog
import subtitles as subtitles_module
import trim as trim_module
import util
from config import OralConfig

STAGE_ANALYZE = "理解口播"
STAGE_MATCH = "匹配素材"
STAGE_COMPOSE = "智能包装"
STAGE_RENDER = "渲染成片"
SFX_VOLUME = 0.1
BGM_VOLUME = 0.12
MAX_SFX_COUNT = 8
RENDER_POLL_SECONDS = 4
RENDER_TIMEOUT_SECONDS = 30 * 60
COVER_END_MS = 10
ANALYSIS_CACHE_VERSION = 1


class PipelineError(RuntimeError):
    pass


@dataclass
class OralOptions:
    source_path: str
    source_name: str
    materials: List[Dict[str, Any]] = field(default_factory=list)
    ratio: str = "9:16"
    density: str = "medium"
    subtitle_style: str = "keyword"
    transitions: bool = True
    title_fx: bool = True
    bgm: bool = True
    sfx: bool = True
    breath_cut: bool = True
    breath_cut_instruction: str = ""
    denoise: bool = False
    denoise_level: str = "strong"
    output_both: bool = False
    output_dir: str = ""
    cache_dir: str = ""
    draft_dir: str = ""
    api_key: str = ""
    api_url: str = ""
    run_id: int = 0
    ffmpeg_path: str = ""
    keep_work: bool = False

    @classmethod
    def from_config(cls, config: OralConfig, source_path: str,
                    source_name: str, materials: List[Dict[str, Any]],
                    **overrides: Any) -> "OralOptions":
        options = cls(
            source_path=os.path.abspath(source_path),
            source_name=source_name,
            materials=materials,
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
        # 与客户端输入框一致：额外删除指令最多 200 个 UTF-16 code unit。
        options.breath_cut_instruction = util.truncate_utf16(
            str(options.breath_cut_instruction or "").strip(), 200
        )
        return options


def make_materials(paths: List[str], ffmpeg_configured: str = ""
                   ) -> Tuple[List[Dict[str, Any]], List[str]]:
    """把本地路径转换成客户端 OralMaterial 结构；最多 24 个。"""
    image_suffixes = {"png", "jpg", "jpeg", "webp", "gif", "bmp"}
    video_suffixes = {"mp4", "mov", "m4v", "mkv", "avi", "webm"}
    # 与 StudioData::oralMaterialFromFile 的展示用预设一致。
    visuals = ["serum", "swatch", "face", "city", "bag", "sun"]
    palettes = [
        ("#ffd8a15a", "#ff5a3520"),
        ("#ffdfb6a0", "#ff6b3f3f"),
        ("#ffa9c7b2", "#ff2d4439"),
        ("#ff829ccc", "#ff29364f"),
        ("#ffd6a080", "#ff4b3227"),
        ("#ffc7a1c9", "#ff3b2943"),
    ]
    materials: List[Dict[str, Any]] = []
    skipped: List[str] = []
    now_ms = util.current_ms()
    for path in paths:
        if len(materials) >= 24:
            skipped.append(path + "（超过 24 个上限）")
            continue
        absolute = os.path.abspath(os.path.expanduser(path))
        if not os.path.isfile(absolute):
            skipped.append(path)
            continue
        suffix = os.path.splitext(absolute)[1].lstrip(".").lower()
        if suffix in image_suffixes:
            kind = "图片"
            is_video = False
        elif suffix in video_suffixes:
            kind = "视频"
            is_video = True
        else:
            skipped.append(path)
            continue
        name = os.path.splitext(os.path.basename(absolute))[0]
        if not name:
            name = os.path.basename(absolute)
        index = len(materials)
        palette = palettes[index % len(palettes)]
        materials.append({
            "id": f"upload-{now_ms}-{index}",
            "name": util.truncate_utf16(name, 16),
            "tag": "视频素材" if is_video else "图片素材",
            "kind": kind,
            "duration": "",
            "visual": visuals[index % len(visuals)],
            "filePath": absolute,
            "paletteFrom": palette[0],
            "paletteTo": palette[1],
        })
    return materials, skipped


def project_name(plan: Dict[str, Any]) -> str:
    semantics = plan.get("semantics") or {}
    title = str(semantics.get("title", "")).strip()
    if not title and str(plan.get("sourceName", "")).strip():
        title = os.path.splitext(os.path.basename(str(plan.get("sourceName", ""))))[0]
    if not title:
        fallback = plan.get("originalSourcePath") or plan.get("sourcePath") or ""
        title = os.path.splitext(os.path.basename(str(fallback)))[0]
    title = util.truncate_utf16(title, 12)
    if not title:
        title = "口播成片"
    return title + " · 智能口播"


def safe_file_name(plan: Dict[str, Any]) -> str:
    file_name = project_name(plan).replace(" · ", "_")
    file_name = util.sanitize_file_component(file_name, 48)
    if not file_name:
        file_name = "口播成片"
    return file_name


def _subtitle_preset_name(preset: str) -> str:
    if preset == "keyword":
        return "智能关键词"
    if preset == "big":
        return "大字强调"
    return "极简白字"


def _denoise_level_name(level: str) -> str:
    return {"light": "轻度", "standard": "标准", "strong": "强力"}.get(
        level, "标准"
    )


def _clamp_speech_to_duration(speech: Dict[str, Any], duration_ms: int) -> bool:
    if not speech or duration_ms <= 0:
        return False
    speech["durationMs"] = duration_ms
    clamped: List[Dict[str, Any]] = []
    for utterance in speech.get("utterances") or []:
        start_ms = int(utterance.get("startMs", 0))
        if start_ms >= duration_ms:
            continue
        end_ms = min(int(utterance.get("endMs", 0)), duration_ms)
        if end_ms <= start_ms:
            continue
        utterance["endMs"] = end_ms
        for word in utterance.get("words") or []:
            word["startMs"] = min(int(word.get("startMs", 0)), end_ms)
            word["endMs"] = min(int(word.get("endMs", 0)), end_ms)
        clamped.append(utterance)
    if not clamped:
        return False
    speech["utterances"] = clamped
    return True


def _normalize_semantic_times(semantics: Dict[str, Any], duration_ms: int) -> None:
    segments_value = semantics.get("segments")
    segments = [
        segment for segment in segments_value
        if isinstance(segment, dict)
    ] if isinstance(segments_value, list) else []
    segments.sort(key=lambda segment: int(segment.get("startMs", 0)))
    cursor = 0
    for segment in segments:
        segment["startMs"] = max(
            cursor,
            min(int(segment.get("startMs", 0)), max(0, duration_ms - 300)),
        )
        segment["endMs"] = min(
            max(int(segment["startMs"]) + 300, int(segment.get("endMs", 0))),
            duration_ms,
        )
        cursor = int(segment["endMs"])
    emphasis_value = semantics.get("emphasis")
    emphasis_items = [
        item for item in emphasis_value if isinstance(item, dict)
    ] if isinstance(emphasis_value, list) else []
    for emphasis in emphasis_items:
        emphasis["startMs"] = max(
            0, min(int(emphasis.get("startMs", 0)), max(0, duration_ms - 100))
        )
        emphasis["endMs"] = min(
            max(int(emphasis["startMs"]) + 100, int(emphasis.get("endMs", 0))),
            duration_ms,
        )
    semantics["emphasis"] = emphasis_items
    if not segments:
        segments.append({
            "startMs": 0,
            "endMs": max(1000, duration_ms),
            "title": semantics.get("title") or "口播内容",
            "summary": "",
            "type": "point",
            "keywords": [],
            "visualHint": "",
        })
    semantics["segments"] = segments


def _overlaps_any(candidate: Dict[str, Any],
                  existing: List[Dict[str, Any]]) -> bool:
    for cue in existing:
        if (
            int(candidate["startMs"]) < int(cue["endMs"])
            and int(cue["startMs"]) < int(candidate["endMs"])
        ):
            return True
    return False


class OralPipeline:
    def __init__(self, options: OralOptions, config: OralConfig,
                 progress=None, quiet: bool = False) -> None:
        self.options = options
        self.config = config
        self.run_id = options.run_id or util.current_ms()
        self.started_at = util.current_ms()
        self.logs: List[Dict[str, Any]] = []
        self.progress = progress
        self.quiet = quiet
        self.work_dir = ""
        self.analysis_frame_dir = ""
        self.edit_plan_path = ""
        self.draft_id = ""
        self.trim_stats: Dict[str, Any] = self._empty_trim_stats()
        self.denoise_applied = False
        self._log_callback = progress

    # ------------------------------------------------------------------
    # 日志与目录
    # ------------------------------------------------------------------

    @staticmethod
    def _empty_trim_stats() -> Dict[str, Any]:
        return {
            "fillerCount": 0,
            "silenceCount": 0,
            "removedMs": 0,
            "sourceDurationMs": 0,
            "outputDurationMs": 0,
            "keepRangeCount": 0,
            "fillerCutsRejected": False,
        }

    def _log(self, stage: str, text: str, tone: str = "info") -> None:
        entry = {
            "id": f"{self.run_id}-{len(self.logs)}",
            "stage": stage,
            "atMs": util.current_ms() - self.started_at,
            "text": text,
            "tone": tone,
        }
        self.logs.append(entry)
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
        if not self.options.api_key.strip():
            raise PipelineError("请先配置 API 密钥（LIVEMIX_API_KEY 或 ~/.livemix/config.json）。")
        if not os.path.isfile(self.options.source_path):
            raise PipelineError(f"口播视频不存在：{self.options.source_path}")

        self._log(
            STAGE_ANALYZE,
            "一键包装："
            + (
                "先剪口气、再降噪"
                if self.options.breath_cut and self.options.denoise
                else (
                    "先剪口气"
                    if self.options.breath_cut
                    else ("先降噪" if self.options.denoise else "直接使用原片")
                )
            )
            + "，再进入现有成片流程",
            "info",
        )

        media_source, trim_stats, source_speech = self._trim_filler_words()
        self.trim_stats = trim_stats
        if self.options.breath_cut:
            if int(trim_stats.get("removedMs", 0)) > 0:
                self._log(
                    STAGE_ANALYZE,
                    "剪口气完成：删除 %d 处语气词、%d 段静音，时长 %s → %s（节省 %s）"
                    % (
                        trim_stats.get("fillerCount", 0),
                        trim_stats.get("silenceCount", 0),
                        util.format_elapsed(trim_stats.get("sourceDurationMs", 0)),
                        util.format_elapsed(trim_stats.get("outputDurationMs", 0)),
                        util.format_elapsed(trim_stats.get("removedMs", 0)),
                    ),
                    "ok",
                )
            else:
                self._log(STAGE_ANALYZE, "剪口气未产生裁剪，继续使用原片", "info")

        self._log(
            STAGE_ANALYZE,
            "读取" + ("处理后的人声口播" if media_source != self.options.source_path
                        else "口播原片"),
            "info",
        )
        edit_plan = self._ensure_analysis(
            media_source, source_speech, int(trim_stats.get("removedMs", 0)) <= 0
        )

        self._log(
            STAGE_COMPOSE,
            f"字幕系统：{len(edit_plan['subtitles']['cues'])} 条 · "
            f"{_subtitle_preset_name(edit_plan['subtitles']['preset'])}",
            "ai",
        )
        self._build_audio_plan(edit_plan)
        self._log(STAGE_COMPOSE, "已生成 Edit Plan / Timeline JSON", "ok")
        self._save_plan(edit_plan)

        self._compose(edit_plan)
        self._save_plan(edit_plan)

        output_path, draft_path, preview_path = self._render(edit_plan)
        result = self._make_result(edit_plan, output_path, draft_path, preview_path)
        if self.work_dir and not self.options.keep_work:
            shutil.rmtree(self.work_dir, ignore_errors=True)
        message = "智能口播成片已生成并自动下载"
        if draft_path:
            message += "，剪映草稿已写入本地目录"
        return {
            "ok": True,
            "message": message,
            "result": result,
            "edit_plan_path": self.edit_plan_path,
            "draft_url": edit_plan.get("draftUrl", ""),
            "draft_id": self.draft_id,
            "logs": self.logs,
        }

    # ------------------------------------------------------------------
    # 人声处理
    # ------------------------------------------------------------------

    def _trim_filler_words(self) -> Tuple[str, Dict[str, Any], Dict[str, Any]]:
        source_path = self.options.source_path
        stats = self._empty_trim_stats()
        source_speech: Dict[str, Any] = {}
        if not self.options.breath_cut and not self.options.denoise:
            return source_path, stats, source_speech

        prepared_path = source_path
        if self.options.breath_cut:
            prepared_path, stats, source_speech = self._trim_breath_cuts(source_path)
        else:
            duration_ms = probe.media_duration_ms(
                source_path, **self._ffmpeg_kwargs()
            )
            if duration_ms and duration_ms > 0:
                stats["sourceDurationMs"] = duration_ms
                stats["outputDurationMs"] = duration_ms

        if self.options.denoise:
            try:
                denoised_path = self._denoise_voice(
                    prepared_path, self.options.denoise_level
                )
                prepared_path = denoised_path
                self.denoise_applied = True
            except Exception as error:  # 降噪失败不阻断成片
                self._log(
                    STAGE_ANALYZE,
                    f"降噪失败，改用未降噪人声继续成片：{error}",
                    "muted",
                )
        return prepared_path, stats, source_speech

    def _trim_stats_path(self, trimmed_path: str) -> str:
        return trimmed_path + ".trim.json"

    def _load_trim_stats(self, path: str, stats: Dict[str, Any]) -> bool:
        payload = util.read_json(path)
        if not isinstance(payload, dict) or not payload:
            return False
        stats["fillerCount"] = util.optional_int(payload.get("fillerCount"), 0)
        stats["silenceCount"] = util.optional_int(payload.get("silenceCount"), 0)
        stats["removedMs"] = util.optional_int(payload.get("removedMs"), 0)
        source_duration = util.optional_int(payload.get("sourceDurationMs"), 0)
        if source_duration > 0:
            stats["sourceDurationMs"] = source_duration
        output_duration = util.optional_int(payload.get("outputDurationMs"), 0)
        if output_duration > 0:
            stats["outputDurationMs"] = output_duration
        stats["keepRangeCount"] = util.optional_int(payload.get("keepRangeCount"), 0)
        stats["fillerCutsRejected"] = bool(payload.get("fillerCutsRejected", False))
        return True

    def _save_trim_stats(self, path: str, stats: Dict[str, Any]) -> None:
        try:
            util.write_json_atomic(path, stats, indent=4, sort_keys=True)
        except OSError:
            pass

    def _trim_breath_cuts(self, source_path: str
                          ) -> Tuple[str, Dict[str, Any], Dict[str, Any]]:
        stats = self._empty_trim_stats()
        source_speech: Dict[str, Any] = {}
        probed = media.probe_video(source_path, **self._ffmpeg_kwargs())
        if not probed:
            raise PipelineError(f"无法读取口播视频：{os.path.basename(source_path)}")
        _, _, source_duration_ms = probed
        stats["sourceDurationMs"] = source_duration_ms

        trim_dir = os.path.join(self.options.cache_dir, "trim")
        os.makedirs(trim_dir, exist_ok=True)
        extra_instruction = (self.options.breath_cut_instruction or "").strip()
        trim_key = util.sha1_hex(
            util.file_fingerprint(source_path)
            + "|oral-trim-v2|"
            + extra_instruction
        )
        cached_path = os.path.join(trim_dir, f"trim_{trim_key}.mp4")
        cached_stats_path = self._trim_stats_path(cached_path)
        if os.path.isfile(cached_path) and os.path.getsize(cached_path) > 0:
            cached_duration = probe.media_duration_ms(
                cached_path, **self._ffmpeg_kwargs()
            )
            if cached_duration and cached_duration > 0:
                stats["outputDurationMs"] = cached_duration
                stats["removedMs"] = max(0, source_duration_ms - cached_duration)
                self._load_trim_stats(cached_stats_path, stats)
                self._log(
                    STAGE_ANALYZE,
                    "复用已剪好的口气视频，跳过重复识别与裁剪",
                    "ok",
                )
                return cached_path, stats, source_speech
            util.remove_file_quietly(cached_path)
            util.remove_file_quietly(cached_stats_path)

        work_dir = os.path.join(
            self.options.cache_dir, f"trimwork_{self.run_id}_{util.current_ms()}"
        )
        os.makedirs(work_dir, exist_ok=True)

        def cleanup() -> None:
            shutil.rmtree(work_dir, ignore_errors=True)

        try:
            self._log(STAGE_ANALYZE, "剪口气：正在提取口播音轨…", "info")
            audio_path = os.path.join(work_dir, "speech.mp3")
            ffmpeg.extract_mp3(source_path, audio_path, **self._ffmpeg_kwargs())
            self._log(
                STAGE_ANALYZE,
                "剪口气：正在识别口播，用于定位语气词与静音…",
                "info",
            )
            speech = self._transcribe_speech(audio_path)
            if not _clamp_speech_to_duration(speech, source_duration_ms):
                raise PipelineError("语音识别结果与视频时长不匹配。")

            if extra_instruction:
                self._log(
                    STAGE_ANALYZE,
                    f"剪口气：额外删除指令「{extra_instruction}」将在本次生成时执行",
                    "ai",
                )
            filler_cuts: List[Dict[str, Any]] = []
            if trim_module.flatten_speech_words(speech):
                try:
                    filler_cuts = llm.analyze_fillers(
                        self.options.api_url,
                        self.options.api_key,
                        speech,
                        extra_instruction,
                        on_status=lambda text: self._log(STAGE_ANALYZE, text, "info"),
                    )
                except Exception as error:
                    self._log(
                        STAGE_ANALYZE,
                        f"语气词识别失败，仅删除长静音：{error}",
                        "muted",
                    )
            else:
                self._log(
                    STAGE_ANALYZE,
                    "ASR 未返回逐词时间线，仅删除超过 0.5 秒的静音",
                    "info",
                )

            keep_ranges, local_stats = trim_module.build_trim_keep_ranges(
                speech, filler_cuts, source_duration_ms
            )
            stats = local_stats
            if local_stats.get("fillerCutsRejected"):
                self._log(
                    STAGE_ANALYZE,
                    "语气词删除量异常，已放弃语气词删除，仅保留静音裁剪",
                    "muted",
                )
            no_change = (
                not keep_ranges
                or (
                    len(keep_ranges) == 1
                    and int(keep_ranges[0]["startMs"]) <= 0
                    and int(keep_ranges[0]["endMs"]) >= source_duration_ms
                )
            )
            if no_change:
                self._log(
                    STAGE_ANALYZE,
                    "剪口气：未发现需要删除的语气词或静音",
                    "info",
                )
                cleanup()
                stats["outputDurationMs"] = source_duration_ms
                stats["removedMs"] = 0
                return source_path, stats, speech

            self._log(
                STAGE_ANALYZE,
                "剪口气：计划删除 %d 处语气词、%d 段静音，保留 %d 段连续语音"
                % (
                    local_stats.get("fillerCount", 0),
                    local_stats.get("silenceCount", 0),
                    len(keep_ranges),
                ),
                "ai",
            )
            self._log(STAGE_ANALYZE, "剪口气：正在裁剪并拼接…", "info")
            temp_output = os.path.join(work_dir, "trimmed.mp4")
            try:
                ffmpeg.cut_keep_ranges(
                    source_path,
                    [(int(item["startMs"]), int(item["endMs"])) for item in keep_ranges],
                    temp_output,
                    **self._ffmpeg_kwargs(),
                )
            except ffmpeg.FfmpegError as error:
                self._log(
                    STAGE_ANALYZE,
                    f"剪口气裁剪失败，改用原片继续成片：{error}",
                    "muted",
                )
                cleanup()
                fallback = self._empty_trim_stats()
                fallback["sourceDurationMs"] = source_duration_ms
                fallback["outputDurationMs"] = source_duration_ms
                return source_path, fallback, speech

            trimmed_duration = probe.media_duration_ms(
                temp_output, **self._ffmpeg_kwargs()
            )
            if not trimmed_duration or trimmed_duration <= 0:
                self._log(
                    STAGE_ANALYZE,
                    "剪口气结果无法读取，改用原片继续成片",
                    "muted",
                )
                cleanup()
                fallback = self._empty_trim_stats()
                fallback["sourceDurationMs"] = source_duration_ms
                fallback["outputDurationMs"] = source_duration_ms
                return source_path, fallback, speech

            # 原子落到缓存目录；跨目录 rename 失败时退回复制。
            util.remove_file_quietly(cached_path)
            try:
                os.replace(temp_output, cached_path)
            except OSError:
                try:
                    shutil.copyfile(temp_output, cached_path)
                    util.remove_file_quietly(temp_output)
                except OSError:
                    self._log(
                        STAGE_ANALYZE,
                        "剪口气结果写入缓存失败，改用原片继续成片",
                        "muted",
                    )
                    cleanup()
                    fallback = self._empty_trim_stats()
                    fallback["sourceDurationMs"] = source_duration_ms
                    fallback["outputDurationMs"] = source_duration_ms
                    return source_path, fallback, speech
            stats["outputDurationMs"] = trimmed_duration
            stats["removedMs"] = max(0, source_duration_ms - trimmed_duration)
            self._save_trim_stats(cached_stats_path, stats)
            cleanup()
            return cached_path, stats, {}
        except Exception:
            cleanup()
            raise

    def _denoise_voice(self, source_path: str, level: str) -> str:
        denoise_dir = os.path.join(self.options.cache_dir, "denoise")
        os.makedirs(denoise_dir, exist_ok=True)
        level_key = level if level in ("light", "standard", "strong") else "standard"
        denoise_key = util.sha1_hex(
            util.file_fingerprint(source_path) + "|oral-denoise-v2|" + level_key
        )
        cached_path = os.path.join(denoise_dir, f"denoise_{denoise_key}.mp4")
        if os.path.isfile(cached_path) and os.path.getsize(cached_path) > 0:
            cached_duration = probe.media_duration_ms(
                cached_path, **self._ffmpeg_kwargs()
            )
            if cached_duration and cached_duration > 0:
                self._log(
                    STAGE_ANALYZE, "复用已降噪的人声口播，跳过重复处理", "ok"
                )
                return cached_path
            util.remove_file_quietly(cached_path)

        work_dir = os.path.join(
            self.options.cache_dir, f"denoisework_{self.run_id}_{util.current_ms()}"
        )
        os.makedirs(work_dir, exist_ok=True)

        def cleanup() -> None:
            shutil.rmtree(work_dir, ignore_errors=True)

        try:
            strength = {"light": 0.3, "strong": 0.85}.get(level_key, 0.6)
            self._log(
                STAGE_ANALYZE,
                f"降噪：{_denoise_level_name(level_key)}强度，本地频域处理人声音轨…",
                "info",
            )
            sample_rate, channels = ffmpeg.audio_stream_info(
                source_path, **self._ffmpeg_kwargs()
            )
            raw_input = os.path.join(work_dir, "audio_in.f32")
            raw_output = os.path.join(work_dir, "audio_out.f32")
            ffmpeg.decode_audio_f32(
                source_path, raw_input, sample_rate, channels,
                **self._ffmpeg_kwargs(),
            )
            media.apply_denoise(
                source_path, raw_input, raw_output, strength, sample_rate,
                channels, **self._ffmpeg_kwargs(),
            )
            source_duration = probe.media_duration_ms(
                source_path, **self._ffmpeg_kwargs()
            ) or 0
            temp_output = os.path.join(work_dir, "denoised.mp4")
            ffmpeg.mux_audio_f32(
                source_path, raw_output, sample_rate, channels, source_duration,
                temp_output, **self._ffmpeg_kwargs(),
            )
            output_duration = probe.media_duration_ms(
                temp_output, **self._ffmpeg_kwargs()
            )
            if not output_duration or output_duration <= 0:
                raise PipelineError("降噪结果无法读取。")
            util.remove_file_quietly(cached_path)
            try:
                os.replace(temp_output, cached_path)
            except OSError:
                try:
                    shutil.copyfile(temp_output, cached_path)
                except OSError:
                    raise PipelineError("降噪结果写入缓存失败。")
            cleanup()
            self._log(
                STAGE_ANALYZE,
                f"降噪完成：{_denoise_level_name(level_key)}强度 · 本地频域处理 · 仅人声轨",
                "ok",
            )
            return cached_path
        except Exception:
            cleanup()
            raise

    def _transcribe_speech(self, audio_path: str) -> Dict[str, Any]:
        self._log(
            STAGE_ANALYZE,
            f"正在调用 ASR（{asr.PRIMARY_MODEL}）…",
            "info",
        )
        primary_error = ""
        try:
            return asr.transcribe(
                audio_path, self.options.api_url, self.options.api_key
            )
        except Exception as error:
            primary_error = str(error)

        if not asr.is_resource_access_error(primary_error):
            raise PipelineError(primary_error)
        self._log(
            STAGE_ANALYZE,
            "豆包极速版未开通，正在回退标准版 ASR…",
            "muted",
        )
        fallback_error = ""
        try:
            audio_url = capcut.upload_file(audio_path, self.options.api_key)
            speech = asr.transcribe_url(
                audio_url,
                asr.FALLBACK_URL_MODEL,
                self.options.api_url,
                self.options.api_key,
            )
            self._log(
                STAGE_ANALYZE,
                f"已回退到 {asr.FALLBACK_URL_MODEL} 完成识别",
                "info",
            )
            return speech
        except Exception as error:
            fallback_error = str(error)

        self._log(
            STAGE_ANALYZE,
            f"标准版识别失败，继续回退本地文件模型：{fallback_error}",
            "muted",
        )
        try:
            speech = asr.transcribe_with_model(
                audio_path,
                asr.FALLBACK_FILE_MODEL,
                self.options.api_url,
                self.options.api_key,
            )
            self._log(
                STAGE_ANALYZE,
                f"已回退到 {asr.FALLBACK_FILE_MODEL} 完成识别",
                "info",
            )
            return speech
        except Exception as error:
            fallback_error = str(error)
        raise PipelineError(
            primary_error + "；回退也失败：" + fallback_error
        )

    # ------------------------------------------------------------------
    # 理解阶段
    # ------------------------------------------------------------------

    def _analysis_cache_key(self, source_path: str) -> str:
        parts = [util.file_fingerprint(source_path)]
        for material in self.options.materials:
            parts.append(
                str(material.get("id", ""))
                + "|"
                + util.file_fingerprint(str(material.get("filePath", "")))
            )
        parts.sort()
        return util.sha1_hex("\n".join(parts))

    def _analyze_materials_local(self) -> List[Dict[str, Any]]:
        profiles: List[Dict[str, Any]] = []
        if not self.options.materials:
            # 相关素材是可选项：只有口播视频时跳过素材理解，直接进入镜头/字幕规划。
            return profiles
        try:
            os.makedirs(self.analysis_frame_dir, exist_ok=True)
        except OSError as error:
            raise PipelineError(f"无法创建素材关键帧目录：{error}")
        for material in self.options.materials:
            file_path = str(material.get("filePath", "")).strip()
            if not file_path or not os.path.isfile(file_path):
                self._log(
                    STAGE_MATCH,
                    f"素材「{material.get('name', '')}」文件不存在，已跳过",
                    "muted",
                )
                continue
            suffix = os.path.splitext(file_path)[1].lstrip(".").lower()
            kind = (
                "video"
                if material.get("kind") in ("视频", "video")
                or suffix in ("mp4", "mov", "m4v", "mkv", "avi", "webm")
                else "image"
            )
            if kind == "video":
                probed = media.probe_video(file_path, **self._ffmpeg_kwargs())
                if not probed:
                    self._log(
                        STAGE_MATCH,
                        f"素材「{material.get('name', '')}」无法读取",
                        "muted",
                    )
                    continue
                width, height, duration_ms = probed
            else:
                size = media.probe_image(file_path, **self._ffmpeg_kwargs())
                if not size:
                    self._log(
                        STAGE_MATCH,
                        f"素材「{material.get('name', '')}」无法读取",
                        "muted",
                    )
                    continue
                width, height = size
                duration_ms = 0

            frames = media.extract_keyframes(
                file_path, kind, duration_ms, self.analysis_frame_dir,
                **self._ffmpeg_kwargs(),
            )
            if not frames:
                self._log(
                    STAGE_MATCH,
                    f"素材「{material.get('name', '')}」关键帧抽取失败，"
                    "将仅按文件信息分析",
                    "muted",
                )
            visual = media.analyze_visual_features(
                frames, kind == "video", **self._ffmpeg_kwargs()
            )
            profiles.append({
                "id": material.get("id", ""),
                "name": material.get("name", ""),
                "path": file_path,
                "kind": kind,
                "width": width,
                "height": height,
                "durationMs": duration_ms,
                "description": material.get("name", ""),
                "role": "other",
                "tags": [],
                "bestFor": [],
                "quality": 60,
                "visual": visual,
                "keyframePath": frames[0] if frames else "",
                "sourceInMs": "",
            })
            self._log(
                STAGE_MATCH,
                "已理解素材「%s」：%d×%d%s"
                % (
                    material.get("name", ""),
                    width,
                    height,
                    f" · {duration_ms / 1000.0:.1f} 秒" if duration_ms > 0 else "",
                ),
                "info",
            )
        if not profiles:
            self._log(
                STAGE_MATCH,
                "没有可用的相关素材，继续只用口播画面成片",
                "muted",
            )
        return profiles

    def _ensure_analysis(self, media_source_path: str,
                         precomputed_speech: Dict[str, Any],
                         allow_precomputed: bool) -> Dict[str, Any]:
        ratio = "16:9" if self.options.ratio == "16:9" else "9:16"
        canvas = {
            "width": 1080 if ratio == "9:16" else 1920,
            "height": 1920 if ratio == "9:16" else 1080,
            "ratio": ratio,
            "fps": 30,
        }
        original_source_path = (
            "" if media_source_path == self.options.source_path
            else self.options.source_path
        )
        probed = media.probe_video(media_source_path, **self._ffmpeg_kwargs())
        if not probed:
            raise PipelineError(
                f"无法读取口播视频：{os.path.basename(media_source_path)}"
            )
        source_width, source_height, source_duration = probed
        if original_source_path and os.path.isfile(original_source_path):
            source_size_bytes = os.path.getsize(original_source_path)
        else:
            source_size_bytes = os.path.getsize(media_source_path)
        self._log(
            STAGE_ANALYZE,
            "已读取%s：%d×%d · %s · %s"
            % (
                "处理后的人声口播" if original_source_path else "口播原片",
                source_width,
                source_height,
                util.format_elapsed(source_duration),
                util.format_file_size(source_size_bytes),
            ),
            "info",
        )

        try:
            os.makedirs(self.options.cache_dir, exist_ok=True)
        except OSError as error:
            raise PipelineError(f"无法创建智能口播缓存目录：{error}")
        cache_key = self._analysis_cache_key(media_source_path)
        cache_path = os.path.join(
            self.options.cache_dir, f"analysis_{cache_key}.json"
        )
        self.analysis_frame_dir = os.path.join(
            self.options.cache_dir, f"analysis_{cache_key}_frames"
        )
        self.work_dir = os.path.join(
            self.options.cache_dir, f"work_{self.run_id}_{util.current_ms()}"
        )
        try:
            os.makedirs(self.work_dir, exist_ok=True)
        except OSError as error:
            raise PipelineError(f"无法创建临时工作目录：{error}")

        edit_plan: Dict[str, Any] = {
            "version": 1,
            "templateId": "clean",
            "createdAt": util.iso_now(),
            "canvas": canvas,
            "durationMs": source_duration,
            "outputBoth": bool(self.options.output_both),
            "sourcePath": media_source_path,
            "originalSourcePath": original_source_path,
            "sourceName": self.options.source_name,
            "sourceWidth": source_width,
            "sourceHeight": source_height,
            "sourceSizeBytes": source_size_bytes,
        }

        cached = plan_module.load_analysis_cache(cache_path)
        cache_hit = cached is not None
        if cache_hit:
            edit_plan["speech"] = cached["speech"]
            edit_plan["semantics"] = cached["semantics"]
            edit_plan["materials"] = cached["materials"]
            _normalize_semantic_times(edit_plan["semantics"], source_duration)
            self._log(
                STAGE_ANALYZE,
                f"ASR 命中本地分析缓存：{edit_plan['speech'].get('charCount', 0)} 字 · "
                f"{len(edit_plan['semantics'].get('segments') or [])} 个语义段",
                "ok",
            )
            self._log(
                STAGE_MATCH,
                f"复用 {len(edit_plan['materials'])} 个素材的理解结果",
                "ok",
            )
        else:
            if precomputed_speech and allow_precomputed:
                speech = copy.deepcopy(precomputed_speech)
                self._log(
                    STAGE_ANALYZE,
                    "复用剪口气阶段的语音识别结果，跳过重复 ASR",
                    "ok",
                )
            else:
                audio_path = os.path.join(self.work_dir, "speech.mp3")
                ffmpeg.extract_mp3(
                    media_source_path, audio_path, **self._ffmpeg_kwargs()
                )
                self._log(
                    STAGE_ANALYZE, "已提取口播音轨，准备提交语音识别", "info"
                )
                speech = self._transcribe_speech(audio_path)
            if not _clamp_speech_to_duration(speech, source_duration):
                raise PipelineError("语音识别结果与视频时长不匹配。")
            edit_plan["speech"] = speech
            self._log(
                STAGE_ANALYZE,
                "ASR 识别完成：%d 字 · %d 句 · %d 位说话人"
                % (
                    speech.get("charCount", 0),
                    len(speech.get("utterances") or []),
                    max(1, len(speech.get("speakers") or [])),
                ),
                "ok",
            )

            self._log(
                STAGE_ANALYZE,
                f"正在用 {llm.LLM_MODEL} 做语义分析…",
                "info",
            )
            semantics = llm.analyze_semantics(
                self.options.api_url,
                self.options.api_key,
                speech,
                on_status=lambda text: self._log(STAGE_ANALYZE, text, "info"),
            )
            _normalize_semantic_times(semantics, source_duration)
            edit_plan["semantics"] = semantics
            self._log(
                STAGE_ANALYZE,
                "划分 %d 个语义段：%s"
                % (
                    len(semantics.get("segments") or []),
                    " / ".join(
                        str(segment.get("title", ""))
                        for segment in semantics.get("segments") or []
                    ),
                ),
                "ai",
            )
            if semantics.get("keywords"):
                self._log(
                    STAGE_ANALYZE,
                    "提取关键词：" + "、".join(semantics["keywords"]),
                    "ai",
                )

            self._log(STAGE_MATCH, "正在分析相关素材…", "info")
            profiles = self._analyze_materials_local()
            if profiles:
                self._log(STAGE_MATCH, "正在用大模型理解素材画面…", "info")
                try:
                    analyzed = llm.analyze_materials(
                        self.options.api_url,
                        self.options.api_key,
                        profiles,
                        on_status=lambda text: self._log(STAGE_MATCH, text, "info"),
                        **self._ffmpeg_kwargs(),
                    )
                except Exception as error:
                    self._log(
                        STAGE_MATCH,
                        f"素材画面理解失败，已使用本地特征继续：{error}",
                        "muted",
                    )
                    analyzed = profiles
            else:
                analyzed = []
                self._log(
                    STAGE_MATCH,
                    "未添加相关素材，跳过素材画面理解，按纯口播成片",
                    "info",
                )
            edit_plan["materials"] = analyzed
            self._log(
                STAGE_MATCH,
                f"素材理解完成：{len(analyzed)} 个素材已建立语义标签",
                "ai",
            )

            try:
                util.write_json_atomic(
                    cache_path,
                    plan_module.build_analysis_cache(edit_plan),
                    indent=4,
                    sort_keys=True,
                )
            except OSError as error:
                self._log(
                    STAGE_MATCH, f"分析缓存写入失败：{error}", "muted"
                )

        # 镜头规划：缓存命中时也按当前密度/转场设置重新规划。
        target_count = shots_module.broll_count_for_density(self.options.density)
        self._log(
            STAGE_MATCH, f"规划 B-Roll 镜头（目标 {target_count} 处）…", "info"
        )
        llm_shots: List[Dict[str, Any]] = []
        if not edit_plan["materials"]:
            self._log(
                STAGE_MATCH,
                "没有相关素材，本次成片不插入 B-Roll",
                "info",
            )
        else:
            try:
                llm_shots = llm.plan_shots(
                    self.options.api_url,
                    self.options.api_key,
                    edit_plan["speech"],
                    edit_plan["semantics"],
                    edit_plan["materials"],
                    target_count,
                    on_status=lambda text: self._log(STAGE_MATCH, text, "info"),
                )
            except Exception as error:
                self._log(
                    STAGE_MATCH,
                    f"大模型镜头规划失败，改用本地语义匹配：{error}",
                    "muted",
                )
        edit_plan["shots"] = shots_module.build_shot_plan(
            edit_plan["speech"],
            edit_plan["semantics"],
            edit_plan["materials"],
            target_count,
            self.options.density,
            llm_shots,
            self.options.transitions,
        )
        self._log(
            STAGE_MATCH,
            "镜头规划完成：%d 处 B-Roll%s"
            % (
                len(edit_plan["shots"]["shots"]),
                " · 动态转场" if self.options.transitions else "",
            ),
            "ok",
        )

        edit_plan["subtitles"] = subtitles_module.build_subtitles(
            edit_plan["speech"],
            edit_plan["semantics"],
            self.options.subtitle_style,
            canvas,
            self.options.title_fx,
        )
        self._log(
            STAGE_MATCH,
            "字幕系统：%d 条 · %s"
            % (
                len(edit_plan["subtitles"]["cues"]),
                _subtitle_preset_name(edit_plan["subtitles"]["preset"]),
            ),
            "ai",
        )
        return edit_plan

    # ------------------------------------------------------------------
    # 音频系统
    # ------------------------------------------------------------------

    def _build_audio_plan(self, edit_plan: Dict[str, Any]) -> None:
        audio: Dict[str, Any] = {
            "bgmEnabled": bool(self.options.bgm),
            "sfxEnabled": bool(self.options.sfx),
            "bgm": {
                "kind": "bgm",
                "name": "",
                "url": "",
                "startMs": 0,
                "endMs": 0,
                "durationMs": 0,
                "volume": BGM_VOLUME,
                "loop": False,
            },
            "sfx": [],
        }
        if audio["bgmEnabled"]:
            try:
                track = assets.random_bgm()
                duration_ms = int(track.get("durationMs", 0) or 0)
                if duration_ms <= 0:
                    duration_ms = probe.media_duration_ms(
                        str(track.get("url", "")), **self._ffmpeg_kwargs()
                    ) or 0
                if duration_ms > 0:
                    audio["bgm"].update({
                        "resourceId": str(track.get("resourceId", "") or ""),
                        "name": track.get("name", ""),
                        "url": track.get("url", ""),
                        "durationMs": duration_ms,
                        "startMs": 0,
                        "endMs": int(edit_plan["durationMs"]),
                        "volume": BGM_VOLUME,
                        "loop": True,
                    })
                    self._log(
                        STAGE_COMPOSE,
                        f"匹配 BGM：{track.get('name', '')} · 音量 {BGM_VOLUME:.2f} · 人声优先",
                        "info",
                    )
                else:
                    self._log(
                        STAGE_COMPOSE,
                        f"BGM「{track.get('name', '')}」时长未知，已跳过",
                        "muted",
                    )
            except Exception as error:
                self._log(
                    STAGE_COMPOSE,
                    f"背景音乐未获取，已跳过：{error}",
                    "muted",
                )

        cues = (edit_plan.get("subtitles") or {}).get("cues") or []
        if audio["sfxEnabled"] and cues:
            try:
                sfx_assets = assets.list_sfx()
            except Exception as error:
                self._log(
                    STAGE_COMPOSE, f"音效素材获取失败：{error}", "muted"
                )
                sfx_assets = None
            if sfx_assets is not None:
                resolved = sfx_catalog.resolve_sfx(sfx_assets)
                if not resolved:
                    self._log(STAGE_COMPOSE, "音效素材目录为空", "muted")
                else:
                    hints = [
                        {"name": item["name"], "usageHint": item["usageHint"]}
                        for item in resolved
                    ]
                    categories: List[int] = []
                    try:
                        categories = llm.select_sfx(
                            self.options.api_url,
                            self.options.api_key,
                            cues,
                            hints,
                            on_status=lambda text: self._log(
                                STAGE_COMPOSE, text, "info"
                            ),
                        )
                    except Exception as error:
                        self._log(
                            STAGE_COMPOSE,
                            f"音效选点失败，改用重点句兜底：{error}",
                            "muted",
                        )
                    for index, category in enumerate(categories):
                        if index >= len(cues):
                            break
                        if category < 0 or category >= len(resolved):
                            continue
                        sfx = resolved[category]
                        cue = {
                            "kind": "sfx",
                            "resourceId": str(sfx.get("resourceId", "") or ""),
                            "name": sfx["name"],
                            "url": sfx["url"],
                            "startMs": int(cues[index].get("startMs", 0)),
                            "endMs": 0,
                            "durationMs": int(sfx["durationMs"]),
                            "volume": SFX_VOLUME,
                            "loop": False,
                        }
                        cue["endMs"] = cue["startMs"] + cue["durationMs"]
                        if cue["endMs"] > int(edit_plan["durationMs"]):
                            continue
                        if not _overlaps_any(cue, audio["sfx"]):
                            audio["sfx"].append(cue)
                        if len(audio["sfx"]) >= MAX_SFX_COUNT:
                            break

                    def find_by_name(name: str) -> Optional[Dict[str, Any]]:
                        for item in resolved:
                            if item["name"] == name:
                                return item
                        return None

                    if len(audio["sfx"]) < 3:
                        accent = find_by_name("字幕音效-嘭")
                        if accent and accent.get("url"):
                            for cue in cues:
                                if not cue.get("emphasis"):
                                    continue
                                item = {
                                    "kind": "sfx",
                                    "resourceId": str(accent.get("resourceId", "") or ""),
                                    "name": accent["name"],
                                    "url": accent["url"],
                                    "startMs": int(cue.get("startMs", 0)),
                                    "endMs": 0,
                                    "durationMs": int(accent["durationMs"]),
                                    "volume": SFX_VOLUME,
                                    "loop": False,
                                }
                                item["endMs"] = item["startMs"] + item["durationMs"]
                                if (
                                    item["endMs"] <= int(edit_plan["durationMs"])
                                    and not _overlaps_any(item, audio["sfx"])
                                ):
                                    audio["sfx"].append(item)
                                if len(audio["sfx"]) >= 3:
                                    break
                    if not audio["sfx"]:
                        intro = find_by_name("开篇提示水滴声")
                        if (
                            intro
                            and intro.get("url")
                            and int(edit_plan["durationMs"]) > 1500
                        ):
                            audio["sfx"].append({
                                "kind": "sfx",
                                "resourceId": str(intro.get("resourceId", "") or ""),
                                "name": intro["name"],
                                "url": intro["url"],
                                "startMs": 300,
                                "endMs": min(
                                    int(edit_plan["durationMs"]),
                                    300 + int(intro["durationMs"]),
                                ),
                                "durationMs": int(intro["durationMs"]),
                                "volume": SFX_VOLUME,
                                "loop": False,
                            })
                if audio["sfx"]:
                    self._log(
                        STAGE_COMPOSE,
                        f"音频系统：{len(audio['sfx'])} 处音效已排入时间线",
                        "info",
                    )
        edit_plan["audio"] = audio

    # ------------------------------------------------------------------
    # 生成阶段
    # ------------------------------------------------------------------

    def _save_plan(self, edit_plan: Dict[str, Any]) -> None:
        plans_dir = os.path.join(self.options.cache_dir, "plans")
        os.makedirs(plans_dir, exist_ok=True)
        if not self.edit_plan_path:
            self.edit_plan_path = os.path.join(
                plans_dir, f"plan_{self.run_id}_{util.current_ms()}.json"
            )
        try:
            util.write_json_atomic(
                self.edit_plan_path,
                plan_module.edit_plan_json(edit_plan),
                indent=4,
                sort_keys=True,
            )
        except OSError as error:
            raise PipelineError(f"无法写入剪辑计划：{error}")

    def _compose(self, edit_plan: Dict[str, Any]) -> None:
        canvas = edit_plan["canvas"]
        self._log(STAGE_COMPOSE, "正在创建剪映草稿…", "info")
        draft = capcut.create_draft(canvas["width"], canvas["height"])
        edit_plan["draftUrl"] = draft["url"]
        self.draft_id = draft["id"]
        self._log(
            STAGE_COMPOSE,
            f"已创建剪映草稿：{canvas['width']}×{canvas['height']}",
            "info",
        )

        # 口播视频：整段放在 V1，保留原声。上传后的临时地址有时效，
        # 每次成片都重新上传，不跨任务复用旧 URL。
        self._log(
            STAGE_COMPOSE,
            "正在上传口播视频（%s）…"
            % util.format_file_size(os.path.getsize(edit_plan["sourcePath"])),
            "info",
        )
        source_url = capcut.upload_file(
            edit_plan["sourcePath"], self.options.api_key
        )
        source_video = {
            "url": source_url,
            "width": edit_plan["sourceWidth"],
            "height": edit_plan["sourceHeight"],
            "startUs": 0,
            "endUs": int(edit_plan["durationMs"]) * 1000,
            "volume": 1.0,
            "transition": "",
            "transitionDurationUs": 0,
        }
        scale = util.clamp(
            media.cover_scale(
                edit_plan["sourceWidth"],
                edit_plan["sourceHeight"],
                canvas["width"],
                canvas["height"],
            ),
            0.1,
            5.0,
        )
        try:
            capcut.add_videos(
                draft["url"], [source_video], scale, scale, 1.0, 0, 0
            )
        except capcut.CapCutError as error:
            raise PipelineError(f"口播视频写入失败：{error}")
        self._log(STAGE_COMPOSE, "口播视频已写入 V1 轨", "ok")

        self._log(STAGE_COMPOSE, "正在预处理并写入 B-Roll…", "info")
        self._add_broll_tracks(edit_plan, draft)

        self._log(STAGE_COMPOSE, "正在生成封面海报…", "info")
        self._add_cover_track(edit_plan, draft)

        self._log(STAGE_COMPOSE, "正在写入字幕轨道…", "info")
        self._add_subtitle_tracks(edit_plan, draft)

        self._log(STAGE_COMPOSE, "正在写入音频轨道…", "info")
        self._add_audio_tracks(edit_plan, draft)
        self._log(
            STAGE_COMPOSE,
            "字幕、画面与音频轨道对齐完成",
            "ok",
        )

    def _add_broll_tracks(self, edit_plan: Dict[str, Any],
                          draft: Dict[str, str]) -> None:
        plans = (edit_plan.get("shots") or {}).get("shots") or []
        if not plans:
            self._log(
                STAGE_COMPOSE,
                "本次没有规划 B-Roll，成片以口播视频为主",
                "info",
            )
            return
        canvas = edit_plan["canvas"]
        material_by_id = {
            material.get("id"): material for material in edit_plan["materials"]
        }
        uploaded_by_material: Dict[str, str] = {}
        videos: List[Dict[str, Any]] = []
        video_shot_indexes: List[int] = []
        images: List[Dict[str, Any]] = []
        image_shot_indexes: List[int] = []
        keyframes: List[Dict[str, Any]] = []
        prepared_count = 0

        for index, shot in enumerate(plans):
            material = material_by_id.get(shot.get("materialId"))
            if not material:
                continue
            kind = material.get("kind", "image")
            shot["materialKind"] = kind
            uploaded_url = (
                uploaded_by_material.get(str(material.get("id")))
                if kind == "image" else ""
            )
            if not uploaded_url:
                prepared_path = ""
                if kind == "image":
                    prepared_path = os.path.join(
                        self.work_dir,
                        util.sanitize_file_component(
                            str(material.get("id", "")), 40
                        ) + ".jpg",
                    )
                    try:
                        media.prepare_canvas_image(
                            str(material.get("path", "")),
                            canvas["width"], canvas["height"], prepared_path,
                            **self._ffmpeg_kwargs(),
                        )
                    except Exception:
                        self._log(
                            STAGE_COMPOSE,
                            f"图片「{material.get('name', '')}」预处理失败，已跳过",
                            "muted",
                        )
                        continue
                else:
                    prepared_path = os.path.join(
                        self.work_dir,
                        f"broll_{index}_"
                        + util.sanitize_file_component(
                            str(material.get("id", "")), 24
                        ) + ".mp4",
                    )
                    try:
                        media.prepare_canvas_video(
                            str(material.get("path", "")),
                            int(shot.get("sourceInMs", 0)),
                            int(shot["endMs"]) - int(shot["startMs"]),
                            canvas["width"], canvas["height"], canvas["fps"],
                            prepared_path,
                            **self._ffmpeg_kwargs(),
                        )
                    except Exception:
                        self._log(
                            STAGE_COMPOSE,
                            f"视频「{material.get('name', '')}」预处理失败，已跳过",
                            "muted",
                        )
                        continue
                try:
                    uploaded_url = capcut.upload_file(
                        prepared_path, self.options.api_key
                    )
                except Exception as error:
                    self._log(
                        STAGE_COMPOSE,
                        f"B-Roll「{material.get('name', '')}」上传失败，已跳过：{error}",
                        "muted",
                    )
                    continue
                if kind == "image":
                    uploaded_by_material[str(material.get("id"))] = uploaded_url
                prepared_count += 1
            shot["uploadedUrl"] = uploaded_url

            if kind == "image":
                image = {
                    "url": uploaded_url,
                    "width": canvas["width"],
                    "height": canvas["height"],
                    "startUs": int(shot["startMs"]) * 1000,
                    "endUs": int(shot["endMs"]) * 1000,
                    "inAnimation": "",
                    "outAnimation": "",
                    "inAnimationDurationUs": 0,
                    "outAnimationDurationUs": 0,
                    "transition": "",
                    "transitionDurationUs": 0,
                }
                if self.options.transitions:
                    image["inAnimation"] = "渐显"
                    image["outAnimation"] = "渐隐"
                    image["inAnimationDurationUs"] = 240000
                    image["outAnimationDurationUs"] = 240000
                images.append(image)
                image_shot_indexes.append(index)
            else:
                videos.append({
                    "url": uploaded_url,
                    "width": canvas["width"],
                    "height": canvas["height"],
                    "startUs": int(shot["startMs"]) * 1000,
                    "endUs": int(shot["endMs"]) * 1000,
                    "volume": 0.0,
                    "transition": "",
                    "transitionDurationUs": 0,
                })
                video_shot_indexes.append(index)

        if videos:
            try:
                segment_ids = capcut.add_videos(
                    draft["url"], videos, 1.0, 1.0, 1.0, 0, 0
                )
                self._log(
                    STAGE_COMPOSE,
                    f"已写入 {len(videos)} 段 B-Roll 视频",
                    "ok",
                )
                if self.options.transitions:
                    for i, segment_id in enumerate(segment_ids):
                        if i >= len(video_shot_indexes):
                            break
                        shot = plans[video_shot_indexes[i]]
                        duration_us = (int(shot["endMs"]) - int(shot["startMs"])) * 1000
                        if duration_us < 600000:
                            continue
                        keyframes.extend([
                            {"segmentId": segment_id, "property": "KFTypeAlpha",
                             "offsetUs": 0, "value": 0.0},
                            {"segmentId": segment_id, "property": "KFTypeAlpha",
                             "offsetUs": 240000, "value": 1.0},
                            {"segmentId": segment_id, "property": "KFTypeAlpha",
                             "offsetUs": duration_us - 240000, "value": 1.0},
                            {"segmentId": segment_id, "property": "KFTypeAlpha",
                             "offsetUs": duration_us, "value": 0.0},
                        ])
            except Exception as error:
                self._log(
                    STAGE_COMPOSE,
                    f"B-Roll 视频轨道写入失败，已跳过：{error}",
                    "muted",
                )

        if images:
            try:
                segment_ids = capcut.add_images(
                    draft["url"], images, 1.0, 0, 0
                )
                self._log(
                    STAGE_COMPOSE,
                    f"已写入 {len(images)} 张 B-Roll 图片",
                    "ok",
                )
                if self.options.transitions:
                    for i, segment_id in enumerate(segment_ids):
                        if i >= len(image_shot_indexes):
                            break
                        shot = plans[image_shot_indexes[i]]
                        duration_us = (int(shot["endMs"]) - int(shot["startMs"])) * 1000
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
            except Exception as error:
                self._log(
                    STAGE_COMPOSE,
                    f"B-Roll 图片轨道写入失败，已跳过：{error}",
                    "muted",
                )

        if keyframes:
            try:
                capcut.add_keyframes(draft["url"], keyframes)
            except Exception as error:
                self._log(
                    STAGE_COMPOSE,
                    f"转场关键帧写入失败，画面保持硬切：{error}",
                    "muted",
                )
        self._log(
            STAGE_COMPOSE,
            f"B-Roll 就绪：{prepared_count} 个素材已预处理",
            "info",
        )

    def _cover_oral_content(self, edit_plan: Dict[str, Any]) -> str:
        speech = edit_plan.get("speech") or {}
        text = str(speech.get("text", "")).strip()
        if not text:
            lines = [
                str(utterance.get("text", "")).strip()
                for utterance in speech.get("utterances") or []
                if str(utterance.get("text", "")).strip()
            ]
            text = "\n".join(lines)
        text_too_long = util.utf16_len(text) > 4000
        text = util.truncate_utf16(text, 4000)
        if text_too_long:
            text += "…"
        lines = [
            "口播文案：",
            text,
            "",
            "可选补充：",
            f"画幅：{edit_plan['canvas']['ratio']}",
        ]
        title = str((edit_plan.get("semantics") or {}).get("title", "")).strip()
        if title:
            lines.append("视频标题：" + title)
        lines.append(
            "首帧图将在第二步作为图生图参考图提供；请严格按“以参考图人物为主体”"
            "的约束撰写提示词2。"
        )
        return "\n".join(lines)

    def _fallback_cover_prompt(self, edit_plan: Dict[str, Any]) -> str:
        semantics = edit_plan.get("semantics") or {}
        subtitles = edit_plan.get("subtitles") or {}
        title = str(semantics.get("title", "")).strip()
        if not title:
            title = str(subtitles.get("titleText", "")).strip()
        if not title and str(edit_plan.get("sourceName", "")).strip():
            title = os.path.splitext(
                os.path.basename(str(edit_plan.get("sourceName", "")))
            )[0]
        if not title:
            fallback = edit_plan.get("originalSourcePath") or edit_plan.get("sourcePath") or ""
            title = os.path.splitext(os.path.basename(str(fallback)))[0]
        title = " ".join(title.split())
        title = util.truncate_utf16(title, 14)

        points: List[str] = []
        for segment in semantics.get("segments") or []:
            point = str(segment.get("title", "")).strip()
            if point and point not in points:
                points.append(point)
            if len(points) >= 3:
                break
        core = "、".join(points)
        if not core:
            core = str(semantics.get("description", "")).strip()
        core = util.truncate_utf16(core, 60)

        keywords: List[str] = []
        for keyword in semantics.get("keywords") or []:
            clean = str(keyword).strip()
            if clean and clean not in keywords:
                keywords.append(clean)
            if len(keywords) >= 6:
                break

        orientation = (
            "横版 16:9"
            if int(edit_plan["canvas"]["width"]) >= int(edit_plan["canvas"]["height"])
            else "竖版 9:16"
        )
        lines = [
            "以参考图中的真人为海报主体，保留人物的外貌、发型、服装与所处场景，"
            "生成一张" + orientation + "的短视频封面海报。",
        ]
        if title:
            lines.append(f"视频主题：{title}。")
        if core:
            lines.append(f"内容要点：{core}。")
        if keywords:
            lines.append("关键词：" + "、".join(keywords) + "。")
        lines.append(
            "画面要求：真实摄影质感，主体清晰突出，半身或近景构图，背景干净并"
            "适度虚化，光线通透有层次，色调与参考图协调，具有吸引点击的视觉冲击力。"
        )
        if not title:
            lines.append(
                "文字要求：画面中不要出现任何文字、水印、Logo、二维码、拼贴或多分格。"
            )
        else:
            lines.append(
                f"文字要求：只排入一行清晰醒目的主标题「{title}」，字体现代、"
                "排版简洁；不要出现其他文字、水印、Logo、二维码、拼贴或多分格。"
            )
        return "\n".join(lines)

    def _ensure_cover_prompt(self, edit_plan: Dict[str, Any]) -> None:
        cover_plan = edit_plan.setdefault("cover", {})
        self._log(
            STAGE_COMPOSE,
            f"正在用口播内容生成封面提示词 2（{cover_client.PROMPT_MODEL}）…",
            "ai",
        )
        try:
            prompt = cover_client.generate_prompt(
                self.options.api_url,
                self.options.api_key,
                self._cover_oral_content(edit_plan),
                on_status=lambda text: self._log(STAGE_COMPOSE, text, "info"),
            )
            cover_plan["prompt"] = prompt
            self._log(
                STAGE_COMPOSE,
                f"封面提示词 2 已生成（{util.utf16_len(prompt)} 字）",
                "ok",
            )
        except Exception as error:
            cover_plan["prompt"] = self._fallback_cover_prompt(edit_plan)
            self._log(
                STAGE_COMPOSE,
                f"封面提示词生成失败，改用本地兜底提示词：{error}",
                "muted",
            )

    def _add_cover_track(self, edit_plan: Dict[str, Any],
                         draft: Dict[str, str]) -> None:
        canvas = edit_plan["canvas"]
        cover_plan = edit_plan.setdefault("cover", {
            "prompt": "",
            "localPath": "",
            "uploadedUrl": "",
            "startMs": 0,
            "endMs": COVER_END_MS,
        })
        cover_plan["startMs"] = 0
        cover_plan["endMs"] = COVER_END_MS
        self._ensure_cover_prompt(edit_plan)

        cover_key = util.sha1_hex("|".join([
            util.file_fingerprint(edit_plan["sourcePath"]),
            cover_client.IMAGE_MODEL,
            str(cover_plan.get("prompt", "")),
            f"{canvas['width']}x{canvas['height']}",
        ]))
        cover_path = os.path.join(
            self.options.cache_dir, "covers", f"cover_{cover_key}.jpg"
        )
        self._log(
            STAGE_COMPOSE,
            f"正在用口播首帧生成封面海报（{cover_client.IMAGE_MODEL}）…",
            "ai",
        )
        frame_path = os.path.join(self.work_dir, "cover_frame.jpg")
        try:
            media.extract_first_frame(
                edit_plan["sourcePath"], frame_path, **self._ffmpeg_kwargs()
            )
        except Exception as error:
            self._log(
                STAGE_COMPOSE,
                f"口播首帧提取失败，成片继续输出：{error}",
                "muted",
            )
            return
        self._log(
            STAGE_COMPOSE, "已提取口播首帧，正在上传封面参考图…", "info"
        )
        try:
            frame_url = capcut.upload_file(frame_path, self.options.api_key)
        except Exception as error:
            self._log(
                STAGE_COMPOSE,
                f"口播首帧上传失败，封面跳过：{error}",
                "muted",
            )
            return
        self._log(
            STAGE_COMPOSE, "封面参考图已就绪，正在调用图生图生成封面…", "info"
        )
        raw_path = os.path.join(self.work_dir, "cover_raw.jpg")
        try:
            cover_client.generate(
                self.options.api_url,
                self.options.api_key,
                frame_url,
                str(cover_plan.get("prompt", "")),
                canvas["width"],
                canvas["height"],
                raw_path,
                on_status=lambda text: self._log(STAGE_COMPOSE, text, "info"),
            )
        except Exception as error:
            self._log(
                STAGE_COMPOSE,
                f"封面生成失败，成片继续输出：{error}",
                "muted",
            )
            return

        part_path = cover_path + ".part.jpg"
        try:
            media.prepare_canvas_image(
                raw_path, canvas["width"], canvas["height"], part_path,
                **self._ffmpeg_kwargs(),
            )
        except Exception as error:
            self._log(
                STAGE_COMPOSE,
                f"封面预处理失败，成片继续输出：{error}",
                "muted",
            )
            return
        os.makedirs(os.path.dirname(cover_path), exist_ok=True)
        util.remove_file_quietly(cover_path)
        poster_path = cover_path
        try:
            os.replace(part_path, cover_path)
        except OSError:
            poster_path = part_path
            self._log(
                STAGE_COMPOSE,
                "封面文件写入失败，本次使用临时文件",
                "muted",
            )
        self._log(
            STAGE_COMPOSE,
            f"封面海报已生成：{canvas['width']}×{canvas['height']}",
            "ok",
        )
        cover_plan["localPath"] = poster_path

        self._log(STAGE_COMPOSE, "正在写入封面轨道…", "info")
        try:
            uploaded_url = capcut.upload_file(poster_path, self.options.api_key)
        except Exception as error:
            self._log(
                STAGE_COMPOSE,
                f"封面海报上传失败，已跳过：{error}",
                "muted",
            )
            return
        image = {
            "url": uploaded_url,
            "width": canvas["width"],
            "height": canvas["height"],
            "startUs": int(cover_plan["startMs"]) * 1000,
            "endUs": int(cover_plan["endMs"]) * 1000,
            "inAnimation": "",
            "outAnimation": "",
            "inAnimationDurationUs": 0,
            "outAnimationDurationUs": 0,
            "transition": "",
            "transitionDurationUs": 0,
        }
        try:
            capcut.add_images(draft["url"], [image], 1.0, 0, 0)
        except Exception as error:
            self._log(
                STAGE_COMPOSE,
                f"封面轨道写入失败，已跳过：{error}",
                "muted",
            )
            return
        cover_plan["uploadedUrl"] = uploaded_url

        subtitles = edit_plan["subtitles"]
        if int(subtitles["titleStartMs"]) < int(cover_plan["endMs"]):
            subtitles["titleStartMs"] = int(cover_plan["endMs"])
        for cue in subtitles.get("cues") or []:
            if int(cue["startMs"]) < int(cover_plan["endMs"]):
                cue["startMs"] = int(cover_plan["endMs"])
            if int(cue["endMs"]) <= int(cue["startMs"]):
                cue["endMs"] = min(
                    int(edit_plan["durationMs"]), int(cue["startMs"]) + 300
                )
        self._log(
            STAGE_COMPOSE,
            f"封面海报已写入成片开头（0–{cover_plan['endMs']} 毫秒）",
            "ok",
        )

    def _add_subtitle_tracks(self, edit_plan: Dict[str, Any],
                             draft: Dict[str, str]) -> None:
        subtitles = edit_plan["subtitles"]
        canvas = edit_plan["canvas"]
        if subtitles.get("titleFx") and subtitles.get("titleText"):
            style = {
                "font": capcut.DEFAULT_CAPTION_FONT,
                "fontSize": 14,
                "textColor": "#FFFFFF",
                "borderColor": "#000000",
                "borderAlpha": 0.35,
                "borderWidth": 20.0,
                "alignment": 1,
                "transformX": 0.0,
                "transformY": int(canvas["height"]) * 0.30,
                "bold": True,
                "hasShadow": True,
                "hasBackground": True,
                "backgroundColor": "#000000",
                "backgroundAlpha": 0.35,
            }
            title = {
                "startUs": int(subtitles["titleStartMs"]) * 1000,
                "endUs": int(subtitles["titleEndMs"]) * 1000,
                "text": subtitles["titleText"],
                "inAnimation": "渐显",
                "inAnimationDurationUs": 200000,
            }
            try:
                capcut.add_captions(draft["url"], [title], style)
                self._log(
                    STAGE_COMPOSE,
                    f"生成片头标题「{subtitles['titleText']}」",
                    "ai",
                )
            except Exception as error:
                self._log(
                    STAGE_COMPOSE,
                    f"标题花字写入失败，已跳过：{error}",
                    "muted",
                )

        cues = subtitles.get("cues") or []
        if not cues:
            return
        preset = subtitles.get("preset", "keyword")
        style = {
            "font": capcut.DEFAULT_CAPTION_FONT,
            "fontSize": 12,
            "textColor": "#FFFFFF",
            "borderColor": "",
            "borderAlpha": 1.0,
            "borderWidth": 30.0,
            "alignment": 1,
            "transformX": 0.0,
            "transformY": 0.0,
            "bold": False,
            "hasShadow": True,
            "hasBackground": False,
            "backgroundColor": "#000000",
            "backgroundAlpha": 0.5,
        }
        if preset == "keyword":
            style.update({
                "fontSize": 11,
                "borderColor": "#000000",
                "borderAlpha": 0.35,
                "borderWidth": 18.0,
                "transformY": -int(canvas["height"]) * 0.40,
            })
        elif preset == "big":
            style.update({
                "fontSize": 16,
                "borderColor": "#000000",
                "borderAlpha": 0.45,
                "borderWidth": 26.0,
                "transformY": -int(canvas["height"]) * 0.36,
                "bold": True,
            })
        else:
            style.update({
                "fontSize": 9,
                "hasShadow": True,
                "transformY": -int(canvas["height"]) * 0.41,
            })

        captions: List[Dict[str, Any]] = []
        for cue in cues:
            caption = {
                "startUs": int(cue["startMs"]) * 1000,
                "endUs": int(cue["endMs"]) * 1000,
                "text": cue["text"],
                "keyword": "",
                "keywordColor": "",
                "keywordFontSize": 0,
                "fontSize": 0,
                "inAnimation": cue.get("animation", ""),
                "inAnimationDurationUs": 160000,
            }
            if cue.get("keywords") and preset == "keyword":
                caption["keyword"] = "|".join(cue["keywords"])
                caption["keywordColor"] = "#6E8BFF"
                caption["keywordFontSize"] = int(style["fontSize"]) + 2
            captions.append(caption)
        capcut.add_captions(draft["url"], captions, style)
        self._log(
            STAGE_COMPOSE,
            f"已写入 {len(captions)} 条关键词字幕",
            "ok",
        )

    def _build_bgm_segments(self, bgm: Dict[str, Any],
                            duration_ms: int) -> List[Dict[str, Any]]:
        segments: List[Dict[str, Any]] = []
        if not bgm.get("url") or int(bgm.get("durationMs", 0)) <= 0 or duration_ms <= 0:
            return segments
        cursor = 0
        bgm_duration = int(bgm["durationMs"])
        while cursor < duration_ms:
            cue = dict(bgm)
            cue["startMs"] = cursor
            cue["endMs"] = min(duration_ms, cursor + bgm_duration)
            segments.append(cue)
            cursor = cue["endMs"]
        return segments

    def _add_audio_tracks(self, edit_plan: Dict[str, Any],
                          draft: Dict[str, str]) -> None:
        audio = edit_plan["audio"]
        # 素材服务签名 URL 只有 24 小时有效期：写轨前按 resourceId 实时重新
        # 通过 AK/SK 获取最新地址，绝不使用旧计划/上一轮成片保存的 URL。
        if audio.get("sfxEnabled") and audio.get("sfx"):
            sfx_infos: List[Dict[str, Any]] = []
            fresh_catalog: Optional[List[Dict[str, Any]]] = None
            for cue in audio["sfx"]:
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
                        STAGE_COMPOSE,
                        f"音效「{cue.get('name', '')}」地址重新获取失败，已跳过：{error}",
                        "muted",
                    )
                    continue
                cue["url"] = fresh_url
                sfx_infos.append({
                    "url": fresh_url,
                    "startUs": int(cue["startMs"]) * 1000,
                    "endUs": int(cue["endMs"]) * 1000,
                    "durationUs": max(0, int(cue.get("durationMs", 0))) * 1000,
                    "volume": float(cue.get("volume", SFX_VOLUME)),
                })
            if sfx_infos:
                try:
                    capcut.add_audios(draft["url"], sfx_infos)
                    self._log(
                        STAGE_COMPOSE,
                        f"已写入 {len(sfx_infos)} 处音效",
                        "info",
                    )
                except Exception as error:
                    self._log(
                        STAGE_COMPOSE,
                        f"音效写入失败，已跳过：{error}",
                        "muted",
                    )

        bgm = audio.get("bgm") or {}
        has_bgm = bool(
            bgm.get("resourceId") or bgm.get("url") or bgm.get("name")
        )
        if audio.get("bgmEnabled") and has_bgm:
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
                    STAGE_COMPOSE,
                    f"背景音乐地址重新获取失败，已跳过：{error}",
                    "muted",
                )
            if fresh_url:
                bgm["url"] = fresh_url
                segments = self._build_bgm_segments(
                    bgm, int(edit_plan["durationMs"])
                )
                bgm_infos = [{
                    "url": cue["url"],
                    "startUs": int(cue["startMs"]) * 1000,
                    "endUs": int(cue["endMs"]) * 1000,
                    "durationUs": int(cue.get("durationMs", 0)) * 1000,
                    "volume": float(cue.get("volume", BGM_VOLUME)),
                } for cue in segments]
                try:
                    capcut.add_audios(draft["url"], bgm_infos)
                    self._log(
                        STAGE_COMPOSE,
                        "已写入 BGM「%s」%s"
                        % (
                            bgm.get("name", ""),
                            f" · 循环 {len(segments)} 段"
                            if len(segments) > 1 else "",
                        ),
                        "info",
                    )
                except Exception as error:
                    self._log(
                        STAGE_COMPOSE,
                        f"BGM 写入失败，已跳过：{error}",
                        "muted",
                    )

    # ------------------------------------------------------------------
    # 渲染与结果
    # ------------------------------------------------------------------

    def _render(self, edit_plan: Dict[str, Any]
                ) -> Tuple[str, str, str]:
        draft_url = str(edit_plan.get("draftUrl", ""))
        self._log(STAGE_RENDER, "正在提交云渲染…", "info")
        capcut.gen_video(draft_url, self.options.api_key)
        self._log(
            STAGE_RENDER,
            "已提交云渲染：%d×%d · %dfps · %s"
            % (
                edit_plan["canvas"]["width"],
                edit_plan["canvas"]["height"],
                edit_plan["canvas"]["fps"],
                util.format_elapsed(int(edit_plan["durationMs"])),
            ),
            "info",
        )

        started = time.monotonic()
        last_reported = -1
        completed = False
        while time.monotonic() - started < RENDER_TIMEOUT_SECONDS:
            try:
                status = capcut.gen_video_status(draft_url)
            except Exception as error:
                self._log(STAGE_RENDER, f"查询渲染状态失败：{error}", "muted")
            else:
                if status["status"] == "failed":
                    reason = status.get("errorMessage") or "未知原因"
                    raise PipelineError(f"云渲染失败：{reason}")
                if status["status"] == "completed":
                    completed = True
                    break
                progress = status.get("progress", 0)
                if progress >= last_reported + 20:
                    last_reported = progress
                    self._log(
                        STAGE_RENDER,
                        f"云渲染 {progress}% · 已渲染约 {progress}% 帧",
                        "info",
                    )
            time.sleep(RENDER_POLL_SECONDS)
        if not completed:
            raise PipelineError(
                "云渲染超时（超过 30 分钟），请稍后在剪映草稿中查看。"
            )

        final_status = capcut.gen_video_status(draft_url)
        video_url = str(final_status.get("videoUrl", ""))
        if not video_url:
            raise PipelineError("云渲染完成但未返回成片地址。")
        self._log(STAGE_RENDER, "渲染完成，正在下载成片…", "ok")

        output_path = os.path.join(
            self.options.output_dir, safe_file_name(edit_plan) + ".mp4"
        )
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
        if edit_plan.get("outputBoth"):
            self._log(STAGE_RENDER, "正在下载剪映草稿…", "info")
            import draft_download
            try:
                draft_path = draft_download.download_draft(
                    self.draft_id,
                    project_name(edit_plan),
                    self.options.draft_dir,
                    progress=lambda text: self._log(STAGE_RENDER, text, "info"),
                )
                self._log(
                    STAGE_RENDER, f"剪映草稿已写入：{draft_path}", "ok"
                )
            except Exception as error:
                self._log(
                    STAGE_RENDER,
                    f"剪映草稿下载失败，可稍后重试：{error}",
                    "muted",
                )

        preview_path = ""
        preview_target = ffmpeg.poster_frame_cache_path(
            self.options.cache_dir, output_path
        )
        try:
            ffmpeg.extract_poster_frame(
                output_path, preview_target, **self._ffmpeg_kwargs()
            )
            preview_path = preview_target
        except Exception as error:
            cover_local = str(
                (edit_plan.get("cover") or {}).get("localPath", "")
            )
            if cover_local and os.path.isfile(cover_local):
                preview_path = cover_local
            self._log(
                STAGE_RENDER, f"成片首帧预览生成失败：{error}", "muted"
            )
        return output_path, draft_path, preview_path

    def _make_result(self, edit_plan: Dict[str, Any], video_path: str,
                     draft_path: str, preview_path: str) -> Dict[str, Any]:
        now = util.current_ms()
        subtitles = edit_plan["subtitles"]
        shot_plans = edit_plan["shots"]["shots"]
        audio = edit_plan["audio"]
        semantics = edit_plan["semantics"]
        speech = edit_plan["speech"]
        duration_label = util.format_elapsed(int(edit_plan["durationMs"]))
        transition_count = sum(
            1 for shot in shot_plans if shot.get("transition")
        )
        result: Dict[str, Any] = {
            "id": f"oral-{now}",
            "projectName": project_name(edit_plan),
            "title": semantics.get("title", ""),
            "description": semantics.get("description", ""),
            "tags": list(semantics.get("tags") or []),
            "templateId": edit_plan.get("templateId", "clean"),
            "ratio": edit_plan["canvas"]["ratio"],
            "durationLabel": duration_label,
            "fileSize": util.format_file_size(
                os.path.getsize(video_path) if os.path.isfile(video_path) else 0
            ),
            "outputBoth": bool(edit_plan.get("outputBoth")),
            "generatedAt": now,
            "sourceLabel": "真人口播 · " + duration_label,
            "script": speech.get("text", ""),
            "subtitleCount": len(subtitles.get("cues") or []),
            "brollCount": len(shot_plans),
            "draftGenerated": bool(draft_path),
            "filePath": video_path,
            "previewPath": preview_path,
            "draftPath": draft_path,
            "draftId": self.draft_id,
            "editPlanPath": self.edit_plan_path,
            "videoCodec": media.video_codec_name(
                video_path, **self._ffmpeg_kwargs()
            ),
            "sourcePath": (
                edit_plan.get("originalSourcePath")
                or edit_plan.get("sourcePath", "")
            ),
            "breathCut": bool(self.options.breath_cut),
            "breathCutInstruction": (
                (self.options.breath_cut_instruction or "").strip()
                if self.options.breath_cut else ""
            ),
            "denoise": bool(self.options.denoise),
            "denoiseLevel": (
                self.options.denoise_level
                if self.options.denoise_level in ("light", "standard", "strong")
                else "standard"
            ),
            "materials": [
                material for material in self.options.materials
                if str(material.get("filePath", "")).strip()
            ],
            "highlights": [
                ["字幕", f"{len(subtitles.get('cues') or [])} 条 · "
                          f"{_subtitle_preset_name(subtitles.get('preset', 'keyword'))}"],
                ["素材", f"{len(shot_plans)} 处 B-Roll"],
            ],
        }
        breath_count = int(self.trim_stats.get("fillerCount", 0)) + int(
            self.trim_stats.get("silenceCount", 0)
        )
        if self.options.breath_cut and breath_count > 0:
            result["highlights"].append([
                "剪气口",
                "%d 处 · 省 %.1f 秒"
                % (breath_count, int(self.trim_stats.get("removedMs", 0)) / 1000.0),
            ])
        if self.options.denoise and self.denoise_applied:
            result["highlights"].append([
                "降噪",
                f"{_denoise_level_name(self.options.denoise_level)} · 人声轨",
            ])
        bgm_name = str((audio.get("bgm") or {}).get("name", ""))
        result["highlights"].extend([
            ["节奏", f"{transition_count} 个转场"],
            ["模板", "清透讲解"],
            ["音效", f"{len(audio.get('sfx') or [])} 处"],
            ["BGM", bgm_name or ("未获取" if audio.get("bgmEnabled") else "未启用")],
            ["语义", f"{len(semantics.get('segments') or [])} 个段落"],
            ["说话人", f"{max(1, len(speech.get('speakers') or []))} 位"],
        ])
        return result
