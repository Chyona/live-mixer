"""智能混剪大模型客户端（OpenAI 兼容 /chat/completions）。

对应 LiveMix/src/mixcut/MixcutLlmClient.cpp，模型固定 deepseek-flash：
1. 素材理解：镜头关键帧 + 本地视觉特征 → 描述、标签、用途、质量、情绪；
2. 语音语义：内容分段、关键词、情绪、叙事结构、重点句与发布文案；
3. 镜头规划：按语义段与素材标签规划主画面顺序、时长与画中画布局；
4. 音效选点：稀疏挑选值得加音效的字幕。
所有调用都要求模型只输出 JSON，解析失败会自动用更严格的提示重试一次。
"""

from __future__ import annotations

import json
import time
from typing import Any, Callable, Dict, List, Optional, Sequence, Tuple

import media
import util
from http_client import HttpResponse, post_json

LLM_MODEL = "deepseek-flash"
CHAT_TIMEOUT_SECONDS = 5 * 60
MAX_VISION_IMAGES = 12
StatusCallback = Optional[Callable[[str], None]]

_ROLES = {"product", "scene", "detail", "person", "text", "other"}
_SEGMENT_TYPES = {
    "hook", "pain", "point", "example", "evidence", "conclusion", "cta", "other",
}
_EMOTIONS = {
    "neutral", "happy", "excited", "calm", "serious", "warm", "surprised",
}
_NARRATIVE_ROLES = {"hook", "setup", "conflict", "turn", "payoff", "cta", "other"}
_PIP_POSITIONS = {"top_left", "top_right", "bottom_left", "bottom_right"}


class LlmError(RuntimeError):
    pass


def model_name() -> str:
    return LLM_MODEL


def _chat_url(base_url: str) -> str:
    base = (base_url or "").strip().rstrip("/")
    if not base:
        raise LlmError("API 地址无效。")
    return base + "/chat/completions"


def _content_text(value: Any) -> str:
    if isinstance(value, str):
        return value
    if isinstance(value, list):
        text = ""
        for part in value:
            if isinstance(part, dict):
                if part.get("type") == "text":
                    text += str(part.get("text", ""))
                elif "text" in part:
                    text += str(part.get("text", ""))
        return text
    return ""


def _strip_markdown_fence(content: str) -> str:
    content = content.strip()
    if not content.startswith("```"):
        return content
    content = content[3:]
    if content.lower().startswith("json"):
        content = content[4:]
    end = content.rfind("```")
    if end >= 0:
        content = content[:end]
    return content.strip()


def _extract_balanced_object(text: str) -> str:
    start = text.find("{")
    if start < 0:
        return ""
    depth = 0
    in_string = False
    escape = False
    for index in range(start, len(text)):
        ch = text[index]
        if in_string:
            if escape:
                escape = False
            elif ch == "\\":
                escape = True
            elif ch == '"':
                in_string = False
            continue
        if ch == '"':
            in_string = True
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return text[start:index + 1]
    return ""


def _request_error_message(response: HttpResponse) -> str:
    payload = response.json if isinstance(response.json, dict) else {}
    error = payload.get("error")
    if isinstance(error, dict):
        message = str(error.get("message", "")).strip()
        if message:
            return message
    message = str(payload.get("message", "")).strip()
    if message:
        return message
    if response.error:
        return response.error
    return f"HTTP {response.status}"


def _post_chat(base_url: str, api_key: str, messages: List[Dict[str, Any]],
               temperature: float, on_status: StatusCallback = None) -> str:
    if not (api_key or "").strip():
        raise LlmError("大模型需要 API 密钥，请先在设置中填写。")
    url = _chat_url(base_url)
    payload = {
        "model": LLM_MODEL,
        "messages": messages,
        "temperature": temperature,
        "stream": False,
    }
    last_error = ""
    for attempt in range(3):
        if attempt > 0 and on_status:
            on_status(f"大模型连接波动，正在重试（{attempt}/2）…")
        response = post_json(
            url, payload, authorization=f"Bearer {api_key}",
            timeout=CHAT_TIMEOUT_SECONDS,
        )
        payload_json = response.json if isinstance(response.json, dict) else {}
        if response.is_http_ok and "error" not in payload_json:
            choices = payload_json.get("choices")
            if isinstance(choices, list) and choices:
                message = (choices[0] or {}).get("message") or {}
                text = _content_text(message.get("content"))
                if text.strip():
                    return text
                last_error = "大模型返回内容为空。"
            else:
                last_error = "大模型返回空结果。"
        else:
            last_error = _request_error_message(response)
            retryable = (
                response.status == 429
                or response.status >= 500
                or not response.network_ok
            )
            if not retryable:
                break
        if attempt < 2:
            time.sleep(0.8 * (2 ** attempt))
    raise LlmError(f"大模型调用失败：{last_error}")


