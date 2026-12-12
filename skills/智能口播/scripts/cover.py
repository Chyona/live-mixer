"""封面海报：内置提示词 1 → deepseek-flash 生成提示词 2 →
gemini-3.1-flash-lite-image 以口播首帧图生图。

对应 LiveMix/src/oral/OralCoverPrompts.cpp 与 OralCoverClient.cpp。
首帧必须先上传成公网 URL：网关会把 data URI 中的 base64 当成 URL 解析。
"""

from __future__ import annotations

import base64
import math
import os
import random
import time
from typing import Any, Callable, Optional

import http_client as http

IMAGE_MODEL = "gemini-3.1-flash-lite-image"
PROMPT_MODEL = "deepseek-flash"
IMAGE_TIMEOUT_SECONDS = 11 * 60
CHAT_TIMEOUT_SECONDS = 5 * 60
StatusCallback = Optional[Callable[[str], None]]

COVER_DIRECTOR_PROMPT = """# 角色
你是短视频封面视觉导演兼图生图提示词工程师。你只做一件事：把「口播文案」转写成一段可直接投喂给图生图模型的「提示词2」。你不生成图片，只输出提示词文本。

# 输入
- 口播文案：{{粘贴全文，至少给出开头15字}}
- 首帧图：{{出镜人物/场景的首帧画面}}（作为图生图参考图，锁定主体身份）
- 可选补充：赛道{{}} 风格{{}} 品牌主色{{}} 平台{{}} 画幅{{默认9:16}}

# 你的四步工作
1. 从文案里提炼钩子文字（封面唯一的信息焦点）
2. 定视觉母题（用画面把钩子的情绪放大）
3. 定版式与文字层级（哪里放字、多大、什么颜色）
4. 按下方固定结构写成提示词2

# 钩子文字规则（最关键，优先保证）
- 长度：主标不超过9个字，副标不超过14个字；能一行说完就只写一行
- 必须落在以下四种结构之一：
  A 悬念缺口：说出半句，留结果不说（如"我后悔了三年"）
  B 数字锚点：具体数字 + 极端对比（如"0成本涨粉3000"）
  C 结果前置：先说结果，再说代价（如"3天瘦5斤，只做了一个动作"）
  D 身份点名：直接喊出人群（如"做AI的必看"）
- 禁用：单独使用的空词（干货、必看、震惊、速看）、平台违规词、无信息量的"点开看看"
- 硬性约束：钩子里的数字、身份、承诺必须来自文案真实内容，不得编造文案中不存在的结论
- 输出时用中文引号逐字标注确切文案，要求模型原样生成，不允许自由发挥或改写

# 情绪→视觉映射（据此选光色，不许写"高级感""氛围感"这类空话）
- 焦虑/警示：冷调、高对比、硬侧光、深背景压暗
- 反转/揭秘：暖调、夸张表情、强轮廓光、主体前压
- 干货/教程：亮调、干净背景、高饱和色块、清晰留白
- 反差/打脸：冷暖对撞、分割构图、两种色彩分区

# 提示词2 的固定结构（必须按此1-9顺序分段输出，缺一段即为不合格）
1. 参考图继承：明确"以参考图人物为主体，还原五官、发型、肤色、服装版型与原始光线方向；允许更换背景、调整景别、加大表情与姿态幅度；禁止改变身份、年龄、性别、脸型"
2. 画幅与版式：比例、主体占幅百分比、文字区具体位置（用百分比描述，如"文字区占画面上方28%"）
3. 画面主体：景别、姿态、表情强度、视线朝向、手部动作、与镜头距离
4. 场景与背景：背景如何衬托钩子（对比色/实景虚化/纯色渐变/几何色块），并明确"背景不得抢主体"
5. 光影与色彩：主光方向、轮廓光、高光落点、主色与点缀色（给具体色名或色值倾向）、饱和度与对比度倾向
6. 文字层：逐条写清——文字内容（中文引号）、位置、字号层级、字体气质、颜色、描边或投影或色块底、行距、是否倾斜。最多两行，主副标层级分明
7. 风格与质感：摄影感/3D渲染/胶片/科技感等，加具体质感词（磨砂、金属反光、玻璃、纸张、颗粒）
8. 负向约束：除第6条指定文字外，画面不出现任何其他文字、字母、数字、水印、logo、二维码、乱码；不改变人物身份与年龄；不出现多余肢体或畸形手；不裁掉头顶；不做低清涂抹；不堆叠多主体
9. 输出参数：比例、清晰度、风格强度建议值

# 输出前自检（逐条确认，不通过就重写）
- 钩子不超过9个字，且至少含一个具体信息（数字/身份/结果/冲突）
- 版式写的是百分比，不是"上方""旁边"这类模糊词
- 文字与背景有明确对比方案（描边、色块或明暗差），保证小屏可读
- 参考图的继承项与改动边界写清楚了
- 负向约束完整覆盖文字与水印
- 全文没有无法执行的形容词
- 钩子与文案事实一致，无夸大编造

# 输出格式
## 主版本
钩子文字：「xxx」
提示词2：
1. 参考图继承：…
2. 画幅与版式：…
（3-9 依次写完，编号保留，方便我逐段改）

## 备选B版
换一种钩子结构，只给钩子文字 + 第2、3、6条差异部分

## 一句话改动建议
指出主版本里最值得先调的一个变量（如"若首帧人物偏正面呆板，把景别改为半身侧45度"）
"""


