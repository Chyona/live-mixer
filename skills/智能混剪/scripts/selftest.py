"""纯逻辑自检：不联网、不依赖 ffmpeg 或 API 密钥。

运行：
    python3 scripts/mixcut.py selftest
"""

from __future__ import annotations

import os
import tempfile
import traceback
from typing import Any, Dict, List

import asr
import pipeline
import plan as plan_module
import sfx_catalog
import shots
import studio
import subtitles
import tts


def _test_script_title() -> str:
    script = studio.generate_script_from_prompt("夏天通勤防晒", "planting", 0)
    lines = studio.script_lines(script)
    assert lines[0] == "夏天通勤防晒？", lines
    assert "油皮通勤" in script, script
    assert len(lines) == 6, lines
    assert studio.script_source("夏天通勤防晒") == "title_template"
    review = studio.generate_script_from_prompt("夏天通勤防晒", "review", 0)
    assert review.startswith("今天实测：夏天通勤防晒。"), review
    return "标题按所选风格模板扩写，版本切换与客户端一致"


def _test_script_original_copy() -> str:
    copy = "第一句话。第二句话。第三句话。第四句话。第五句话。"
    script = studio.generate_script_from_prompt(copy, "planting", 0)
    lines = studio.script_lines(script)
    assert lines[0] == "第一句话。", lines
    assert lines[-1] in studio.PROMPT_CTAS["planting"], lines
    assert studio.script_source(copy) == "original_copy"
    many = "。".join(f"第{index}句" for index in range(1, 12)) + "。"
    short = studio.generate_script_from_prompt(many, "story", 0)
    assert len(studio.script_lines(short)) == 9, studio.script_lines(short)
    assert studio.script_source("") == "default"
    return "完整原文最多保留 8 句并追加 CTA，空提示词回退示例文案"


def _test_script_stats() -> str:
    stats = studio.script_stats("你好世界")
    assert stats["chars"] == 4, stats
    assert stats["seconds"] == 6, stats
    assert stats["durationLabel"] == "00:06", stats
    assert stats["lines"] == ["你好世界"], stats
    return "文案字数、句数与预估时长统计正确"


def _test_voices() -> str:
    voices = studio.voices()
    assert len(voices) == 40, len(voices)
    assert voices[0]["id"] == studio.DEFAULT_VOICE_ID, voices[0]
    assert all(voice["id"].endswith("_uranus_bigtts") for voice in voices)
    recommended = studio.voices(recommended_only=True)
    assert 6 == len(recommended), recommended
    assert studio.get_voice("不存在")["id"] == studio.DEFAULT_VOICE_ID
    assert studio.get_voice(studio.DEFAULT_VOICE_ID)["name"] == "Vivi"
    return "40 个豆包音色、默认 Vivi 与推荐列表与客户端一致"


def _test_scene_ranges() -> str:
    ranges = pipeline_media_normalize(
        [500, 3000, 3100, 8000], 10000, 8
    )
    assert ranges == [(0, 3000), (3000, 8000), (8000, 10000)], ranges
    capped = pipeline_media_normalize([3000, 8000], 10000, 2)
    assert capped == [(0, 3000), (3000, 10000)], capped
    return "场景切换点整理、过短合并与镜头数上限正确"


def pipeline_media_normalize(cuts: List[int], duration_ms: int,
                             max_clips: int) -> List[tuple]:
    import media
    return media.normalize_scene_ranges(cuts, duration_ms, max_clips)


def _test_subtitle_word_timing() -> str:
    speech = {
        "durationMs": 400,
        "utterances": [{
            "text": "你好世界",
            "startMs": 0,
            "endMs": 400,
            "words": [
                {"text": "你", "startMs": 0, "endMs": 100},
                {"text": "好", "startMs": 100, "endMs": 200},
                {"text": "世", "startMs": 200, "endMs": 300},
                {"text": "界", "startMs": 300, "endMs": 400},
            ],
        }],
    }
    semantics = {
        "title": "标题",
        "segments": [{
            "startMs": 0, "endMs": 400, "title": "标题",
            "summary": "", "type": "point", "keywords": ["世界"],
            "visualHint": "",
        }],
        "keywords": ["世界"],
        "emphasis": [],
    }
    result = subtitles.build_subtitles(
        speech, semantics, "keyword", {"width": 1080, "height": 1920}, True
    )
    assert len(result["cues"]) == 1, result
    cue = result["cues"][0]
    assert cue["startMs"] == 0 and cue["endMs"] == 400, cue
    assert "世界" in cue["keywords"], cue
    assert result["titleText"] == "标题", result
    return "字幕优先使用逐词时间线，并高亮语义关键词"