def _request_json_object(base_url: str, api_key: str, system_prompt: str,
                         user_content: Any, temperature: float,
                         on_status: StatusCallback = None) -> Dict[str, Any]:
    strict_suffix = (
        "\n\n上一次输出不是合法 JSON。本次必须只输出一个 JSON 对象，"
        "不要使用 Markdown 代码块，不要输出任何解释或前后缀。"
    )
    for attempt in range(2):
        prompt = system_prompt + (strict_suffix if attempt > 0 else "")
        messages = [
            {"role": "system", "content": prompt},
            {"role": "user", "content": user_content},
        ]
        content = _post_chat(base_url, api_key, messages, temperature, on_status)
        cleaned = _strip_markdown_fence(content)
        try:
            document = json.loads(cleaned)
            if isinstance(document, dict):
                return document
        except ValueError:
            pass
        balanced = _extract_balanced_object(cleaned)
        if balanced:
            try:
                document = json.loads(balanced)
                if isinstance(document, dict):
                    return document
            except ValueError:
                pass
        if on_status:
            on_status("大模型输出格式异常，正在重新生成…")
    raise LlmError("无法解析大模型返回的 JSON。")


def _string_array(value: Any) -> List[str]:
    if not isinstance(value, list):
        return []
    values: List[str] = []
    for item in value:
        if isinstance(item, str) and item.strip():
            values.append(item.strip())
    return values


def _normalize_tags(raw: Sequence[str], with_hash: bool) -> List[str]:
    tags: List[str] = []
    for tag in raw:
        tag = tag.strip()
        while tag.startswith("#"):
            tag = tag[1:]
        tag = " ".join(tag.split())
        if not tag or util.utf16_len(tag) > 18:
            continue
        display = "#" + tag if with_hash else tag
        if display not in tags:
            tags.append(display)
        if len(tags) >= 8:
            break
    return tags


def _parse_time_ms(obj: Dict[str, Any], seconds_key: str,
                   millis_key: str) -> int:
    if millis_key in obj:
        return util.qt_round(util.optional_float(obj.get(millis_key)))
    if seconds_key in obj:
        return util.qt_round(util.optional_float(obj.get(seconds_key)) * 1000.0)
    return 0


def _json_int(value: Any, fallback: int) -> int:
    if isinstance(value, bool):
        return fallback
    if isinstance(value, (int, float)):
        return int(value)
    if isinstance(value, str):
        try:
            return int(value.strip())
        except ValueError:
            return fallback
    return fallback


def format_clock(milliseconds: int) -> str:
    seconds = max(0, int(milliseconds)) // 1000
    return f"{seconds // 60:02d}:{seconds % 60:02d}"


def _key(value: Any, allowed: set, fallback: str) -> str:
    text = str(value or "").strip().lower()
    return text if text in allowed else fallback


def _material_role(value: Any) -> str:
    return _key(value, _ROLES, "other")


def _segment_type(value: Any) -> str:
    return _key(value, _SEGMENT_TYPES, "other")


def _emotion(value: Any) -> str:
    return _key(value, _EMOTIONS, "neutral")


def _narrative_role(value: Any) -> str:
    return _key(value, _NARRATIVE_ROLES, "other")


def _pip_position(value: Any) -> str:
    text = str(value or "").strip().lower()
    return text if text in _PIP_POSITIONS else "top_right"


def _clip_kind_name(kind: str) -> str:
    return "视频镜头" if kind == "video" else "图片"