def _gateway_url(base_url: str, suffix: str) -> str:
    base = (base_url or "").strip().rstrip("/")
    if not base:
        raise RuntimeError("API 地址无效。")
    return base + "/" + suffix


def _request_error_message(response: http.HttpResponse) -> str:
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
    fallback = f"HTTP {response.status}"
    body = response.body.decode("utf-8", errors="replace").strip()
    if body:
        fallback += "：" + " ".join(body.split())[:300]
    return fallback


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


def _strip_outer_fence(text: str) -> str:
    text = text.strip()
    if not text.startswith("```"):
        return text
    line_end = text.find("\n")
    if line_end < 0:
        return text
    text = text[line_end + 1:]
    close = text.rfind("```")
    if close >= 0:
        text = text[:close]
    return text.strip()


def _cut_at_alternative_versions(text: str) -> str:
    markers = ["## 备选", "备选B版", "## 一句话", "一句话改动建议"]
    cut = -1
    for marker in markers:
        index = text.find(marker)
        if index >= 0 and (cut < 0 or index < cut):
            cut = index
    if cut >= 0:
        text = text[:cut]
    return text.strip()


def extract_prompt2(content: str) -> str:
    text = _strip_outer_fence(content)
    marker = text.find("提示词2")
    if marker < 0:
        marker = text.find("提示词 2")
    if marker < 0:
        return _cut_at_alternative_versions(text)
    colon = text.find("：", marker)
    if colon < 0:
        colon = text.find(":", marker)
    if colon < 0:
        return _cut_at_alternative_versions(text)
    body = _strip_outer_fence(text[colon + 1:])
    body = _cut_at_alternative_versions(body)
    while body.startswith(("*", "#", " ")):
        body = body[1:]
    body = body.strip()
    while body.endswith(("*", "#")):
        body = body[:-1].strip()
    return body


