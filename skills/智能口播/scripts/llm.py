"""智能口播大模型客户端（OpenAI 兼容 /chat/completions）。

对应 LiveMix/src/oral/OralLlmClient.cpp，模型固定 deepseek-flash：
1. 语义分析（分段、主题、关键词、重点句、发布文案）；
2. 剪气口语气词识别；
3. 素材画面理解（关键帧 + 本地视觉特征）；
4. B-Roll 镜头规划；
5. 字幕音效选点。
所有调用要求模型只输出 JSON，解析失败会用更严格的提示重试一次。
"""

from __future__ import annotations

import copy
import json
import time
from typing import Any, Callable, Dict, List, Optional, Sequence

import media
import util
from http_client import HttpResponse, post_json

LLM_MODEL = "deepseek-flash"
CHAT_TIMEOUT_SECONDS = 5 * 60
MAX_VISION_IMAGES = 12
StatusCallback = Optional[Callable[[str], None]]


class LlmError(RuntimeError):
    pass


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


def _json_number_int(value: Any, fallback: int) -> int:
    if isinstance(value, bool):
        return fallback
    if isinstance(value, (int, float)):
        return int(value)
    return fallback


_SEGMENT_TYPES = {
    "hook", "pain", "point", "example", "evidence", "conclusion", "cta", "other"
}


def _segment_type(key: Any) -> str:
    text = str(key or "").strip().lower()
    return text if text in _SEGMENT_TYPES else "other"


_SHOT_TYPES = {"cutaway", "detail", "scene", "product", "person", "other"}


def _shot_type(key: Any) -> str:
    text = str(key or "").strip().lower()
    return text if text in _SHOT_TYPES else "other"


_MATERIAL_ROLES = {"product", "scene", "detail", "person", "text", "other"}


def _material_role(key: Any) -> str:
    text = str(key or "").strip().lower()
    return text if text in _MATERIAL_ROLES else "other"


def _build_transcript_text(speech: Dict[str, Any]) -> str:
    lines: List[str] = []
    for index, utterance in enumerate(speech.get("utterances") or []):
        lines.append(
            f"[{index}] ({util.format_clock(int(utterance.get('startMs', 0)))} - "
            f"{util.format_clock(int(utterance.get('endMs', 0)))}) "
            f"{str(utterance.get('text', '')).strip()}\n"
        )
    return "".join(lines)


SEMANTICS_PROMPT = """你是资深短视频编导，负责把真人口播整理成可剪辑的结构化脚本。
请完成：
1. 内容分段：按叙事结构把全文连续划分为若干语义段，不重叠、覆盖全片；段落类型从 hook(开场钩子)、pain(痛点)、point(核心观点)、example(案例)、evidence(证据/数据)、conclusion(结论)、cta(行动号召)、other 中选择。
2. 主题与关键词：提取 3–6 个话题、6–12 个关键词；关键词要真正出现在转写中，便于后续字幕高亮。
3. 重点句：挑出 1–5 句值得字幕强调的句子，并给出句中需要高亮的 1–3 个词。
4. 发布文案：标题 2–20 个汉字；描述不超过 120 个汉字；4 个带 # 的话题标签。
5. 每个语义段给出 visualHint：适合搭配什么 B-Roll 画面（如产品特写、上脸效果、通勤场景）。
要求：
- 时间使用「秒」为单位的数字，必须落在 0 到总时长之间，且按时间递增。
- 只依据转写内容，不要编造未出现的事实。
- 只输出一个 JSON 对象，不要 Markdown 代码块，不要输出解释。
输出字段：
{"title":"...","description":"...","tags":["#..."],"topics":["..."],"keywords":["..."],
 "segments":[{"start":0.0,"end":8.2,"title":"...","summary":"...","type":"hook","keywords":["..."],"visualHint":"..."}],
 "emphasis":[{"start":2.0,"end":5.5,"text":"...","words":["..."]}]}"""


