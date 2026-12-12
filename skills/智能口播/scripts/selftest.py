"""纯逻辑自检：不联网、不依赖 ffmpeg 或 API 密钥。

运行：
    python3 scripts/koubo.py selftest
"""

from __future__ import annotations

import json
import os
import tempfile
import traceback
from typing import Any, Dict, List

import asr
import cover
import pipeline
import plan as plan_module
import sfx_catalog
import shots
import subtitles
import trim


def _test_trim_silence() -> str:
    speech = {
        "utterances": [
            {"text": "第一句", "startMs": 0, "endMs": 1000, "words": []},
            {"text": "第二句", "startMs": 2000, "endMs": 3000, "words": []},
        ]
    }
    keep, stats = trim.build_trim_keep_ranges(speech, [], 4000)
    assert [item["startMs"] for item in keep] == [0, 1800], keep
    assert [item["endMs"] for item in keep] == [1200, 3200], keep
    assert stats["silenceCount"] == 2, stats
    assert stats["removedMs"] == 1400, stats
    return "长静音按 200ms 余量裁剪，两端各保留自然换气"


def _test_trim_filler() -> str:
    speech = {
        "utterances": [{
            "text": "嗯你好世界",
            "startMs": 0,
            "endMs": 800,
            "words": [
                {"text": "嗯", "startMs": 0, "endMs": 200},
                {"text": "你好", "startMs": 200, "endMs": 500},
                {"text": "世界", "startMs": 500, "endMs": 800},
            ],
        }]
    }
    keep, stats = trim.build_trim_keep_ranges(
        speech, [{"startWord": 0, "endWord": 0, "reason": "语气词"}], 800
    )
    assert stats["fillerCount"] == 1, stats
    assert stats["removedMs"] == 200, stats
    assert keep and keep[0]["startMs"] == 200, keep
    return "语气词按词删除，不越过相邻词语音"


def _test_trim_filler_reject() -> str:
    words = [
        {"text": f"词{i}", "startMs": i * 250, "endMs": (i + 1) * 250}
        for i in range(4)
    ]
    speech = {
        "utterances": [{
            "text": "词0词1词2词3", "startMs": 0, "endMs": 1000, "words": words,
        }]
    }
    _, stats = trim.build_trim_keep_ranges(
        speech, [{"startWord": 0, "endWord": 3, "reason": "误判"}], 1000
    )
    assert stats["fillerCutsRejected"] is True, stats
    assert stats["fillerCount"] == 0, stats
    return "语气词删除量超过 25% 时整体放弃"


def _test_subtitle_split() -> str:
    speech = {
        "durationMs": 6000,
        "utterances": [{
            "text": "这是一段很长的口播内容，需要按标点和字数自动断句，保证每条字幕都不会太长。",
            "startMs": 0,
            "endMs": 6000,
            "words": [],
        }],
    }
    semantics = {
        "title": "测试标题",
        "segments": [{
            "startMs": 0, "endMs": 6000, "title": "测试",
            "summary": "", "type": "point", "keywords": [], "visualHint": "",
        }],
        "keywords": [],
        "emphasis": [],
    }
    result = subtitles.build_subtitles(
        speech, semantics, "keyword", {"width": 1080, "height": 1920}, True
    )
    assert result["cues"], result
    for cue in result["cues"]:
        assert len(cue["text"]) <= 17, cue
        assert cue["endMs"] > cue["startMs"], cue
    assert result["titleText"] == "测试标题", result
    return "字幕按标点/字数断句，时间线递增"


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
            "summary": "", "type": "point", "keywords": ["世界"], "visualHint": "",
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
    return "优先使用逐词时间线，并高亮语义关键词"


def _test_shots_plan() -> str:
    speech = {"durationMs": 60000}
    semantics = {
        "segments": [{
            "startMs": 0, "endMs": 60000, "title": "全片",
            "summary": "", "type": "point", "keywords": ["产品"],
            "visualHint": "",
        }],
        "keywords": ["产品"],
    }
    materials = [
        {"id": "m1", "name": "a", "kind": "image", "durationMs": 0,
         "role": "product", "tags": ["产品"], "quality": 80},
        {"id": "m2", "name": "b", "kind": "image", "durationMs": 0,
         "role": "scene", "tags": ["场景"], "quality": 70},
    ]
    result = shots.build_shot_plan(
        speech, semantics, materials, 12, "medium", [], True
    )
    assert len(result["shots"]) == 12, result
    previous_end = 0
    for shot in result["shots"]:
        assert shot["startMs"] >= 800, shot
        assert shot["endMs"] <= 59200, shot
        assert shot["endMs"] > shot["startMs"], shot
        assert shot["startMs"] >= previous_end, shot
        assert shot["transition"] == "叠化", shot
        previous_end = shot["endMs"]
    empty = shots.build_shot_plan(speech, semantics, [], 12, "medium", [], True)
    assert empty["shots"] == [], empty
    assert empty["targetCount"] == 0, empty
    return "B-Roll 自动补足 12 处、互不重叠且避开片头片尾；无素材时不规划"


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


def _test_cover_prompt_extract() -> str:
    content = (
        "## 主版本\n钩子文字：「测试」\n提示词2：\n1. 参考图继承：保持人物。\n"
        "2. 画幅与版式：文字在上方。\n\n## 备选B版\n另一版\n"
    )
    prompt = cover.extract_prompt2(content)
    assert prompt.startswith("1. 参考图继承"), prompt
    assert "备选" not in prompt, prompt
    fenced = "```markdown\n提示词2：\n1. 内容\n```"
    assert cover.extract_prompt2(fenced) == "1. 内容"
    return "封面只取主版本提示词 2，去掉备选与代码围栏"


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


