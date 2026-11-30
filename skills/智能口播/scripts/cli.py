"""智能口播技能命令行：run / doctor / download-draft / init / selftest。"""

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
import probe
import selftest as selftest_module
from config import OralConfig
from pipeline import OralOptions
from version import __version__

SUPPORTED_IMAGE_SUFFIXES = {"png", "jpg", "jpeg", "webp", "gif", "bmp"}
SUPPORTED_VIDEO_SUFFIXES = {"mp4", "mov", "m4v", "mkv", "avi", "webm"}


def _emit(payload: Dict[str, Any]) -> None:
    print(json.dumps(payload, ensure_ascii=False, indent=2))


def _progress(args: argparse.Namespace):
    def report(message: str) -> None:
        if not getattr(args, "quiet", False):
            print(message, file=sys.stderr, flush=True)
    return report


def _load_config(args: argparse.Namespace) -> OralConfig:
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
    for path in raw_paths:
        absolute = os.path.abspath(os.path.expanduser(path))
        if os.path.isdir(absolute):
            names = sorted(os.listdir(absolute))
            for name in names:
                candidate = os.path.join(absolute, name)
                if not os.path.isfile(candidate):
                    continue
                suffix = os.path.splitext(name)[1].lstrip(".").lower()
                if suffix in SUPPORTED_IMAGE_SUFFIXES or suffix in SUPPORTED_VIDEO_SUFFIXES:
                    expanded.append(candidate)
            continue
        expanded.append(absolute)
    return expanded


FRIENDLY_HELP = """\
智能口播 · 一键口播包装
============================================================
把一段真人口播视频 + 相关素材，自动变成带字幕、B-roll、封面、
BGM 与音效的竖屏成片。成片与剪映草稿的生成规则逐参数对齐
LiveMix 客户端，所有包装参数默认使用客户端默认值。

开始前只需要准备两样东西：
  1. 口播视频：真人出镜、声音清晰的一段视频
     （MP4 / MOV / M4V / MKV / AVI / WEBM）。
  2. 相关素材：至少 1 个、最多 24 个图片或视频
     （PNG / JPG / JPEG / WEBP / GIF / BMP / MP4 / MOV / M4V / MKV / AVI / WEBM）。
     可以逐个给出，也可以直接给一个素材目录。

还需要一个 API 密钥（只用于 ASR / 大模型 / 剪映小助手）：
  export LIVEMIX_API_KEY="你的密钥"
  或编辑 ~/.livemix/config.json 的 service.apiKey。

提供了口播视频和相关素材之后，才会开始剪辑：
  python3 scripts/koubo.py run --video ./口播.mp4 --materials ./素材1.jpg ./素材2.mp4

素材放在一个目录里：
  python3 scripts/koubo.py run --video ./口播.mp4 --materials ./素材目录

开始前检查环境与密钥：
  python3 scripts/koubo.py doctor --ping

默认参数（与 LiveMix 客户端一致）：
  9:16 竖屏 · 智能关键词字幕 · B-roll 适中（12 处）· 动态转场
  片头标题花字 · BGM 开启 · 音效开启 · 剪气口开启 · 降噪关闭
  只输出 MP4 成片，剪映草稿保留在服务端，可稍后用 download-draft 取回。

其它命令：
  download-draft  下载并安装本机剪映草稿
  init            写入默认配置文件
  selftest        纯逻辑自检（不联网）
"""


def _missing_inputs_message(video: str, materials: List[str]) -> str:
    lines: List[str] = ["还没有开始剪辑："]
    if not video:
        lines.append("  ✗ 缺少口播视频（--video 或 -v）。")
    else:
        lines.append(f"  ✓ 口播视频：{video}")
    if not materials:
        lines.append("  ✗ 缺少相关素材（--materials 或 -m，至少 1 个图片/视频）。")
    else:
        lines.append(f"  ✓ 相关素材：{len(materials)} 个")
    lines.append("")
    lines.append("请把口播视频和相关素材准备好后，再运行：")
    lines.append(
        "  python3 scripts/koubo.py run --video ./口播.mp4 "
        "--materials ./素材1.jpg ./素材2.mp4"
    )
    lines.append("")
    lines.append(FRIENDLY_HELP)
    return "\n".join(lines)