def _build_transcript_text(speech: Dict[str, Any]) -> str:
    text = ""
    for index, utterance in enumerate(speech.get("utterances") or []):
        text += (
            f"[{index}] ({format_clock(int(utterance.get('startMs', 0)))} - "
            f"{format_clock(int(utterance.get('endMs', 0)))}) "
            f"{str(utterance.get('text', '')).strip()}\n"
        )
    return text


# ----------------------------------------------------------------------
# 1. 素材理解
# ----------------------------------------------------------------------

def analyze_materials(base_url: str, api_key: str, clips: List[Dict[str, Any]],
                      on_status: StatusCallback = None) -> None:
    """就地写回每个镜头的 description / tags / role / quality / emotion。"""
    if not clips:
        raise LlmError("没有可分析的素材镜头。")
    if on_status:
        on_status(f"正在理解 {len(clips)} 个镜头的画面与用途…")

    profile_text = ""
    image_parts: List[Dict[str, Any]] = []
    image_count = 0
    for index, clip in enumerate(clips):
        clip_id = str(clip.get("id", ""))
        asset_name = str(clip.get("assetName", ""))
        kind = str(clip.get("kind", "video"))
        visual = clip.get("visual") or {}
        profile_text += f"[{index + 1}] id={clip_id}\n"
        profile_text += f"素材：{asset_name}\n类型：{_clip_kind_name(kind)}\n"
        width = int(clip.get("width", 0) or 0)
        height = int(clip.get("height", 0) or 0)
        if width > 0 and height > 0:
            profile_text += f"尺寸：{width}×{height}\n"
        profile_text += f"镜头时长：{int(clip.get('durationMs', 0)) / 1000.0:.1f} 秒\n"
        if kind == "video":
            profile_text += (
                f"素材内区间：{int(clip.get('sourceInMs', 0)) / 1000.0:.1f}–"
                f"{int(clip.get('sourceOutMs', 0)) / 1000.0:.1f} 秒\n"
            )
        profile_text += (
            "画面特征：主色 %s / %s / %s；亮度 %.2f；饱和度 %.2f；"
            "细节密度 %.2f；运动量 %.2f\n"
            % (
                visual.get("dominantColor1", "#000000"),
                visual.get("dominantColor2", "#000000"),
                visual.get("dominantColor3", "#000000"),
                util.optional_float(visual.get("brightness")),
                util.optional_float(visual.get("saturation")),
                util.optional_float(visual.get("detail")),
                util.optional_float(visual.get("motion")),
            )
        )
        profile_text += "\n"

        if image_count < MAX_VISION_IMAGES and clip.get("keyframePath"):
            data_url = media.image_data_url(str(clip.get("keyframePath", "")))
            if data_url:
                image_parts.append({
                    "type": "text",
                    "text": f"镜头 {asset_name}（id={clip_id}）的关键帧：",
                })
                image_parts.append({
                    "type": "image_url",
                    "image_url": {"url": data_url},
                })
                image_count += 1

    system_prompt = (
        "你是短视频素材整理助手。用户会把杂乱的视频素材按场景切成镜头，"
        "并提供每个镜头的文件信息、本地画面特征与关键帧。\n"
        "请逐个判断镜头画面的真实内容与可用场景：\n"
        "- description：一句话描述画面内容（例如「白色防晒霜瓶身放在浅色桌面上」），"
        "不要编造看不出来的信息。\n"
        "- tags：3–6 个中文标签，优先写具体物体、场景、质感、颜色、动作。\n"
        "- role：从 product(产品/物品)、scene(场景/环境)、detail(细节/质地)、"
        "person(人物)、text(文字/截图)、other 中选择最贴切的一个。\n"
        "- bestFor：适合搭配的口播内容类型，2–4 个短词。\n"
        "- quality：0–100，画面清晰、主体明确的镜头给高分；模糊、过暗、"
        "信息杂乱的给低分。\n"
        "- emotion：neutral / happy / excited / calm / serious / warm / surprised。\n"
        "如果没有关键帧或无法确认画面内容，只根据文件名与画面特征做谨慎判断，"
        "不确定的标签不要写。\n"
        "只输出一个 JSON 对象，不要 Markdown，不要解释：\n"
        '{"materials":[{"id":"...","description":"...","tags":["..."],'
        '"role":"product","bestFor":["..."],"quality":85,"emotion":"calm"}]}'
    )
    text_prompt = f"## 镜头清单\n{profile_text}\n请输出 JSON。"
    if image_parts:
        user_content: Any = (
            [{"type": "text", "text": text_prompt}] + image_parts
        )
    else:
        user_content = text_prompt

    try:
        obj = _request_json_object(
            base_url, api_key, system_prompt, user_content, 0.2, on_status
        )
    except LlmError:
        if not image_parts:
            raise
        if on_status:
            on_status("当前模型不支持图片输入，已降级为文本素材理解…")
        obj = _request_json_object(
            base_url, api_key, system_prompt, text_prompt, 0.2, on_status
        )

    index_by_id = {
        str(clip.get("id", "")): index for index, clip in enumerate(clips)
    }
    for item in obj.get("materials") or []:
        if not isinstance(item, dict):
            continue
        clip_id = str(item.get("id", "")).strip()
        if clip_id not in index_by_id:
            continue
        clip = clips[index_by_id[clip_id]]
        description = str(item.get("description", "")).strip()
        if description:
            clip["description"] = description
        tags = _normalize_tags(_string_array(item.get("tags")), False)
        if tags:
            clip["tags"] = tags
        role_key = str(item.get("role", "")).strip()
        if role_key:
            clip["role"] = _material_role(role_key)
        best_for = _normalize_tags(_string_array(item.get("bestFor")), False)
        if best_for:
            clip["bestFor"] = best_for
        quality = _json_int(item.get("quality"), 0)
        if quality > 0:
            clip["quality"] = max(0, min(100, quality))
        emotion = str(item.get("emotion", "")).strip()
        if emotion:
            clip["emotion"] = _emotion(emotion)