def _test_materials() -> str:
    with tempfile.TemporaryDirectory() as directory:
        image_path = os.path.join(directory, "素材一.jpg")
        video_path = os.path.join(directory, "素材二.mp4")
        open(image_path, "wb").close()
        open(video_path, "wb").close()
        materials, skipped = pipeline.make_materials([image_path, video_path])
    assert not skipped, skipped
    assert len(materials) == 2
    assert materials[0]["id"].startswith("upload-"), materials
    assert materials[0]["kind"] == "图片", materials
    assert materials[1]["kind"] == "视频", materials
    return "素材结构、ID 与图片/视频类型与客户端一致"


def _test_analysis_cache_optional_materials() -> str:
    speech = {
        "text": "你好",
        "durationMs": 500,
        "utterances": [{"text": "你好", "startMs": 0, "endMs": 500}],
    }
    with tempfile.TemporaryDirectory() as directory:
        cache_path = os.path.join(directory, "analysis.json")
        with open(cache_path, "w", encoding="utf-8") as handle:
            json.dump({
                "version": 1,
                "speech": speech,
                "semantics": {"title": "标题", "segments": []},
                "materials": [],
            }, handle, ensure_ascii=False)
        cached = plan_module.load_analysis_cache(cache_path)
        assert cached is not None, cached
        assert cached["materials"] == [], cached
        with open(cache_path, "w", encoding="utf-8") as handle:
            json.dump({
                "version": 1,
                "speech": {},
                "semantics": {},
                "materials": [],
            }, handle, ensure_ascii=False)
        assert plan_module.load_analysis_cache(cache_path) is None
    return "分析缓存可以没有相关素材，但必须有 ASR 结果"


def _test_project_name() -> str:
    edit_plan = {
        "semantics": {"title": "一二三四五六七八九十一二三四五"},
        "sourceName": "",
        "sourcePath": "/tmp/a.mp4",
        "originalSourcePath": "",
    }
    name = pipeline.project_name(edit_plan)
    assert name.startswith("一二三四五六七八九十一二"), name
    assert name.endswith(" · 智能口播"), name
    file_name = pipeline.safe_file_name(edit_plan)
    assert " · " not in file_name and "/" not in file_name, file_name
    return "成片名取标题前 12 字，并生成安全的文件名"


def _test_plan_timeline() -> str:
    edit_plan = {
        "version": 1,
        "templateId": "clean",
        "createdAt": "2026-01-01T00:00:00",
        "canvas": {"width": 1080, "height": 1920, "ratio": "9:16", "fps": 30},
        "durationMs": 1000,
        "sourcePath": "/tmp/source.mp4",
        "originalSourcePath": "",
        "sourceName": "source.mp4",
        "sourceWidth": 1080,
        "sourceHeight": 1920,
        "sourceSizeBytes": 100,
        "outputBoth": False,
        "speech": {},
        "semantics": {},
        "materials": [],
        "shots": {"density": "medium", "targetCount": 1, "shots": [{
            "startMs": 100, "endMs": 500, "materialId": "m1",
            "materialKind": "image", "shotType": "detail",
            "transition": "叠化", "reason": "", "sourceInMs": 0,
            "preparedPath": "", "uploadedUrl": "https://x/a.jpg",
        }]},
        "subtitles": {
            "preset": "keyword", "titleFx": True, "titleText": "标题",
            "titleStartMs": 0, "titleEndMs": 500,
            "cues": [{"startMs": 100, "endMs": 500, "text": "字幕",
                      "keywords": ["字幕"], "emphasis": False, "animation": "渐显"}],
        },
        "audio": {
            "bgmEnabled": True, "sfxEnabled": True,
            "bgm": {"kind": "bgm", "name": "BGM", "url": "https://x/b.mp3",
                    "startMs": 0, "endMs": 1000, "durationMs": 1000,
                    "volume": 0.12, "loop": True},
            "sfx": [{"kind": "sfx", "name": "嘭", "url": "https://x/c.mp3",
                     "startMs": 100, "endMs": 900, "durationMs": 800,
                     "volume": 0.1, "loop": False}],
        },
        "cover": {"prompt": "p", "localPath": "", "uploadedUrl": "https://x/d.jpg",
                  "startMs": 0, "endMs": 10},
    }
    timeline = plan_module.timeline_json(edit_plan)
    tracks = [item["track"] for item in timeline["video"]]
    assert tracks == ["V1", "V3", "V4"], tracks
    audio_tracks = [item["track"] for item in timeline["audio"]]
    assert audio_tracks == ["A1", "A2"], audio_tracks
    text_tracks = [item["track"] for item in timeline["text"]]
    assert text_tracks == ["T1", "T2"], text_tracks
    payload = plan_module.edit_plan_json(edit_plan)
    assert payload["kind"] == "livemix.oral.edit_plan", payload
    assert payload["source"]["path"] == "/tmp/source.mp4", payload
    return "Edit Plan / Timeline 轨道结构与客户端一致"


TESTS: List[tuple] = [
    ("剪气口 · 长静音", _test_trim_silence),
    ("剪气口 · 语气词", _test_trim_filler),
    ("剪气口 · 误删保护", _test_trim_filler_reject),
    ("字幕 · 断句", _test_subtitle_split),
    ("字幕 · 词级对齐", _test_subtitle_word_timing),
    ("镜头 · 本地补齐", _test_shots_plan),
    ("ASR · 解析", _test_asr_parse),
    ("封面 · 提示词 2", _test_cover_prompt_extract),
    ("音效 · 目录匹配", _test_sfx_resolve),
    ("素材 · 结构", _test_materials),
    ("缓存 · 无素材", _test_analysis_cache_optional_materials),
    ("结果 · 命名", _test_project_name),
    ("计划 · 轨道", _test_plan_timeline),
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