def analyze_semantics(base_url: str, api_key: str, speech: Dict[str, Any],
                      on_status: StatusCallback = None) -> Dict[str, Any]:
    if not speech.get("utterances"):
        raise LlmError("没有可分析的语音转写。")
    if on_status:
        on_status("正在进行语义分析：内容分段与主题提取…")

    duration_ms = int(speech.get("durationMs", 0))
    user_text = (
        f"## 口播转写\n总时长：{duration_ms / 1000.0:.1f} 秒\n\n"
        f"{_build_transcript_text(speech)}"
    )
    speakers = speech.get("speakers") or []
    if speakers:
        user_text += "\n说话人：" + "、".join(str(item) for item in speakers) + "\n"
    user_text += "\n请按系统要求输出 JSON。"

    obj = _request_json_object(
        base_url, api_key, SEMANTICS_PROMPT, user_text, 0.25, on_status
    )

    result: Dict[str, Any] = {
        "title": str(obj.get("title", "")).strip(),
        "description": str(obj.get("description", "")).strip(),
        "tags": _normalize_tags(_string_array(obj.get("tags")), True),
        "topics": _normalize_tags(_string_array(obj.get("topics")), False),
        "keywords": _normalize_tags(_string_array(obj.get("keywords")), False),
        "segments": [],
        "emphasis": [],
    }

    segments_value = obj.get("segments")
    if isinstance(segments_value, list):
        for value in segments_value:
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

    emphasis_value = obj.get("emphasis")
    if isinstance(emphasis_value, list):
        for value in emphasis_value:
            if not isinstance(value, dict):
                continue
            item = {
                "startMs": _parse_time_ms(value, "start", "startMs"),
                "endMs": _parse_time_ms(value, "end", "endMs"),
                "text": str(value.get("text", "")).strip(),
                "words": _normalize_tags(_string_array(value.get("words")), False),
            }
            if item["text"]:
                result["emphasis"].append(item)

    # 兜底：模型没有给出分段时，按整段口播生成一个语义段。
    if not result["segments"]:
        fallback_text = result["description"] or str(speech.get("text", ""))[:60]
        result["segments"].append({
            "startMs": 0,
            "endMs": max(1000, duration_ms),
            "title": "口播内容",
            "summary": fallback_text,
            "type": "point",
            "keywords": result["keywords"][:6],
            "visualHint": "",
        })
    if not result["title"]:
        result["title"] = result["segments"][0]["title"] or "口播包装"
    if not result["tags"]:
        result["tags"] = _normalize_tags(result["topics"], True)
    if not result["keywords"]:
        for segment in result["segments"]:
            for keyword in segment["keywords"]:
                if keyword not in result["keywords"]:
                    result["keywords"].append(keyword)
    if not result["description"]:
        result["description"] = str(speech.get("text", ""))[:120]
    return result


FILLER_PROMPT = """你是短视频口播的精剪师。下面给你一份带全局词序号的逐词转写，请找出可以整词删除、删除后不影响语义的语气词和口头禅。

可以删除：
- 无意义的语气词/感叹词：嗯、啊、呃、额、哦、唔、唉、诶、呀、哎呀、哎、哈、咦等；
- 纯填充的口头禅：这个、那个、就是、然后、其实、怎么说、怎么说呢、你知道吗、对吧、对不对、是吧等（仅限删除后句子仍然通顺、语义不变的情况）；
- 结巴、重复起音或重复词：如「我我」「这个这个」「就是就是」，只保留最后一个完整词。

不能删除：
- 承载实际信息的词：名词、动词、形容词、数字、产品名、品牌名、价格、卖点、行动号召；
- 承担转折、因果、顺序等实际连接作用的词（如「但是」「所以」「然后接下来」）；
- 表示肯定、否定或回应的语气词（如回答「嗯」表示同意）。

要求：
- 只依据给定的词序号，不要编造；
- start/end 为闭区间，必须满足 0 ≤ start ≤ end < 总词数；
- 同一处连续多个词用一个区间表示；
- 删得越少越好，拿不准就不删；
- 只输出一个 JSON 对象，不要 Markdown 代码块，不要输出解释。
输出格式：
{"delete":[{"start":12,"end":12,"reason":"语气词"},{"start":30,"end":31,"reason":"口头禅"}]}"""