# ----------------------------------------------------------------------
# 2. 语音语义
# ----------------------------------------------------------------------

def analyze_semantics(base_url: str, api_key: str, speech: Dict[str, Any],
                      on_status: StatusCallback = None) -> Dict[str, Any]:
    if not speech or not speech.get("utterances"):
        raise LlmError("没有可分析的语音转写。")
    if on_status:
        on_status("正在进行语义分析：分段、情绪与叙事结构…")

    system_prompt = (
        "你是资深短视频编导，负责把 AI 口播整理成可剪辑的结构化脚本。\n"
        "请完成：\n"
        "1. 内容分段：按叙事结构把全文连续划分为若干语义段，不重叠、覆盖全片；"
        "段落类型从 hook(开场钩子)、pain(痛点)、point(核心观点)、"
        "example(案例)、evidence(证据/数据)、conclusion(结论)、cta(行动号召)、"
        "other 中选择。\n"
        "2. 每个语义段标注：标题、摘要、关键词、适合搭配的画面（visualHint）、"
        "情绪（neutral/happy/excited/calm/serious/warm/surprised）与叙事角色"
        "（hook/setup/conflict/turn/payoff/cta/other）。\n"
        "3. 叙事结构：用一句话概括全片的叙事推进，"
        "例如「钩子 → 痛点 → 方案 → 证据 → 行动」。\n"
        "4. 整体情绪：从上述情绪枚举中选一个。\n"
        "5. 主题与关键词：提取 3–6 个话题、6–12 个关键词；"
        "关键词必须真正出现在转写中，便于字幕高亮与素材匹配。\n"
        "6. 重点句：挑出 1–5 句值得字幕强调的句子，并给出句中需要高亮的 1–3 个词。\n"
        "7. 发布文案：标题 2–20 个汉字；描述不超过 120 个汉字；4 个带 # 的话题标签。\n"
        "要求：\n"
        "- 时间使用「秒」为单位的数字，必须落在 0 到总时长之间，且按时间递增。\n"
        "- 只依据转写内容，不要编造未出现的事实。\n"
        "- 只输出一个 JSON 对象，不要 Markdown 代码块，不要输出解释。\n"
        "输出字段：\n"
        '{"title":"...","description":"...","tags":["#..."],"topics":["..."],'
        '"keywords":["..."],\n'
        ' "narrative":"...","emotion":"calm",\n'
        ' "segments":[{"start":0.0,"end":8.2,"title":"...","summary":"...",'
        '"type":"hook","keywords":["..."],"visualHint":"...",'
        '"emotion":"excited","narrative":"hook"}],\n'
        ' "emphasis":[{"start":2.0,"end":5.5,"text":"...","words":["..."]}]}'
    )
    user_text = (
        f"## AI 口播转写\n总时长：{int(speech.get('durationMs', 0)) / 1000.0:.1f} 秒\n\n"
        f"{_build_transcript_text(speech)}"
    )
    speakers = speech.get("speakers") or []
    if speakers:
        user_text += f"\n说话人：{'、'.join(str(item) for item in speakers)}\n"
    user_text += "\n请按系统要求输出 JSON。"

    obj = _request_json_object(
        base_url, api_key, system_prompt, user_text, 0.25, on_status
    )

    result: Dict[str, Any] = {
        "title": str(obj.get("title", "")).strip(),
        "description": str(obj.get("description", "")).strip(),
        "tags": _normalize_tags(_string_array(obj.get("tags")), True),
        "topics": _normalize_tags(_string_array(obj.get("topics")), False),
        "keywords": _normalize_tags(_string_array(obj.get("keywords")), False),
        "narrative": str(obj.get("narrative", "")).strip(),
        "emotion": _emotion(obj.get("emotion")),
        "segments": [],
        "emphasis": [],
    }

    duration_ms = int(speech.get("durationMs", 0) or 0)
    for value in obj.get("segments") or []:
        if not isinstance(value, dict):
            continue
        segment = {
            "startMs": _parse_time_ms(value, "start", "startMs"),
            "endMs": _parse_time_ms(value, "end", "endMs"),
            "title": str(value.get("title", "")).strip(),
            "summary": str(value.get("summary", "")).strip(),
            "type": _segment_type(value.get("type")),
            "keywords": _normalize_tags(
                _string_array(value.get("keywords")), False
            ),
            "visualHint": str(value.get("visualHint", "")).strip(),
            "emotion": _emotion(value.get("emotion")),
            "narrative": _narrative_role(value.get("narrative")),
        }
        if duration_ms > 0:
            segment["startMs"] = max(
                0, min(segment["startMs"], max(0, duration_ms - 300))
            )
            segment["endMs"] = min(
                max(segment["startMs"] + 300, segment["endMs"]), duration_ms
            )
        if segment["endMs"] > segment["startMs"]:
            result["segments"].append(segment)

    for value in obj.get("emphasis") or []:
        if not isinstance(value, dict):
            continue
        entry = {
            "startMs": _parse_time_ms(value, "start", "startMs"),
            "endMs": _parse_time_ms(value, "end", "endMs"),
            "text": str(value.get("text", "")).strip(),
            "words": _normalize_tags(_string_array(value.get("words")), False),
        }
        if entry["text"]:
            result["emphasis"].append(entry)

    # 兜底：模型没有给出分段时生成一个覆盖全片的语义段，流程继续。
    if not result["segments"]:
        speech_text = str(speech.get("text", ""))
        result["segments"].append({
            "startMs": 0,
            "endMs": max(1000, duration_ms),
            "title": "口播内容",
            "summary": (
                result["description"] if result["description"]
                else util.truncate_utf16(speech_text, 60)
            ),
            "type": "point",
            "keywords": result["keywords"][:6],
            "visualHint": "",
            "emotion": result["emotion"],
            "narrative": "other",
        })
    if not result["title"]:
        first_title = result["segments"][0].get("title", "")
        result["title"] = first_title or "智能混剪"
    if not result["tags"]:
        result["tags"] = _normalize_tags(result["topics"], True)
    if not result["keywords"]:
        for segment in result["segments"]:
            for keyword in segment.get("keywords") or []:
                if keyword not in result["keywords"]:
                    result["keywords"].append(keyword)
    if not result["description"]:
        result["description"] = util.truncate_utf16(
            str(speech.get("text", "")), 120
        )
    if not result["narrative"]:
        result["narrative"] = "钩子 → 观点 → 证明 → 行动"
    return result


