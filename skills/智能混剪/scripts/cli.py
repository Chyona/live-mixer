"""智能混剪助手命令行：script / voices / run / doctor / download-draft / init / selftest。

交互流程（与客户端一致）：
1. 用户先输入标题或文案，用 script 得到最终口播文案；
2. 用户从音色库选择配音，用 voices 查看；
3. 用户确认文案与配音后，准备视频/图片素材并运行 run。
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from typing import Any, Dict, List, Optional

import capcut
import config as config_module
import draft_download
import http_client as http
import locator
import pipeline
import selftest as selftest_module
import studio
from config import MixcutConfig
from pipeline import MixcutOptions
from version import __version__

SUPPORTED_IMAGE_SUFFIXES = {"png", "jpg", "jpeg", "webp", "heic", "gif"}
SUPPORTED_VIDEO_SUFFIXES = {"mp4", "mov", "m4v", "mkv", "avi", "webm"}
STYLE_CHOICES = ["planting", "review", "story", "种草", "评测", "故事"]


def _emit(payload: Dict[str, Any]) -> None:
    print(json.dumps(payload, ensure_ascii=False, indent=2))


def _progress(args: argparse.Namespace):
    def report(message: str) -> None:
        if not getattr(args, "quiet", False):
            print(message, file=sys.stderr, flush=True)
    return report


def _load_config(args: argparse.Namespace) -> MixcutConfig:
    return config_module.load(
        getattr(args, "config", None),
        api_key_override=getattr(args, "api_key", "") or "",
        api_url_override=getattr(args, "api_url", "") or "",
        output_override=getattr(args, "output_dir", "") or "",
        draft_override=getattr(args, "draft_dir", "") or "",
        cache_override=getattr(args, "cache_dir", "") or "",
    )


def _flatten(values: Optional[List[List[str]]]) -> List[str]:
    result: List[str] = []
    for group in values or []:
        result.extend(group)
    return result


def _expand_material_paths(raw_paths: List[str]) -> List[str]:
    expanded: List[str] = []
    seen = set()
    for path in raw_paths:
        absolute = os.path.abspath(os.path.expanduser(path))
        candidates: List[str] = []
        if os.path.isdir(absolute):
            for name in sorted(os.listdir(absolute)):
                candidate = os.path.join(absolute, name)
                if not os.path.isfile(candidate):
                    continue
                suffix = os.path.splitext(name)[1].lstrip(".").lower()
                if (suffix in SUPPORTED_IMAGE_SUFFIXES
                        or suffix in SUPPORTED_VIDEO_SUFFIXES):
                    candidates.append(candidate)
        else:
            candidates.append(absolute)
        for candidate in candidates:
            if candidate in seen:
                continue
            seen.add(candidate)
            expanded.append(candidate)
    return expanded


FRIENDLY_HELP = """\
智能混剪助手
============================================================
三步完成一条 AI 混剪成片：

  1. 用户先输入标题或文案 → 生成 / 整理口播文案
     python3 scripts/mixcut.py script --prompt "夏天通勤防晒"
     python3 scripts/mixcut.py script --prompt "第一句。第二句。完整原文…"

  2. 文案确认后，让用户选择配音（不选则默认 Vivi）
     python3 scripts/mixcut.py voices --recommended
     python3 scripts/mixcut.py voices

  3. 用户确认文案与配音后，准备素材并开始混剪
     python3 scripts/mixcut.py run \\
       --script "确认后的口播文案" \\
       --voice zh_female_vv_uranus_bigtts \\
       --materials ./素材1.mp4 ./素材2.jpg

素材要求：至少 1 个、可混合视频与图片。
  视频：MP4 / MOV / M4V / MKV / AVI / WEBM
  图片：PNG / JPG / JPEG / WEBP / HEIC / GIF
  可以逐个给文件，也可以直接给一个素材目录。
  没有准备好素材时不要开始混剪。