def _test_main_shot_coverage() -> str:
    speech = {"durationMs": 6000}
    semantics = {
        "segments": [{
            "startMs": 0, "endMs": 6000, "title": "全片",
            "summary": "", "type": "point", "keywords": ["产品"],
            "visualHint": "",
        }],
        "keywords": ["产品"],
    }
    library = [
        {"id": "a", "kind": "image", "clips": [
            {"id": "a-c0", "assetId": "a", "assetName": "a.jpg",
             "kind": "image", "durationMs": 3600, "sourceInMs": 0,
             "sourceOutMs": 0, "quality": 80, "tags": ["产品"],
             "bestFor": [], "role": "product"},
        ]},
        {"id": "b", "kind": "video", "clips": [
            {"id": "b-c0", "assetId": "b", "assetName": "b.mp4",
             "kind": "video", "durationMs": 10000, "sourceInMs": 0,
             "sourceOutMs": 10000, "quality": 70, "tags": ["场景"],
             "bestFor": [], "role": "scene"},
        ]},
    ]
    result = shots.normalize_main_shots([], library, speech, semantics, True)
    assert result, result
    cursor = 0
    for shot in result:
        assert shot["startMs"] <= cursor + 1, (cursor, shot)
        assert shot["endMs"] > shot["startMs"], shot
        assert shot["endMs"] - shot["startMs"] <= 6200, shot
        assert shot["clipId"] in ("a-c0", "b-c0"), shot
        assert shot["transition"] in ("叠化", "闪白", "推近", ""), shot
        cursor = max(cursor, shot["endMs"])
    assert cursor == 6000, (cursor, result)
    assert shots.target_main_shot_count(6000) == 4, shots.target_main_shot_count(6000)
    assert shots.target_main_shot_count(32000) == 10
    return "主镜头从 0 连续覆盖到片尾，数量目标与镜头时长正确"


def _test_overlay_validation() -> str:
    speech = {"durationMs": 20000}
    main_shots = [{
        "startMs": 0, "endMs": 20000, "clipId": "a-c0",
        "transition": "", "sourceInMs": 0,
    }]
    semantics = {
        "segments": [
            {"startMs": 0, "endMs": 7000, "title": "钩子", "summary": "",
             "type": "hook", "keywords": [], "visualHint": ""},
            {"startMs": 7000, "endMs": 14000, "title": "观点", "summary": "",
             "type": "point", "keywords": [], "visualHint": ""},
            {"startMs": 14000, "endMs": 20000, "title": "行动", "summary": "",
             "type": "cta", "keywords": [], "visualHint": ""},
        ],
        "keywords": [],
    }
    library = [
        {"id": "a", "kind": "image", "clips": [
            {"id": "a-c0", "assetId": "a", "assetName": "a.jpg",
             "kind": "image", "durationMs": 3600, "sourceInMs": 0,
             "sourceOutMs": 0, "quality": 95, "tags": [],
             "bestFor": [], "role": "other"},
        ]},
        {"id": "b", "kind": "image", "clips": [
            {"id": "b-c0", "assetId": "b", "assetName": "b.jpg",
             "kind": "image", "durationMs": 3600, "sourceInMs": 0,
             "sourceOutMs": 0, "quality": 80, "tags": [],
             "bestFor": [], "role": "other"},
        ]},
        {"id": "c", "kind": "video", "clips": [
            {"id": "c-c0", "assetId": "c", "assetName": "c.mp4",
             "kind": "video", "durationMs": 8000, "sourceInMs": 0,
             "sourceOutMs": 8000, "quality": 75, "tags": [],
             "bestFor": [], "role": "other"},
        ]},
    ]
    result = shots.normalize_overlays(
        [], main_shots, library, speech, semantics
    )
    assert 1 <= len(result) <= 4, result
    for overlay in result:
        duration = overlay["endMs"] - overlay["startMs"]
        assert 2200 <= duration <= 6000, overlay
        assert overlay["clipId"] in ("b-c0", "c-c0"), overlay
        assert overlay["position"] in (
            "top_right", "bottom_right", "top_left", "bottom_left"
        ), overlay
    ordered = sorted(result, key=lambda item: item["startMs"])
    for index in range(1, len(ordered)):
        assert ordered[index]["startMs"] >= ordered[index - 1]["endMs"], ordered
    return "画中画自动补点、时间窗校验且不与主镜头同素材"