def analyze_fillers(base_url: str, api_key: str, speech: Dict[str, Any],
                    instruction: str = "",
                    on_status: StatusCallback = None) -> List[Dict[str, Any]]:
    from trim import flatten_speech_words

    words = flatten_speech_words(speech)
    if not words:
        if on_status:
            on_status("ASR 未返回逐词时间线，跳过语气词识别")
        return []
    extra_instruction = (instruction or "").strip()
    if on_status:
        on_status(
            "正在识别语气词与额外删除要求…" if extra_instruction
            else "正在识别语气词与口头禅…"
        )

    system_prompt = FILLER_PROMPT
    if extra_instruction:
        system_prompt += (
            "\n\n用户的额外删除要求（必须在默认规则基础上执行）：\n"
            f"{extra_instruction}\n"
            "如果要求按时间段描述，请结合句子行括号内的时间码定位词序号；"
            "仍然只输出词序号区间，不要输出时间段。"
        )

    lines: List[str] = []
    word_index = 0
    for utterance_index, utterance in enumerate(
        speech.get("utterances") or [], start=1
    ):
        time_range = (
            f"{util.format_elapsed(int(utterance.get('startMs', 0)))}"
            f"–{util.format_elapsed(int(utterance.get('endMs', 0)))}"
        )
        utterance_words = utterance.get("words") or []
        if not utterance_words:
            lines.append(
                f"句子{utterance_index}（{time_range}，无逐词时间线，不可删除）："
                f"{str(utterance.get('text', '')).strip()}"
            )
            continue
        tokens: List[str] = []
        for word in utterance_words:
            tokens.append(f"[{word_index}]{word.get('text', '')}")
            word_index += 1
        lines.append(
            f"句子{utterance_index}（{time_range}）：" + " ".join(tokens)
        )
    user_text = (
        f"## 口播逐词转写\n总词数：{word_index}\n\n"
        + "\n".join(lines)
        + "\n\n请按系统要求输出 JSON。"
    )

    obj = _request_json_object(
        base_url, api_key, system_prompt, user_text, 0.2, on_status
    )
    cuts: List[Dict[str, Any]] = []
    deletes = obj.get("delete")
    if isinstance(deletes, list):
        for value in deletes:
            if not isinstance(value, dict):
                continue
            if "start" in value:
                start_word = _json_int(value.get("start"), -1)
            else:
                start_word = _json_int(value.get("startWord"), -1)
            if "end" in value:
                end_word = _json_int(value.get("end"), start_word)
            else:
                end_word = _json_int(value.get("endWord"), start_word)
            reason = str(value.get("reason", "")).strip()
            if (
                start_word < 0
                or start_word >= word_index
                or end_word < start_word
                or end_word >= word_index
            ):
                continue
            cuts.append({
                "startWord": start_word,
                "endWord": end_word,
                "reason": reason,
            })
            if len(cuts) >= 300:
                break
    cuts.sort(key=lambda cut: cut["startWord"])
    return cuts


MATERIALS_PROMPT = """你是短视频素材理解助手。用户会给出口播视频的相关素材（图片/视频）文件信息、本地画面特征，并尽量附带每个素材的关键帧图片。
请逐个判断素材画面的真实内容与可用场景：
- description：一句话描述画面内容（例如「白色防晒霜瓶身放在浅色桌面上」），不要编造看不出来的信息。
- tags：3–6 个中文标签，优先写具体物体、场景、质感、颜色、动作。
- role：从 product(产品/物品)、scene(场景/环境)、detail(细节/质地)、person(人物)、text(文字/截图)、other 中选择最贴切的一个。
- bestFor：适合搭配的口播内容类型，2–4 个短词。
- quality：0–100，画面清晰、主体明确的素材给高分；模糊、过暗、信息杂乱的给低分。
如果没有关键帧或无法确认画面内容，只根据文件名与画面特征做谨慎判断，不确定的标签不要写。
只输出一个 JSON 对象，不要 Markdown，不要解释：
{"materials":[{"id":"...","description":"...","tags":["..."],"role":"product","bestFor":["..."],"quality":85}]}"""