def command_run(args: argparse.Namespace) -> int:
    video = os.path.abspath(os.path.expanduser(args.video)) if args.video else ""
    raw_materials = _flatten(args.materials) + _flatten(args.material)
    materials_paths = _expand_material_paths(raw_materials)
    if not video or not materials_paths:
        print(_missing_inputs_message(video, materials_paths), file=sys.stderr)
        _emit({
            "ok": False,
            "error": "缺少口播视频或相关素材，未开始剪辑。",
            "missing": {
                "video": not bool(video),
                "materials": not bool(materials_paths),
            },
            "hint": "准备口播视频与至少 1 个相关素材后重新运行 run。",
        })
        return 2

    if os.path.splitext(video)[1].lstrip(".").lower() not in SUPPORTED_VIDEO_SUFFIXES:
        message = "口播视频格式不支持：仅支持 MP4 / MOV / M4V / MKV / AVI / WEBM。"
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2
    if not os.path.isfile(video):
        message = f"口播视频不存在：{video}"
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2

    cfg = _load_config(args)
    if not cfg.api_key:
        message = (
            "尚未配置 API 密钥。请设置 LIVEMIX_API_KEY，或在 "
            "~/.livemix/config.json 的 service.apiKey 中填写。"
        )
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2

    # 付费接口调用前先做本地预检：ffmpeg、视频流、时长、音轨。
    if not locator.ffmpeg_path(cfg.ffmpeg_path) or not locator.ffprobe_path(cfg.ffmpeg_path):
        message = (
            "未找到 ffmpeg / ffprobe。请安装后加入 PATH，或设置 "
            "LIVEMIX_FFMPEG_DIR / 配置文件的 recording.ffmpegPath。"
        )
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2
    video_size = probe.video_size(video, ffmpeg_configured=cfg.ffmpeg_path)
    duration_ms = probe.media_duration_ms(video, ffmpeg_configured=cfg.ffmpeg_path)
    if not video_size or not duration_ms or duration_ms <= 0:
        message = "无法读取口播视频：请确认文件是有效的视频，且包含视频流。"
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2
    if not probe.audio_stream_info(video, ffmpeg_configured=cfg.ffmpeg_path):
        message = "口播视频没有可识别的音轨，无法进行语音识别。"
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2
    if os.path.getsize(video) > 500 * 1024 * 1024:
        message = "口播视频超过 500MB，请压缩或缩短到 10 分钟以内后再试。"
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2

    materials, skipped = pipeline.make_materials(
        materials_paths, ffmpeg_configured=cfg.ffmpeg_path
    )
    if not materials:
        message = "提供的素材都不可用：仅支持 PNG/JPG/JPEG/WEBP/GIF/BMP 与常见视频格式。"
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2
    for path in skipped:
        print(f"[提示] 已跳过不支持的素材：{path}", file=sys.stderr, flush=True)

    # 素材可读性预检：避免先花 ASR/大模型费用，最后才发现素材全部不可用。
    readable: List[Dict[str, Any]] = []
    for material in materials:
        file_path = material["filePath"]
        if material["kind"] == "视频":
            ok = bool(
                probe.video_size(file_path, ffmpeg_configured=cfg.ffmpeg_path)
                and probe.media_duration_ms(
                    file_path, ffmpeg_configured=cfg.ffmpeg_path
                )
            )
        else:
            ok = bool(probe.image_size(file_path, ffmpeg_configured=cfg.ffmpeg_path))
        if ok:
            readable.append(material)
        else:
            print(
                f"[提示] 素材无法读取，已跳过：{file_path}",
                file=sys.stderr,
                flush=True,
            )
    materials = readable
    if not materials:
        message = "提供的素材都无法读取，请检查文件是否完整、编码是否受支持。"
        print(message, file=sys.stderr)
        _emit({"ok": False, "error": message})
        return 2

    report = _progress(args)
    report("============================================================")
    report("开始智能口播剪辑")
    report(f"  口播视频：{video}")
    report(f"  相关素材：{len(materials)} 个（最多 24 个）")
    report(
        "  包装参数：9:16 · 智能关键词字幕 · B-roll 适中 · "
        "转场/标题/BGM/音效/剪气口开启 · 降噪关闭"
        if (
            args.ratio == "9:16"
            and args.subtitle_style == "keyword"
            and args.density == "medium"
            and args.transitions
            and args.title_fx
            and args.bgm
            and args.sfx
            and args.breath_cut
            and not args.denoise
        )
        else f"  包装参数：{args.ratio} · {args.subtitle_style} 字幕 · "
             f"B-roll {args.density} · "
             f"转场 {'开' if args.transitions else '关'} · "
             f"标题 {'开' if args.title_fx else '关'} · "
             f"BGM {'开' if args.bgm else '关'} · "
             f"音效 {'开' if args.sfx else '关'} · "
             f"剪气口 {'开' if args.breath_cut else '关'} · "
             f"降噪 {'开' if args.denoise else '关'}"
    )
    report("============================================================")

    options = OralOptions.from_config(
        cfg,
        video,
        os.path.basename(video),
        materials,
        ratio=args.ratio,
        density=args.density,
        subtitle_style=args.subtitle_style,
        transitions=args.transitions,
        title_fx=args.title_fx,
        bgm=args.bgm,
        sfx=args.sfx,
        breath_cut=args.breath_cut,
        breath_cut_instruction=args.breath_cut_instruction or "",
        denoise=args.denoise,
        denoise_level=args.denoise_level,
        output_both=args.output_both,
        keep_work=args.keep_work,
    )
    runner = pipeline.OralPipeline(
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
                file=sys.stderr,
                flush=True,
            )
    _emit(result)
    return 0