def _test_asr_parse() -> str:
    payload = {
        "language": "zh",
        "text": "你好世界",
        "duration": 1.0,
        "speakers": ["S1"],
        "segments": [{
            "text": "你好世界",
            "start": 0.0,
            "end": 1.0,
            "speaker": "S1",
            "confidence": 0.9,
            "words": [
                {"word": "你好", "start": 0.0, "end": 0.5},
                {"word": "世界", "start": 0.5, "end": 1.0},
            ],
        }],
    }
    speech = asr.parse_transcript(payload)
    assert speech["durationMs"] == 1000, speech
    assert speech["charCount"] == 4, speech
    assert speech["speakers"] == ["说话人 1"], speech
    utterance = speech["utterances"][0]
    assert utterance["speaker"] == "说话人 1", utterance
    assert utterance["words"][1]["startMs"] == 500, utterance
    return "ASR 秒转毫秒、说话人名与逐词时间线解析正确"


def _test_materials() -> str:
    with tempfile.TemporaryDirectory() as directory:
        image_path = os.path.join(directory, "素材一.jpg")
        video_path = os.path.join(directory, "素材二.mp4")
        open(image_path, "wb").close()
        open(video_path, "wb").close()
        materials, skipped = pipeline.make_materials([image_path, video_path])
    assert not skipped, skipped
    assert len(materials) == 2, materials
    assert materials[0]["kind"] == "image", materials[0]
    assert materials[1]["kind"] == "video", materials[1]
    assert materials[0]["id"].startswith("mat-"), materials[0]
    assert materials[0]["filePath"] == os.path.abspath(image_path), materials[0]
    return "素材结构、ID 与图片/视频类型与客户端一致"


def _test_plan_timeline() -> str:
    plan = {
        "createdAt": "2026-01-01T00:00:00",
        "canvas": {"width": 1080, "height": 1920, "ratio": "9:16", "fps": 30},
        "durationMs": 1000,
        "style": "review",
        "script": "文案",
        "scriptPrompt": "标题",
        "voiceId": studio.DEFAULT_VOICE_ID,
        "ttsPath": "/tmp/a.mp3",
        "speech": {"durationMs": 1000, "utterances": []},
        "semantics": {"title": "标题", "segments": [], "emphasis": []},
        "library": [{
            "id": "a", "name": "a", "path": "/tmp/a.jpg", "kind": "image",
            "width": 1080, "height": 1920, "durationMs": 0,
            "sizeBytes": 100, "tags": [], "scenes": [],
            "clips": [{
                "id": "a-c0", "assetId": "a", "assetName": "a",
                "path": "/tmp/a.jpg", "kind": "image", "sourceInMs": 0,
                "sourceOutMs": 0, "durationMs": 3600, "width": 1080,
                "height": 1920, "description": "", "role": "other",
                "tags": [], "bestFor": [], "quality": 60,
                "emotion": "neutral", "keyframePath": "/tmp/a.jpg",
                "visual": {},
            }],
        }],
        "shots": [{
            "startMs": 0, "endMs": 1000, "clipId": "a-c0",
            "transition": "叠化", "transitionMs": 400, "sourceInMs": 0,
            "reason": "", "position": "top_right",
        }],
        "overlays": [],
        "subtitles": {
            "preset": "big", "titleFx": True, "titleText": "标题",
            "titleStartMs": 0, "titleEndMs": 500,
            "cues": [{
                "startMs": 0, "endMs": 1000, "text": "字幕",
                "keywords": [], "emphasis": False, "animation": "弹近",
            }],
        },
        "audio": {
            "bgmEnabled": True, "sfxEnabled": True,
            "bgm": {"kind": "bgm", "name": "BGM", "url": "https://x/b.mp3",
                    "startMs": 0, "endMs": 1000, "durationMs": 1000,
                    "volume": 0.12, "loop": True},
            "sfx": [],
        },
        "effects": [],
        "filters": [],
    }
    timeline = plan_module.timeline_json(plan)
    names = [track["name"] for track in timeline["tracks"]]
    assert names == ["主画面", "画中画", "字幕", "音频"], names
    payload = plan_module.edit_plan_json(plan)
    assert payload["style"] == 1, payload
    assert payload["materials"][0]["clips"][0]["id"] == "a-c0", payload
    assert payload["shots"][0]["startMs"] == 0, payload
    return "Edit Plan / Timeline 轨道结构与客户端一致"