# ----------------------------------------------------------------------
# 3. 镜头规划
# ----------------------------------------------------------------------

def plan_timeline(base_url: str, api_key: str, speech: Dict[str, Any],
                  semantics: Dict[str, Any],
                  library: List[Dict[str, Any]], target_shots: int,
                  on_status: StatusCallback = None
                  ) -> Tuple[List[Dict[str, Any]], List[Dict[str, Any]]]:
    if not library or target_shots <= 0:
        raise LlmError("没有可用于镜头规划的素材。")
    if on_status:
        on_status(f"正在规划 {target_shots} 个主镜头与画中画…")

    segment_text = ""
    for index, segment in enumerate(semantics.get("segments") or []):
        segment_text += (
            f"[{index}] {format_clock(int(segment.get('startMs', 0)))} - "
            f"{format_clock(int(segment.get('endMs', 0)))}s · "
            f"{str(segment.get('title', ''))} · "
            f"{str(segment.get('type', 'other'))}\n"
        )
        if segment.get("summary"):
            segment_text += f"摘要：{segment.get('summary')}\n"
        if segment.get("keywords"):
            segment_text += (
                f"关键词：{'、'.join(str(item) for item in segment['keywords'])}\n"
            )
        if segment.get("visualHint"):
            segment_text += f"画面建议：{segment.get('visualHint')}\n"
        segment_text += "\n"

    clips: List[Dict[str, Any]] = []
    for asset in library:
        for clip in asset.get("clips") or []:
            clips.append(clip)
    clip_text = ""
    for clip in clips:
        clip_text += (
            f"id={clip.get('id', '')} · {clip.get('assetName', '')} · "
            f"{_clip_kind_name(str(clip.get('kind', 'video')))} · "
            f"时长 {int(clip.get('durationMs', 0)) / 1000.0:.1f} 秒 · "
            f"标签：{'、'.join(str(item) for item in (clip.get('tags') or []))} · "
            f"用途：{clip.get('role', 'other')} · "
            f"质量：{int(clip.get('quality', 0) or 0)}\n"
        )
        if clip.get("description"):
            clip_text += f"描述：{clip.get('description')}\n"
        if clip.get("kind") == "video":
            clip_text += (
                f"素材内可用区间：{int(clip.get('sourceInMs', 0)) / 1000.0:.1f}–"
                f"{int(clip.get('sourceOutMs', 0)) / 1000.0:.1f} 秒\n"
            )

    system_prompt = (
        "你是资深短视频剪辑师，为 AI 口播规划画面。成片没有真人口播画面，"
        "主画面完全由素材承担。\n"
        "硬性要求：\n"
        "1. 主镜头必须从 0 到总时长连续覆盖：不重叠、不留空；"
        "每个主镜头 1.5–6.0 秒。\n"
        "2. 主镜头数量接近 %TARGET% 个（允许 ±2 个），按时间从早到晚排序。\n"
        "3. 优先选标签/描述与语义段关键词、画面建议匹配的素材；"
        "素材可以重复使用，但相邻主镜头不要用同一个素材文件。\n"
        "4. clipId 必须来自素材列表；视频镜头可给 sourceIn（从素材第几秒开始截取），"
        "需保证截取后能覆盖镜头时长。\n"
        "5. transition 从「叠化」「闪白」「硬切」中选择；不确定时用「叠化」。\n"
        "6. overlays 是可选画中画（0–4 个）：每个 2–6 秒，必须完全落在某个主镜头"
        "区间内；position 从 top_left、top_right、bottom_left、bottom_right 中选择；"
        "画中画之间不能重叠；不要与所在主镜头使用同一素材文件。\n"
        "7. 只依据给定素材与语义段，不要编造 clipId 或时间段。\n"
        "8. 只输出一个 JSON 对象，不要 Markdown，不要解释。\n"
        "输出格式：\n"
        '{"shots":[{"start":0.0,"end":3.4,"clipId":"...","transition":"叠化",'
        '"sourceIn":1.2,"reason":"..."}],\n'
        ' "overlays":[{"start":6.0,"end":9.5,"clipId":"...",'
        '"position":"top_right","sourceIn":0.0,"reason":"..."}]}'
    )
    system_prompt = system_prompt.replace("%TARGET%", str(target_shots))
    user_text = (
        f"## 口播信息\n总时长：{int(speech.get('durationMs', 0)) / 1000.0:.1f} 秒\n\n"
        f"## 语义分段\n{segment_text}\n"
        f"## 可用素材镜头\n{clip_text}\n"
        "请输出完整的主镜头与画中画 JSON。"
    )

    obj = _request_json_object(
        base_url, api_key, system_prompt, user_text, 0.35, on_status
    )
    clip_ids = {str(clip.get("id", "")) for clip in clips}

    shots: List[Dict[str, Any]] = []
    for value in obj.get("shots") or []:
        if not isinstance(value, dict):
            continue
        shot = {
            "startMs": _parse_time_ms(value, "start", "startMs"),
            "endMs": _parse_time_ms(value, "end", "endMs"),
            "clipId": str(value.get("clipId", "")).strip(),
            "transition": str(value.get("transition", "")).strip(),
            "transitionMs": 400,
            "sourceInMs": util.qt_round(
                util.optional_float(value.get("sourceIn")) * 1000.0
            ),
            "reason": str(value.get("reason", "")).strip(),
            "position": "top_right",
        }
        if shot["clipId"] not in clip_ids or shot["endMs"] <= shot["startMs"]:
            continue
        shots.append(shot)

    overlays: List[Dict[str, Any]] = []
    for value in obj.get("overlays") or []:
        if not isinstance(value, dict):
            continue
        shot = {
            "startMs": _parse_time_ms(value, "start", "startMs"),
            "endMs": _parse_time_ms(value, "end", "endMs"),
            "clipId": str(value.get("clipId", "")).strip(),
            "transition": "",
            "transitionMs": 400,
            "sourceInMs": util.qt_round(
                util.optional_float(value.get("sourceIn")) * 1000.0
            ),
            "reason": str(value.get("reason", "")).strip(),
            "position": _pip_position(value.get("position")),
        }
        if shot["clipId"] not in clip_ids or shot["endMs"] <= shot["startMs"]:
            continue
        overlays.append(shot)
    return shots, overlays