def analyze_materials(base_url: str, api_key: str,
                      inputs: List[Dict[str, Any]],
                      on_status: StatusCallback = None,
                      ffmpeg_configured: str = "") -> List[Dict[str, Any]]:
    if not inputs:
        raise LlmError("没有可分析的素材。")
    if on_status:
        on_status(f"正在理解 {len(inputs)} 个素材的画面与用途…")

    profile_text = ""
    image_parts: List[Dict[str, Any]] = []
    image_count = 0
    for index, material in enumerate(inputs, start=1):
        visual = material.get("visual") or {}
        profile_text += f"[{index}] id={material.get('id', '')}\n"
        profile_text += (
            f"名称：{material.get('name', '')}\n"
            f"类型：{'视频' if material.get('kind') == 'video' else '图片'}\n"
        )
        width = int(material.get("width", 0))
        height = int(material.get("height", 0))
        if width > 0 and height > 0:
            profile_text += f"尺寸：{width}×{height}\n"
        duration_ms = int(material.get("durationMs", 0))
        if duration_ms > 0:
            profile_text += f"时长：{duration_ms / 1000.0:.1f} 秒\n"
        profile_text += (
            "画面特征：主色 %s / %s / %s；亮度 %.2f；饱和度 %.2f；"
            "细节密度 %.2f；运动量 %.2f\n"
            % (
                visual.get("dominantColor1", "#000000"),
                visual.get("dominantColor2", "#000000"),
                visual.get("dominantColor3", "#000000"),
                float(visual.get("brightness", 0.0)),
                float(visual.get("saturation", 0.0)),
                float(visual.get("detail", 0.0)),
                float(visual.get("motion", 0.0)),
            )
        )
        profile_text += "\n"

        keyframe_path = str(material.get("keyframePath", ""))
        if image_count < MAX_VISION_IMAGES and keyframe_path:
            data_url = media.image_data_url(
                keyframe_path, ffmpeg_configured=ffmpeg_configured
            )
            if data_url:
                image_parts.append({
                    "type": "text",
                    "text": (
                        f"素材 {material.get('name', '')}"
                        f"（id={material.get('id', '')}）的关键帧："
                    ),
                })
                image_parts.append({
                    "type": "image_url",
                    "image_url": {"url": data_url},
                })
                image_count += 1

    text_content = "## 素材清单\n%1\n请输出 JSON。".replace("%1", profile_text)
    user_content: Any = text_content
    if image_parts:
        user_content = [{"type": "text", "text": text_content}] + image_parts

    try:
        obj = _request_json_object(
            base_url, api_key, MATERIALS_PROMPT, user_content, 0.2, on_status
        )
    except LlmError as error:
        if not image_parts:
            raise
        if on_status:
            on_status("当前模型不支持图片输入，已降级为文本素材理解…")
        try:
            obj = _request_json_object(
                base_url, api_key, MATERIALS_PROMPT, text_content, 0.2, on_status
            )
        except LlmError:
            raise error

    result = copy.deepcopy(inputs)
    index_by_id = {
        str(material.get("id", "")): index
        for index, material in enumerate(result)
    }
    materials_value = obj.get("materials")
    if isinstance(materials_value, list):
        for value in materials_value:
            if not isinstance(value, dict):
                continue
            material_id = str(value.get("id", "")).strip()
            index = index_by_id.get(material_id)
            if index is None:
                continue
            profile = result[index]
            profile["description"] = str(value.get("description", "")).strip()
            profile["tags"] = _normalize_tags(
                _string_array(value.get("tags")), False
            )
            profile["role"] = _material_role(value.get("role"))
            profile["bestFor"] = _normalize_tags(
                _string_array(value.get("bestFor")), False
            )
            profile["quality"] = max(
                0, min(100, _json_int(value.get("quality"), 70))
            )
    for profile in result:
        if not profile.get("description"):
            profile["description"] = profile.get("name", "")
        if not profile.get("tags"):
            profile["tags"] = [
                "视频素材" if profile.get("kind") == "video" else "图片素材"
            ]
        if int(profile.get("quality", 0)) <= 0:
            profile["quality"] = 60
    return result


SHOTS_PROMPT = """你是资深短视频剪辑师，为真人口播规划 B-Roll 镜头（在口播画面上插入相关素材画面）。
硬性要求：
1. 只规划 %TARGET% 个镜头，不多不少；按时间从早到晚排序。
2. 每个镜头 1.5–4.0 秒；镜头之间不能重叠；避开片头 0.8 秒和片尾 0.8 秒。
3. 只在内容值得强调的位置插入：产品特写、上脸/使用效果、场景补充、数据/文字、人物反应等。
4. 优先选与语义段关键词/画面建议匹配的素材；素材可以重复使用，但相邻镜头不要用同一素材。
5. 视频素材可给 sourceIn（从素材第几秒开始截取），确保截取后仍能覆盖镜头时长。
6. transition 从「叠化」「渐显」「硬切」中选择；不确定时用「叠化」。
7. 只依据给定的语义段和素材，不要编造素材 id 或时间段。
8. 只输出一个 JSON 对象，不要 Markdown，不要解释。
输出格式：
{"shots":[{"start":12.4,"end":15.1,"materialId":"m1","shotType":"detail","transition":"叠化","sourceIn":2.0,"reason":"..."}]}
shotType 从 cutaway、detail、scene、product、person、other 中选择。"""