def _test_output_name() -> str:
    plan = {
        "style": "planting",
        "semantics": {"title": "一二三四五六七八九十一二三四五"},
    }
    name = pipeline.safe_output_base_name(plan)
    assert name.startswith("一二三四五六七八九十一二"), name
    assert "_" in name, name
    empty = pipeline.safe_output_base_name(
        {"style": "story", "semantics": {"title": ""}}
    )
    assert empty.startswith("通勤好物_"), empty
    return "成片名取标题前 32 字并追加时间戳，空标题回退风格名"


def _test_tts_split() -> str:
    text = "第一句。" * 80 + "最后一句。"
    chunks = tts.split_tts_text(text, 600)
    assert chunks, chunks
    assert all(len(chunk) <= 600 for chunk in chunks), [len(chunk) for chunk in chunks]
    assert chunks[0].startswith("第一句"), chunks[0]
    assert chunks[-1].endswith("最后一句。"), chunks[-1]
    assert "".join(chunks) == text, "拼接后应还原原文"
    return "长文案按句切成不超过 600 字的片段"


def _test_sfx_resolve() -> str:
    resolved = sfx_catalog.resolve_sfx([
        {"resourceId": "2123770103022489600", "name": "字幕音效-嘭",
         "url": "https://example.com/a.mp3", "durationMs": 800},
        {"resourceId": "unknown", "name": "x", "url": "", "durationMs": 0},
    ])
    assert len(resolved) == 1, resolved
    assert resolved[0]["name"] == "字幕音效-嘭", resolved
    assert resolved[0]["usageHint"], resolved
    return "音效目录按 resourceId 匹配并保留使用场景提示"


TESTS: List[tuple] = [
    ("文案 · 标题模板", _test_script_title),
    ("文案 · 原文直用", _test_script_original_copy),
    ("文案 · 统计", _test_script_stats),
    ("音色 · 音色库", _test_voices),
    ("素材 · 场景区间", _test_scene_ranges),
    ("字幕 · 词级对齐", _test_subtitle_word_timing),
    ("镜头 · 主画面覆盖", _test_main_shot_coverage),
    ("镜头 · 画中画校验", _test_overlay_validation),
    ("ASR · 解析", _test_asr_parse),
    ("素材 · 结构", _test_materials),
    ("计划 · 轨道", _test_plan_timeline),
    ("结果 · 命名", _test_output_name),
    ("配音 · 分段", _test_tts_split),
    ("音效 · 目录匹配", _test_sfx_resolve),
]


def run() -> Dict[str, Any]:
    results: List[Dict[str, Any]] = []
    failures: List[Dict[str, str]] = []
    for name, func in TESTS:
        try:
            detail = func()
            results.append({"name": name, "ok": True, "detail": detail})
        except Exception as error:
            results.append({
                "name": name,
                "ok": False,
                "error": f"{error}",
                "traceback": traceback.format_exc(limit=2),
            })
            failures.append({"name": name, "error": str(error)})
    return {"results": results, "failures": failures}