# ----------------------------------------------------------------------
# 4. 音效选点
# ----------------------------------------------------------------------

def select_sfx(base_url: str, api_key: str,
               cues: List[Dict[str, Any]],
               categories: List[Dict[str, Any]],
               on_status: StatusCallback = None) -> List[int]:
    if not cues or not categories:
        raise LlmError("没有可用的字幕或音效类别。")
    if on_status:
        on_status(f"正在为 {len(cues)} 条字幕挑选音效…")

    category_text = ""
    for index, category in enumerate(categories):
        category_text += (
            f"{index} - {category.get('name', '')}"
            f"（适用：{category.get('usageHint', '')}）\n"
        )
    cue_text = ""
    for index, cue in enumerate(cues):
        cue_text += (
            f"[{index}] {format_clock(int(cue.get('startMs', 0)))} - "
            f"{format_clock(int(cue.get('endMs', 0)))}s "
            f"{cue.get('text', '')}\n"
        )

    system_prompt = (
        "你是短视频字幕包装策划。请从字幕中稀疏挑选值得加音效的行。\n"
        "原则：\n"
        "1. 宁少勿多：1 分钟成片通常 3–5 处；整片最多 8 处。\n"
        "2. 只对关键卖点、数字结论、场景氛围、互动号召等加音效；"
        "普通过渡、闲聊、重复叙述不加。\n"
        "3. 音效类别必须与字幕语义高度匹配；没有合适匹配时可以少选或不选。\n"
        '4. 只输出 JSON：{"selections":[{"index":0,"category":2}]}\n'
        "index 是字幕序号，category 是音效类别序号；不要重复 index，"
        "不要输出额外解释。"
    )
    max_count = max(0, min(8, util.qt_round(len(cues) * 0.2)))
    user_text = (
        f"## 音效类别\n{category_text}\n## 字幕\n{cue_text}\n"
        f"建议音效总数不超过 {max_count} 处。"
    )
    obj = _request_json_object(
        base_url, api_key, system_prompt, user_text, 0.3, on_status
    )
    result = [-1] * len(cues)
    for value in obj.get("selections") or []:
        if not isinstance(value, dict):
            continue
        index = _json_int(value.get("index"), -1)
        category = _json_int(value.get("category"), -1)
        if 0 <= index < len(result) and 0 <= category < len(categories):
            result[index] = category
    return result