def command_doctor(args: argparse.Namespace) -> int:
    cfg = _load_config(args)
    ffmpeg = locator.ffmpeg_path(cfg.ffmpeg_path)
    ffprobe = locator.ffprobe_path(cfg.ffmpeg_path)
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
            "ratio": "9:16",
            "subtitleStyle": "keyword",
            "density": "medium",
            "brollCount": 12,
            "transitions": True,
            "titleFx": True,
            "bgm": True,
            "sfx": True,
            "breathCut": True,
            "denoise": False,
            "denoiseLevel": "strong",
            "outputBoth": False,
        },
        "models": {
            "llm": "deepseek-flash",
            "asr": "volc.bigasr.auc_turbo",
            "asrFallbacks": ["volc.seedasr.auc", "qwen3-asr-flash"],
            "cover": "gemini-3.1-flash-lite-image",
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
    title = (args.title or "").strip() or "口播成片"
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
    parser.add_argument("--config", default="", help="配置文件路径（默认 ~/.livemix/config.json）")
    parser.add_argument("--api-url", default="", help="网关地址（默认 https://api.jcaigc.cn/v1）")
    parser.add_argument("--api-key", default="", help="API 密钥（也可用 LIVEMIX_API_KEY）")
    parser.add_argument("--output-dir", default="", help="成片输出目录")
    parser.add_argument("--draft-dir", default="", help="剪映草稿根目录")
    parser.add_argument("--cache-dir", default="", help="智能口播缓存目录")
    parser.add_argument("--quiet", action="store_true", help="不输出过程日志")
    return parser


def build_parser() -> argparse.ArgumentParser:
    common = _common_parser()
    parser = argparse.ArgumentParser(
        prog="koubo.py",
        description="智能口播：口播视频 + 相关素材 → 字幕 / B-roll / 封面 / BGM / 音效成片",
        epilog="不带参数运行会显示素材准备提示；只有提供口播视频和相关素材后才会开始剪辑。",
    )
    parser.add_argument("--version", action="version", version=f"%(prog)s {__version__}")
    subparsers = parser.add_subparsers(dest="command")

    run = subparsers.add_parser(
        "run", parents=[common],
        help="一键智能口播包装（口播视频 + 相关素材）",
        description=(
            "输入口播视频与相关素材，其余参数全部使用 LiveMix 客户端默认值。"
        ),
    )
    run.add_argument("--video", "-v", default="", help="口播视频路径（MP4 / MOV 等）")
    run.add_argument(
        "--materials", "-m", nargs="+", action="append", default=None,
        metavar="PATH", help="相关素材路径或素材目录，可一次给多个；最多 24 个",
    )
    run.add_argument(
        "--material", nargs="+", action="append", default=None,
        metavar="PATH", help="追加素材（与 --materials 等价）",
    )
    run.add_argument("--ratio", choices=["9:16", "16:9"], default="9:16",
                     help="画布比例（默认 9:16）")
    run.add_argument("--density", choices=["low", "medium", "high"],
                     default="medium", help="B-roll 密度（默认 medium=12 处）")
    run.add_argument("--subtitle-style", choices=["keyword", "big", "minimal"],
                     default="keyword", help="字幕样式（默认 keyword 智能关键词）")
    run.add_argument("--no-transitions", dest="transitions", action="store_false",
                     default=True, help="关闭动态转场")
    run.add_argument("--no-title-fx", dest="title_fx", action="store_false",
                     default=True, help="关闭片头标题花字")
    run.add_argument("--no-bgm", dest="bgm", action="store_false",
                     default=True, help="关闭背景音乐")
    run.add_argument("--no-sfx", dest="sfx", action="store_false",
                     default=True, help="关闭音效")
    run.add_argument("--no-breath-cut", dest="breath_cut", action="store_false",
                     default=True, help="关闭剪气口（默认开启）")
    run.add_argument("--breath-cut-instruction", default="",
                     help="剪气口的额外删除指令（选填，最多 200 字）")
    run.add_argument("--denoise", action="store_true", default=False,
                     help="开启人声降噪（默认关闭；纯 Python DSP，长视频较慢）")
    run.add_argument("--denoise-level", choices=["light", "standard", "strong"],
                     default="strong", help="降噪强度（默认 strong 强力）")
    run.add_argument("--both", dest="output_both", action="store_true",
                     default=False, help="同时下载剪映草稿到本机")
    run.add_argument("--keep-work", action="store_true", default=False,
                     help="保留临时工作目录（排障用）")
    run.add_argument("--json-out", default="", help="把完整结果 JSON 另存到文件")
    run.set_defaults(func=command_run)

    doctor = subparsers.add_parser(
        "doctor", parents=[common], help="检查 ffmpeg、配置与 API 密钥",
        description="检查运行环境；--ping 会请求 /models 验证密钥。",
    )
    doctor.add_argument("--ping", action="store_true", help="请求网关验证 API 密钥")
    doctor.set_defaults(func=command_doctor)

    download = subparsers.add_parser(
        "download-draft", parents=[common], help="下载并安装剪映草稿",
        description="把服务端的智能口播草稿下载到本机剪映草稿目录。",
    )
    download.add_argument("--draft-url", default="", help="create_draft 返回的 draft_url")
    download.add_argument("--draft-id", default="", help="也可以直接给 draft_id")
    download.add_argument("--title", default="口播成片", help="草稿文件夹名称前缀")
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