还需要一个 API 密钥（TTS / ASR / 大模型 / 剪映小助手）：
  export LIVEMIX_API_KEY="你的密钥"
  或编辑 ~/.livemix/config.json 的 service.apiKey。

默认参数（与 LiveMix 客户端一致，未输入时全部使用默认值）：
  9:16 竖屏 · 种草风格 · Vivi 音色 · 转场 / 特效 / 滤镜 / BGM / 音效开启
  成片与剪映草稿同时交付。

其它命令：
  doctor          检查 ffmpeg、配置与 API 密钥
  download-draft  下载并安装本机剪映草稿
  init            写入默认配置文件
  selftest        纯逻辑自检（不联网）
"""


def command_script(args: argparse.Namespace) -> int:
    style = studio.normalize_style(args.style)
    prompt = (args.prompt or "").strip()
    script = studio.generate_script_from_prompt(prompt, style, args.variant)
    stats = studio.script_stats(script)
    source = studio.script_source(prompt)
    source_notes = {
        "title_template": (
            "输入被判定为标题，已按所选风格模板扩写；"
            "请让用户确认，或直接改写文案。"
        ),
        "original_copy": (
            "输入被判定为完整原文，已保留最多 8 句并追加一句该风格 CTA；"
            "请让用户确认，或去掉不想要的 CTA。"
        ),
        "default": "未提供标题/文案，已使用该风格的默认示例文案。",
    }
    _emit({
        "ok": True,
        "prompt": prompt,
        "source": source,
        "source_note": source_notes.get(source, ""),
        "style": style,
        "style_name": studio.style_name(style),
        "variant": args.variant,
        "script": script,
        "lines": studio.script_lines(script),
        "stats": stats,
        "default_voice": studio.default_voice_summary(),
        "ratio": args.ratio,
        "ratio_dimensions": studio.ratio_dimensions(args.ratio),
        "ratio_hint": studio.ratio_hint(args.ratio),
        "note": (
            "文案已按 LiveMix 客户端规则生成。请把这段文案展示给用户确认；"
            "确认后用 voices 选择配音，再运行 run。"
        ),
    })
    return 0


def command_voices(args: argparse.Namespace) -> int:
    voices = studio.voices(recommended_only=bool(args.recommended))
    _emit({
        "ok": True,
        "default": studio.DEFAULT_VOICE_ID,
        "default_voice": studio.default_voice_summary(),
        "count": len(voices),
        "recommended_only": bool(args.recommended),
        "voices": voices,
        "note": (
            "让用户从列表中选择音色；用户没有偏好时使用默认 Vivi。"
            "确认音色后再运行 run。"
        ),
    })
    return 0


def _missing_inputs_message(script: str, materials: List[str]) -> str:
    lines: List[str] = ["还没有开始混剪："]
    if not script:
        lines.append("  ✗ 缺少确认后的口播文案（--script）。")
        lines.append("    请先用 script 生成文案并让用户确认。")
    else:
        lines.append(f"  ✓ 口播文案：{len(script)} 字")
    if not materials:
        lines.append("  ✗ 缺少素材（--materials 或 -m，至少 1 个视频/图片）。")
    else:
        lines.append(f"  ✓ 素材：{len(materials)} 个")
    lines.append("")
    lines.append("正确顺序：script 生成文案 → voices 选择配音 → 用户确认 → run。")
    lines.append("")
    lines.append(FRIENDLY_HELP)
    return "\n".join(lines)


def command_run(args: argparse.Namespace) -> int:
    script = (args.script or "").strip()
    raw_materials = _flatten(args.materials) + _flatten(args.material)
    material_paths = _expand_material_paths(raw_materials)
    if not script or not material_paths:
        print(
            _missing_inputs_message(script, material_paths), file=sys.stderr
        )
        _emit({
            "ok": False,
            "error": "缺少确认后的文案或素材，未开始混剪。",
            "missing": {
                "script": not bool(script),
                "materials": not bool(material_paths),
            },
            "hint": "先 script 生成文案、voices 选择配音，确认后再 run。",
        })
        return 2

    requested_voice = (args.voice or "").strip()
    if requested_voice:
        matched = studio.find_voice(requested_voice)
        if not matched:
            message = (
                f"未知音色：{requested_voice}。请运行 voices 查看可用音色；"
                f"不指定音色时默认使用 {studio.DEFAULT_VOICE_ID}（Vivi）。"
            )
            print(message, file=sys.stderr)
            _emit({"ok": False, "error": message})
            return 2
        voice_id = matched["id"]
    else:
        voice_id = studio.DEFAULT_VOICE_ID

    style = studio.normalize_style(args.style)
    cfg = _load_config(args)
    transitions = cfg.finish_transitions if args.transitions is None else args.transitions
    effects = cfg.finish_effects if args.effects is None else args.effects
    filters = cfg.finish_filters if args.filters is None else args.filters
    bgm = cfg.finish_bgm if args.bgm is None else args.bgm
    sfx = cfg.finish_sfx if args.sfx is None else args.sfx
    if not cfg.api_key:
        message = (
            "尚未配置 API 密钥。请设置 LIVEMIX_API_KEY，或在 "
            "~/.livemix/config.json 的 service.apiKey 中填写。"
        )
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2
    if not locator.ffmpeg_path(cfg.ffmpeg_path) or not locator.ffprobe_path(cfg.ffmpeg_path):
        message = (
            "未找到 ffmpeg / ffprobe。请安装后加入 PATH，或设置 "
            "LIVEMIX_FFMPEG_DIR / 配置文件的 recording.ffmpegPath。"
        )
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2

    materials, skipped = pipeline.make_materials(material_paths)
    if not materials:
        message = (
            "提供的素材都不可用：仅支持 MP4/MOV/M4V/MKV/AVI/WEBM 与 "
            "PNG/JPG/JPEG/WEBP/HEIC/GIF。"
        )
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2
    for path in skipped:
        print(f"[提示] 已跳过不可用的素材：{path}", file=sys.stderr, flush=True)

    report = _progress(args)
    voice = studio.get_voice(voice_id)
    report("============================================================")
    report("开始智能混剪")
    report(f"  口播文案：{len(script)} 字")
    report(
        "  配音音色：%s · %s（%s）"
        % (voice.get("name", ""), voice.get("label", ""), voice_id)
    )
    report(f"  素材：{len(materials)} 个")
    report(
        "  混剪参数：%s · %s · 转场%s · 特效%s · 滤镜%s · BGM%s · 音效%s · "
        "剪映草稿%s"
        % (
            args.ratio,
            studio.style_name(style),
            "开" if transitions else "关",
            "开" if effects else "关",
            "开" if filters else "关",
            "开" if bgm else "关",
            "开" if sfx else "关",
            "同时下载" if args.download_draft else "不下载",
        )
    )
    report("============================================================")

    options = MixcutOptions.from_config(
        cfg,
        script,
        materials,
        prompt=args.prompt or "",
        voice_id=voice_id,
        style=style,
        ratio=args.ratio,
        transitions=transitions,
        effects=effects,
        filters=filters,
        bgm=bgm,
        sfx=sfx,
        download_draft=args.download_draft,
        run_id=args.run_id,
        keep_work=args.keep_work,
    )
    runner = pipeline.MixcutPipeline(
        options, cfg, progress=report, quiet=bool(args.quiet)
    )
    try:
        result = runner.run()
    except pipeline.PipelineError as error:
        _emit({"ok": False, "error": str(error), "logs": runner.logs})
        return 1
    except KeyboardInterrupt:
        _emit({"ok": False, "error": "已取消生成", "logs": runner.logs})
        return 130
    except Exception as error:  # 意外错误也输出可读 JSON
        import traceback
        traceback.print_exc(file=sys.stderr)
        _emit({"ok": False, "error": str(error), "logs": runner.logs})
        return 1

    if getattr(args, "json_out", ""):
        out_path = os.path.abspath(os.path.expanduser(args.json_out))
        try:
            os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
            with open(out_path, "w", encoding="utf-8") as handle:
                json.dump(result, handle, ensure_ascii=False, indent=2)
                handle.write("\n")
        except OSError as error:
            print(
                f"[提示] 结果 JSON 另存失败（成片不受影响）：{error}",
                file=sys.stderr, flush=True,
            )
    _emit(result)
    return 0


def command_doctor(args: argparse.Namespace) -> int:
    cfg = _load_config(args)
    ffmpeg = locator.ffmpeg_path(cfg.ffmpeg_path)
    ffprobe = locator.ffprobe_path(cfg.ffmpeg_path)
    recommended = [
        voice["id"] for voice in studio.voices(recommended_only=True)
    ]
    result: Dict[str, Any] = {
        "ok": bool(ffmpeg and ffprobe),
        "version": __version__,
        "config_path": cfg.config_path,
        "config_exists": os.path.isfile(cfg.config_path),
        "api_url": cfg.api_url,
        "api_key_configured": bool(cfg.api_key),
        "ffmpeg": ffmpeg,
        "ffprobe": ffprobe,
        "paths": {
            "output": cfg.output_dir,
            "draft": cfg.draft_dir,
            "cache": cfg.cache_dir,
        },
        "defaults": {
            "style": studio.DEFAULT_STYLE,
            "styleName": studio.style_name(studio.DEFAULT_STYLE),
            "ratio": studio.DEFAULT_RATIO,
            "voiceId": studio.DEFAULT_VOICE_ID,
            "voiceName": studio.get_voice(studio.DEFAULT_VOICE_ID)["name"],
            "transitions": cfg.finish_transitions,
            "effects": cfg.finish_effects,
            "filters": cfg.finish_filters,
            "bgm": cfg.finish_bgm,
            "sfx": cfg.finish_sfx,
            "downloadDraft": True,
            "finishSettingsFromConfig": True,
            "maxSceneClipsPerVideo": 8,
            "targetMainShots": "每 3.2 秒 1 个，限制在 4–40 个",
        },
        "models": {
            "llm": "deepseek-flash",
            "tts": "seed-tts-2.0",
            "asr": "volc.bigasr.auc_turbo",
            "asrFallback": "qwen3-asr-flash",
        },
        "voices": {
            "count": len(studio.VOICES),
            "recommended": recommended,
        },
    }
    if args.ping:
        if not cfg.api_key:
            result["ping"] = {"ok": False, "message": "尚未配置 API 密钥。"}
            result["ok"] = False
        else:
            url = cfg.api_url.rstrip("/") + "/models"
            response = http.get(
                url,
                headers={"Authorization": f"Bearer {cfg.api_key}"},
                timeout=20,
            )
            result["ping"] = {
                "ok": response.is_http_ok,
                "status": response.status,
                "message": (
                    "密钥可用" if response.is_http_ok
                    else (response.error or f"HTTP {response.status}")
                ),
            }
            if not response.is_http_ok:
                result["ok"] = False
    _emit(result)
    return 0 if result["ok"] else 1


def command_download_draft(args: argparse.Namespace) -> int:
    cfg = _load_config(args)
    draft_url = (args.draft_url or "").strip()
    draft_id = (args.draft_id or "").strip()
    if not draft_id and draft_url:
        draft_id = capcut.draft_id_from_url(draft_url)
    if not draft_id:
        _emit({
            "ok": False,
            "error": "请提供 --draft-url 或 --draft-id。",
        })
        return 2
    title = (args.title or "").strip() or "智能混剪"
    try:
        local_path = draft_download.download_draft(
            draft_id,
            title,
            cfg.draft_dir,
            progress=_progress(args),
        )
    except Exception as error:
        _emit({"ok": False, "error": str(error)})
        return 1
    _emit({
        "ok": True,
        "draft_id": draft_id,
        "draft_root": cfg.draft_dir,
        "local_path": local_path,
    })
    return 0


def command_init(args: argparse.Namespace) -> int:
    path = (
        os.path.abspath(os.path.expanduser(args.config))
        if getattr(args, "config", None)
        else config_module.default_config_path()
    )
    created = config_module.save_default_config(path, force=args.force)
    _emit({
        "ok": True,
        "created": created,
        "config_path": path,
        "message": (
            "已写入默认配置；请填写 service.apiKey。"
            if created else "配置文件已存在；如需覆盖请加 --force。"
        ),
    })
    return 0


def command_selftest(args: argparse.Namespace) -> int:
    report = selftest_module.run()
    _emit({
        "ok": not report["failures"],
        "tests": report["results"],
        "failures": report["failures"],
    })
    return 0 if not report["failures"] else 1


def _common_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--config", default="",
                        help="配置文件路径（默认 ~/.livemix/config.json）")
    parser.add_argument("--api-url", default="",
                        help="网关地址（默认 https://api.jcaigc.cn/v1）")
    parser.add_argument("--api-key", default="",
                        help="API 密钥（也可用 LIVEMIX_API_KEY）")
    parser.add_argument("--output-dir", default="", help="成片输出目录")
    parser.add_argument("--draft-dir", default="", help="剪映草稿根目录")
    parser.add_argument("--cache-dir", default="", help="智能混剪缓存目录")
    parser.add_argument("--quiet", action="store_true", help="不输出过程日志")
    return parser


def build_parser() -> argparse.ArgumentParser:
    common = _common_parser()
    parser = argparse.ArgumentParser(
        prog="mixcut.py",
        description=(
            "智能混剪助手：标题/文案 → 口播文案 → 选择配音 → "
            "视频/图片素材 → 成片与剪映草稿"
        ),
        epilog="不带参数运行会显示三步交互流程。",
    )
    parser.add_argument("--version", action="version",
                        version=f"%(prog)s {__version__}")
    subparsers = parser.add_subparsers(dest="command")

    script = subparsers.add_parser(
        "script", parents=[common],
        help="按标题或原文生成/整理口播文案（第一步）",
        description=(
            "输入标题或完整原文，按 LiveMix 客户端规则生成最终口播文案。"
            "标题会套用所选风格模板；完整原文最多保留 8 句并追加一句 CTA。"
        ),
    )
    script.add_argument("--prompt", "-p", default="",
                        help="标题或完整口播原文；留空生成该风格默认示例文案")
    script.add_argument("--style", default="planting", choices=STYLE_CHOICES,
                        help="口播风格（默认 planting 种草）")
    script.add_argument("--variant", type=int, default=0,
                        help="换一版模板（默认 0；同一提示词 +1 换下一版）")
    script.add_argument("--ratio", choices=["9:16", "16:9"], default="9:16",
                        help="画布比例（默认 9:16）")
    script.set_defaults(func=command_script)

    voices = subparsers.add_parser(
        "voices", parents=[common],
        help="查看豆包音色库（第二步）",
        description="列出客户端内置的 40 个豆包语音 2.0 音色。",
    )
    voices.add_argument("--recommended", action="store_true",
                        help="只列出推荐音色")
    voices.set_defaults(func=command_voices)

    run = subparsers.add_parser(
        "run", parents=[common],
        help="用户确认文案与配音后，开始智能混剪（第三步）",
        description=(
            "输入已确认的口播文案、音色与视频/图片素材，其余参数全部使用 "
            "LiveMix 客户端默认值。"
        ),
    )
    run.add_argument("--script", default="",
                     help="用户确认后的最终口播文案（必填）")
    run.add_argument("--prompt", default="",
                     help="原始标题/提示词（仅写入剪辑计划，可留空）")
    run.add_argument("--voice", default="",
                     help=f"配音音色 ID 或名称（默认 {studio.DEFAULT_VOICE_ID}）")
    run.add_argument("--style", default="planting", choices=STYLE_CHOICES,
                     help="口播风格（默认 planting 种草；需与生成文案时一致）")
    run.add_argument("--ratio", choices=["9:16", "16:9"], default="9:16",
                     help="画布比例（默认 9:16）")
    run.add_argument(
        "--materials", "-m", nargs="+", action="append", default=None,
        metavar="PATH", help="视频/图片素材路径或素材目录，可给多个",
    )
    run.add_argument(
        "--material", nargs="+", action="append", default=None,
        metavar="PATH", help="追加素材（与 --materials 等价）",
    )
    run.add_argument("--no-transitions", dest="transitions",
                     action="store_false", default=None,
                     help="关闭动态转场（默认跟随成片设置，未设置时开启）")
    run.add_argument("--no-effects", dest="effects", action="store_false",
                     default=None,
                     help="关闭画面特效（默认跟随成片设置，未设置时开启）")
    run.add_argument("--no-filters", dest="filters", action="store_false",
                     default=None,
                     help="关闭滤镜（默认跟随成片设置，未设置时开启）")
    run.add_argument("--no-bgm", dest="bgm", action="store_false",
                     default=None,
                     help="关闭背景音乐（默认跟随成片设置，未设置时开启）")
    run.add_argument("--no-sfx", dest="sfx", action="store_false",
                     default=None,
                     help="关闭音效（默认跟随成片设置，未设置时开启）")
    run.add_argument("--no-draft", dest="download_draft",
                     action="store_false", default=True,
                     help="不下载剪映草稿（默认同时下载）")
    run.add_argument("--run-id", type=int, default=1,
                     help="本次运行编号（写入计划文件名，默认 1）")
    run.add_argument("--keep-work", action="store_true", default=False,
                     help="保留临时工作目录（排障用）")
    run.add_argument("--json-out", default="", help="把完整结果 JSON 另存到文件")
    run.set_defaults(func=command_run)

    doctor = subparsers.add_parser(
        "doctor", parents=[common], help="检查 ffmpeg、配置与 API 密钥",
        description="检查运行环境；--ping 会请求 /models 验证密钥。",
    )
    doctor.add_argument("--ping", action="store_true",
                        help="请求网关验证 API 密钥")
    doctor.set_defaults(func=command_doctor)

    download = subparsers.add_parser(
        "download-draft", parents=[common], help="下载并安装剪映草稿",
        description="把服务端的智能混剪草稿下载到本机剪映草稿目录。",
    )
    download.add_argument("--draft-url", default="",
                          help="create_draft 返回的 draft_url")
    download.add_argument("--draft-id", default="",
                          help="也可以直接给 draft_id")
    download.add_argument("--title", default="智能混剪",
                          help="草稿文件夹名称前缀")
    download.set_defaults(func=command_download_draft)

    init = subparsers.add_parser(
        "init", parents=[common], help="写入默认配置",
        description="写入 ~/.livemix/config.json，随后填写 service.apiKey。",
    )
    init.add_argument("--force", action="store_true", help="覆盖已有配置")
    init.set_defaults(func=command_init)

    selftest = subparsers.add_parser(
        "selftest", help="纯逻辑自检（不联网、不依赖 ffmpeg）",
    )
    selftest.set_defaults(func=command_selftest)
    return parser


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if not getattr(args, "command", None):
        print(FRIENDLY_HELP)
        return 0
    try:
        return int(args.func(args))
    except KeyboardInterrupt:
        _emit({"ok": False, "error": "已取消生成"})
        return 130
    except Exception as error:
        import traceback
        traceback.print_exc(file=sys.stderr)
        _emit({"ok": False, "error": str(error)})
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