def generate_prompt(base_url: str, api_key: str, oral_content: str,
                    on_status: StatusCallback = None) -> str:
    if not (api_key or "").strip():
        raise RuntimeError("封面提示词生成需要 API 密钥，请先在设置中填写。")
    if not (oral_content or "").strip():
        raise RuntimeError("口播内容为空，无法生成封面提示词。")
    url = _gateway_url(base_url, "chat/completions")
    messages = [
        {"role": "system", "content": COVER_DIRECTOR_PROMPT},
        {"role": "user", "content": oral_content},
    ]
    payload = {
        "model": PROMPT_MODEL,
        "messages": messages,
        "temperature": 0.6,
        "stream": False,
    }
    last_error = ""
    for attempt in range(3):
        if attempt > 0 and on_status:
            on_status(f"封面提示词连接波动，正在重试（{attempt}/2）…")
        response = http.post_json(
            url, payload, authorization=f"Bearer {api_key}",
            timeout=CHAT_TIMEOUT_SECONDS,
        )
        payload_json = response.json if isinstance(response.json, dict) else {}
        if response.is_http_ok and "error" not in payload_json:
            choices = payload_json.get("choices")
            if isinstance(choices, list) and choices:
                message = (choices[0] or {}).get("message") or {}
                prompt2 = extract_prompt2(_content_text(message.get("content")))
                if prompt2:
                    return prompt2
                last_error = "大模型返回的提示词为空。"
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
    raise RuntimeError(f"封面提示词生成失败：{last_error}")


def generate(base_url: str, api_key: str, reference_image_url: str,
             prompt: str, width: int, height: int, output_path: str,
             on_status: StatusCallback = None) -> None:
    if not (api_key or "").strip():
        raise RuntimeError("封面生成需要 API 密钥，请先在设置中填写。")
    if not (reference_image_url or "").strip():
        raise RuntimeError("封面参考图地址为空。")
    if not (prompt or "").strip():
        raise RuntimeError("封面提示词为空。")
    if width <= 0 or height <= 0:
        raise RuntimeError("封面输出尺寸无效。")
    url = _gateway_url(base_url, "images/generations")
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    # gemini-3.1-flash-lite-image 只支持 1K 输出档；按像素传 1080x1920 会被
    # 网关折算成 2K，上游返回「Image size 2K is not supported for this model」。
    # 显式请求 1K，用 aspect_ratio 控制画幅，后续再统一裁到画布尺寸。
    ratio_divisor = math.gcd(width, height)
    payload = {
        "model": IMAGE_MODEL,
        "prompt": prompt,
        "image": reference_image_url.strip(),
        "size": "1K",
        "aspect_ratio": f"{width // ratio_divisor}:{height // ratio_divisor}",
        "seed": random.SystemRandom().randrange(1, 2147483647),
        "watermark": False,
    }

    response: Optional[http.HttpResponse] = None
    for attempt in range(2):
        if attempt > 0 and on_status:
            on_status("图片网关暂时不可用，正在重试…")
        response = http.post_json(
            url, payload, authorization=f"Bearer {api_key}",
            timeout=IMAGE_TIMEOUT_SECONDS,
        )
        payload_json = response.json if isinstance(response.json, dict) else {}
        if response.is_http_ok and "error" not in payload_json:
            break
        retryable = response.status in (502, 503)
        if not retryable or attempt == 1:
            raise RuntimeError(
                f"封面生成失败：{_request_error_message(response)}"
            )
        time.sleep(2)
    if response is None:
        raise RuntimeError("封面生成失败：没有响应。")

    payload_json = response.json if isinstance(response.json, dict) else {}
    data = payload_json.get("data")
    if not isinstance(data, list) or not data:
        raise RuntimeError("封面生成失败：网关未返回图片。")
    item = data[0] if isinstance(data[0], dict) else {}
    remote_url = str(item.get("url", "")).strip()
    if remote_url:
        ok, error = http.download_to_file(
            remote_url, output_path, timeout=3 * 60
        )
        if not ok:
            raise RuntimeError(f"封面图片下载失败：{error}")
    else:
        base64_data = item.get("b64_json")
        if not isinstance(base64_data, str) or not base64_data:
            raise RuntimeError("封面生成失败：响应中没有图片地址。")
        try:
            raw = base64.b64decode(base64_data)
        except (ValueError, TypeError):
            raise RuntimeError("图片网关返回的图片无法解析。")
        with open(output_path, "wb") as handle:
            handle.write(raw)
    if not os.path.isfile(output_path) or os.path.getsize(output_path) <= 0:
        raise RuntimeError(f"封面图片未落盘：{output_path}")