def plan_shots(base_url: str, api_key: str, speech: Dict[str, Any],
               semantics: Dict[str, Any], materials: List[Dict[str, Any]],
               target_count: int, on_status: StatusCallback = None
               ) -> List[Dict[str, Any]]:
    if not materials or target_count <= 0:
        raise LlmError("没有可用于镜头规划的素材。")
    if on_status:
        on_status(f"正在规划 {target_count} 处 B-Roll 镜头…")

    segment_text = ""
    for index, segment in enumerate(semantics.get("segments") or []):
        segment_text += (
            f"[{index}] {util.format_clock(int(segment.get('startMs', 0)))} - "
            f"{util.format_clock(int(segment.get('endMs', 0)))}s · "
            f"{segment.get('title', '')}\n"
        )
        if segment.get("summary"):
            segment_text += f"摘要：{segment.get('summary')}\n"
        if segment.get("keywords"):
            segment_text += "关键词：" + "、".join(segment["keywords"]) + "\n"
        if segment.get("visualHint"):
            segment_text += f"画面建议：{segment.get('visualHint')}\n"
        segment_text += "\n"

    material_text = ""
    for material in materials:
        material_text += (
            f"id={material.get('id', '')} · {material.get('name', '')} · "
            f"{'视频' if material.get('kind') == 'video' else '图片'} · "
            f"标签：{'、'.join(material.get('tags') or [])} · "
            f"用途：{material.get('role', 'other')} · "
            f"质量：{material.get('quality', 0)}\n"
        )
        if material.get("description"):
            material_text += f"描述：{material.get('description')}\n"

    prompt = SHOTS_PROMPT.replace("%TARGET%", str(target_count))
    user_text = (
        f"## 口播信息\n总时长：{int(speech.get('durationMs', 0)) / 1000.0:.1f} 秒\n\n"
        f"## 语义分段\n{segment_text}\n"
        f"## 可用素材\n{material_text}\n"
        f"请输出 {target_count} 个镜头的 JSON。"
    )
    obj = _request_json_object(
        base_url, api_key, prompt, user_text, 0.4, on_status
    )

    duration_ms = int(speech.get("durationMs", 0))
    result: List[Dict[str, Any]] = []
    shots_value = obj.get("shots")
    if isinstance(shots_value, list):
        for value in shots_value:
            if not isinstance(value, dict):
                continue
            shot = {
                "startMs": _parse_time_ms(value, "start", "startMs"),
                "endMs": _parse_time_ms(value, "end", "endMs"),
                "materialId": str(value.get("materialId", "")).strip(),
                "materialKind": "image",
                "shotType": _shot_type(value.get("shotType")),
                "transition": str(value.get("transition", "")).strip(),
                "reason": str(value.get("reason", "")).strip(),
                "sourceInMs": util.qt_round(
                    util.optional_float(value.get("sourceIn")) * 1000.0
                ),
                "preparedPath": "",
                "uploadedUrl": "",
            }
            if shot["endMs"] <= shot["startMs"]:
                shot["endMs"] = shot["startMs"] + 2800
            shot["startMs"] = max(
                800, min(shot["startMs"], max(800, duration_ms - 800))
            )
            shot["endMs"] = max(
                shot["startMs"] + 1200,
                min(shot["endMs"], max(shot["startMs"] + 1200, duration_ms - 800)),
            )
            if not shot["materialId"]:
                continue
            result.append(shot)
    return result


SFX_PROMPT = """你是短视频字幕包装策划。请从字幕中稀疏挑选值得加音效的行。
原则：
1. 宁少勿多：1 分钟成片通常 3–5 处；整片最多 8 处。
2. 只对关键卖点、数字结论、场景氛围、互动号召等加音效；普通过渡、闲聊、重复叙述不加。
3. 音效类别必须与字幕语义高度匹配；没有合适匹配时可以少选或不选。
4. 只输出 JSON：{"selections":[{"index":0,"category":2}]}
index 是字幕序号，category 是音效类别序号；不要重复 index，不要输出额外解释。"""


def select_sfx(base_url: str, api_key: str,
               cues: List[Dict[str, Any]],
               categories: List[Dict[str, str]],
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
            f"[{index}] {util.format_clock(int(cue.get('startMs', 0)))} - "
            f"{util.format_clock(int(cue.get('endMs', 0)))}s "
            f"{cue.get('text', '')}\n"
        )
    max_count = max(0, min(util.qt_round(len(cues) * 0.2), 8))
    user_text = (
        f"## 音效类别\n{category_text}\n## 字幕\n{cue_text}\n"
        f"建议音效总数不超过 {max_count} 处。"
    )
    obj = _request_json_object(
        base_url, api_key, SFX_PROMPT, user_text, 0.3, on_status
    )

    result = [-1] * len(cues)
    selections = obj.get("selections")
    if isinstance(selections, list):
        for value in selections:
            if not isinstance(value, dict):
                continue
            # 客户端 QJsonValue::toInt 只接受数字，字符串一律按 -1 处理。
            index = _json_number_int(value.get("index"), -1)
            category = _json_number_int(value.get("category"), -1)
            if 0 <= index < len(result) and 0 <= category < len(categories):
                result[index] = category
    return result
