"""客户端业务数据：风格、音色库与文案生成规则。

严格对应 LiveMix/src/data/StudioData.cpp 的智能混剪部分：
- 三种口播风格：种草 / 评测 / 故事；
- 40 个豆包语音 2.0 音色（默认 Vivi）；
- 文案标题 / 完整原文 → 口播文案的生成与统计；
- 画布比例与进程文案等展示口径。
"""

from __future__ import annotations

import re
from typing import Any, Dict, List, Optional

import util

STYLE_PLANTING = "planting"
STYLE_REVIEW = "review"
STYLE_STORY = "story"
STYLES: List[str] = [STYLE_PLANTING, STYLE_REVIEW, STYLE_STORY]
STYLE_INDEX = {STYLE_PLANTING: 0, STYLE_REVIEW: 1, STYLE_STORY: 2}
STYLE_NAMES = {
    STYLE_PLANTING: "种草",
    STYLE_REVIEW: "评测",
    STYLE_STORY: "故事",
}
DEFAULT_STYLE = STYLE_PLANTING
DEFAULT_VOICE_ID = "zh_female_vv_uranus_bigtts"
DEFAULT_RATIO = "9:16"


def normalize_style(value: Any) -> str:
    text = str(value or "").strip().lower()
    if text in (STYLE_PLANTING, STYLE_REVIEW, STYLE_STORY):
        return text
    # 也接受中文风格名。
    for key, name in STYLE_NAMES.items():
        if text == name:
            return key
    return DEFAULT_STYLE


def style_index(style: str) -> int:
    return STYLE_INDEX.get(normalize_style(style), 0)


def style_name(style: str) -> str:
    return STYLE_NAMES.get(normalize_style(style), STYLE_NAMES[DEFAULT_STYLE])


def ratio_dimensions(ratio: str) -> str:
    return "1920×1080" if ratio == "16:9" else "1080×1920"


def ratio_hint(ratio: str) -> str:
    return "适合 B 站 / 横屏" if ratio == "16:9" else "适合抖音 / 视频号"


def canvas_for_ratio(ratio: str) -> Dict[str, Any]:
    portrait = ratio != "16:9"
    return {
        "width": 1080 if portrait else 1920,
        "height": 1920 if portrait else 1080,
        "ratio": "9:16" if portrait else "16:9",
        "fps": 30,
    }


# ----------------------------------------------------------------------
# 音色库（与客户端 StudioData::mixcutVoices 完全一致）
# ----------------------------------------------------------------------

def _voice(voice_id: str, name: str, gender: str, language: str, scene: str,
           recommended: bool = False) -> Dict[str, Any]:
    label = scene if language == "中文" else language
    return {
        "id": voice_id,
        "name": name,
        "label": label,
        "gender": gender,
        "language": language,
        "scene": scene,
        "tags": [gender, scene],
        "description": f"{language} · {scene} · 豆包语音 2.0",
        "recommended": recommended,
    }


VOICES: List[Dict[str, Any]] = [
    _voice("zh_female_vv_uranus_bigtts", "Vivi", "女声", "中文", "通用", True),
    _voice("zh_female_xiaohe_uranus_bigtts", "小何", "女声", "中文", "通用"),
    _voice("zh_male_m191_uranus_bigtts", "云舟", "男声", "中文", "通用", True),
    _voice("zh_male_taocheng_uranus_bigtts", "小天", "男声", "中文", "通用"),
    _voice("zh_male_liufei_uranus_bigtts", "刘飞", "男声", "中文", "通用"),
    _voice("zh_female_shuangkuaisisi_uranus_bigtts", "爽快思思", "女声", "中文",
           "通用", True),
    _voice("zh_female_sophie_uranus_bigtts", "魅力苏菲", "女声", "中文", "通用"),
    _voice("zh_male_cixingjieshuonan_uranus_bigtts", "磁性解说男声", "男声", "中文",
           "通用", True),
    _voice("zh_male_jieshuoxiaoming_uranus_bigtts", "解说小明", "男声", "中文",
           "通用"),
    _voice("zh_male_guanggaojieshuo_uranus_bigtts", "广告解说", "男声", "中文",
           "通用"),
    _voice("zh_female_wenroumama_uranus_bigtts", "温柔妈妈", "女声", "中文",
           "通用", True),
    _voice("zh_male_shenyeboke_uranus_bigtts", "深夜播客", "男声", "中文", "通用"),
    _voice("zh_female_gaolengyujie_uranus_bigtts", "高冷御姐", "女声", "中文",
           "通用", True),
    _voice("zh_male_aojiaobazong_uranus_bigtts", "傲娇霸总", "男声", "中文", "通用"),
    _voice("zh_female_tvbnv_uranus_bigtts", "TVB 女声", "女声", "中文", "通用"),
    _voice("zh_female_kefunvsheng_uranus_bigtts", "暖阳女声", "女声", "中文", "客服"),
    _voice("zh_female_yingyujiaoxue_uranus_bigtts", "Tina 老师", "女声", "中文",
           "教育"),
    _voice("zh_female_xiaoxue_uranus_bigtts", "儿童绘本", "女声", "中文", "有声阅读"),
    _voice("zh_male_xuanyijieshuo_uranus_bigtts", "悬疑解说", "男声", "中文",
           "有声阅读"),
    _voice("zh_male_dayi_uranus_bigtts", "大壹", "男声", "中文", "视频配音"),
    _voice("zh_male_sunwukong_uranus_bigtts", "猴哥", "男声", "中文", "视频配音"),
    _voice("zh_female_peiqi_uranus_bigtts", "佩奇猪", "女声", "中文", "视频配音"),
    _voice("zh_female_gufengshaoyu_uranus_bigtts", "古风少御", "女声", "中文",
           "角色扮演"),
    _voice("zh_male_tangseng_uranus_bigtts", "唐僧", "男声", "中文", "角色扮演"),
    _voice("zh_male_zhubajie_uranus_bigtts", "猪八戒", "男声", "中文", "角色扮演"),
    _voice("zh_female_wuzetian_uranus_bigtts", "武则天", "女声", "中文", "角色扮演"),
    _voice("en_female_allison_uranus_bigtts", "Allison", "女声", "美式英语",
           "视频配音"),
    _voice("en_male_ryan_uranus_bigtts", "Ryan", "男声", "美式英语", "有声阅读"),
    _voice("ja_male_yusuke_uranus_bigtts", "Yusuke", "男声", "日语", "有声阅读"),
    _voice("ko_male_m03_uranus_bigtts", "Minho", "男声", "韩语", "客服"),
    _voice("id_female_cesna_uranus_bigtts", "Cesna", "女声", "印尼语",
           "通用 · 客服"),
    _voice("th_female_elle_uranus_bigtts", "Elle", "女声", "泰语", "通用"),
    _voice("vi_female_f01507b_uranus_bigtts", "Hannah", "女声", "越南语",
           "通用 · 客服"),
    _voice("es_female_romina_uranus_bigtts", "Romina", "女声", "西班牙语", "通用"),
    _voice("pt_female_mari_uranus_bigtts", "Mari", "女声", "巴西葡萄牙语",
           "教学 · 视频配音"),
    _voice("fr_female_fr_f47_uranus_bigtts", "Camille", "女声", "法语",
           "教学 · 客服"),
    _voice("de_male_sven_uranus_bigtts", "Sven", "男声", "德语", "通用 · 教学"),
    _voice("ru_male_pavel_uranus_bigtts", "Pavel", "男声", "俄语",
           "通用 · 视频配音"),
    _voice("it_male_luca_uranus_bigtts", "Luca", "男声", "意大利语", "有声阅读"),
    _voice("ar_female_fatma_uranus_bigtts", "Fatma", "女声", "阿拉伯语",
           "趣味口音"),
]

VOICE_BY_ID = {voice["id"]: voice for voice in VOICES}


def voices(recommended_only: bool = False) -> List[Dict[str, Any]]:
    if recommended_only:
        return [voice for voice in VOICES if voice["recommended"]]
    return list(VOICES)


def get_voice(voice_id: str) -> Dict[str, Any]:
    """与客户端 getMixcutVoice 一致：找不到时返回第一个音色。"""
    return VOICE_BY_ID.get(str(voice_id or "").strip(), VOICES[0])


def has_voice(voice_id: str) -> bool:
    return str(voice_id or "").strip() in VOICE_BY_ID


def find_voice(value: str) -> Optional[Dict[str, Any]]:
    """按音色 ID 或展示名查找；找不到返回 None。"""
    text = str(value or "").strip()
    if not text:
        return None
    if text in VOICE_BY_ID:
        return VOICE_BY_ID[text]
    lowered = text.casefold()
    for voice in VOICES:
        if voice["name"].casefold() == lowered:
            return voice
    return None


# ----------------------------------------------------------------------
# 风格元数据（兜底语义与结果展示）
# ----------------------------------------------------------------------

STYLE_META: Dict[str, Dict[str, Any]] = {
    STYLE_PLANTING: {
        "projectName": "通勤防晒",
        "captionTitle": "夏天通勤防晒指南",
        "title": "夏天通勤防晒，油皮也能清爽一整天",
        "description": "三秒成膜、不搓泥，通勤路上的防晒答案。油皮姐妹可以直接抄作业。",
        "tags": ["#通勤防晒", "#油皮护肤", "#防晒测评", "#夏日好物"],
        "keywords": ["通勤", "成膜", "不搓泥", "SPF50+"],
        "bgm": "轻快通勤",
    },
    STYLE_REVIEW: {
        "projectName": "防晒实测",
        "captionTitle": "8 小时通勤实测",
        "title": "实测 8 小时通勤：这支防晒凭什么不搓泥",
        "description": "成膜速度、泛白程度、跟妆表现，一条视频讲清楚。油皮通勤党必看。",
        "tags": ["#防晒测评", "#成分党", "#通勤实测", "#护肤干货"],
        "keywords": ["实测", "成膜", "不泛白", "8 小时"],
        "bgm": "科技脉搏",
    },
    STYLE_STORY: {
        "projectName": "通勤好物",
        "captionTitle": "我的通勤防晒故事",
        "title": "找了三年，终于遇到通勤不闷的防晒",
        "description": "从踩雷到回购，一个油皮打工人的真实防晒记录。",
        "tags": ["#通勤日常", "#好物分享", "#油皮护肤", "#防晒"],
        "keywords": ["通勤", "回购", "不闷痘", "油皮"],
        "bgm": "暖阳钢琴",
    },
}


def style_meta(style: str) -> Dict[str, Any]:
    return STYLE_META.get(normalize_style(style), STYLE_META[DEFAULT_STYLE])


# ----------------------------------------------------------------------
# 文案生成（逐字对齐 StudioData::generateMixcutScriptFromPrompt）
# ----------------------------------------------------------------------

SCRIPT_SEEDS: Dict[str, List[List[str]]] = {
    STYLE_PLANTING: [
        [
            "夏天通勤，最怕底妆被晒花，脸又闷又油。",
            "这支防晒是水感质地，推开三秒成膜，不搓泥也不泛白。",
            "轻轻一层就够，后续跟妆也很服帖。",
            "SPF50+ PA++++，从地铁到工位，一整天都稳稳的。",
            "油皮姐妹，真的可以从这支开始试。",
        ],
        [
            "通勤防晒别再乱买了，油皮先看这三点。",
            "第一，质地要水感，推开不拉扯皮肤。",
            "第二，成膜要快，三秒成膜才不耽误出门。",
            "第三，不泛白、不搓泥，后续跟妆才服帖。",
            "这支全做到了，SPF50+ 也够一整天的通勤。",
        ],
    ],
    STYLE_REVIEW: [
        [
            "今天实测这支通勤防晒，重点看成膜速度和跟妆表现。",
            "上手是水感质地，推开三秒成膜，成膜后不黏手。",
            "上脸不泛白，油皮鼻翼两侧也没有明显搓泥。",
            "带妆八小时，只有轻微出油，底妆基本完整。",
            "SPF50+ PA++++，日常通勤完全够用。",
        ],
        [
            "一支防晒到底好不好，通勤八小时就能看出来。",
            "我们测了成膜速度、泛白程度和跟妆表现。",
            "它在三秒内成膜，纸巾按压不粘，说明不搓泥。",
            "上脸是自然哑光感，没有假白和油光。",
            "如果你也是油皮通勤党，这支值得试。",
        ],
    ],
    STYLE_STORY: [
        [
            "以前我总觉得，防晒和清爽不能同时拥有。",
            "直到通勤路上被太阳晒到泛红，我才认真找替代。",
            "这支是朋友递给我的，第一次用就被质地惊到。",
            "水感、三秒成膜，戴口罩也不闷、不搓泥。",
            "现在它已经成了我通勤包里的固定位置。",
        ],
        [
            "三年前开始每天通勤，我的防晒换了不下十支。",
            "要么太油，要么搓泥，跟妆永远像在赌运气。",
            "后来同事推荐了这支，说油皮通勤很稳。",
            "我半信半疑用了一周，鼻翼居然没有再闷痘。",
            "现在回购第三次了，也推荐给同样通勤的你。",
        ],
    ],
}

PROMPT_CTAS: Dict[str, List[str]] = {
    STYLE_PLANTING: ["想试试的姐妹，可以直接冲。", "油皮姐妹，可以先从这支试起。"],
    STYLE_REVIEW: ["以上就是这次实测，数据都摆在这儿。", "综合看下来，这支值得通勤党试一试。"],
    STYLE_STORY: ["这就是我和它之间的故事。", "希望我的经历，能给同样通勤的你一点参考。"],
}

PROMPT_SCRIPTS: Dict[str, List[List[str]]] = {
    STYLE_PLANTING: [
        [
            "%1？",
            "油皮通勤，先看质地和成膜速度。",
            "这支防晒是水感质地，推开三秒成膜，不搓泥也不泛白。",
            "轻轻一层就够，后续跟妆也很服帖。",
            "SPF50+ PA++++，从地铁到工位，一整天都稳稳的。",
            "想试试的姐妹，可以直接冲。",
        ],
        [
            "关于「%1」，一条视频说清楚。",
            "先说结论：通勤防晒，质地和成膜速度最重要。",
            "水感质地，推开三秒成膜，不搓泥、不泛白。",
            "一层就够，后续跟妆服帖，SPF50+ 也够用。",
            "油皮姐妹，这支真的可以试。",
        ],
    ],
    STYLE_REVIEW: [
        [
            "今天实测：%1。",
            "重点看成膜速度、泛白程度和跟妆表现。",
            "上手是水感质地，推开三秒成膜，成膜后不黏手。",
            "上脸不泛白，油皮鼻翼两侧也没有明显搓泥。",
            "带妆八小时，只有轻微出油，底妆基本完整。",
            "以上就是这次实测，数据都摆在这儿。",
        ],
        [
            "%1，通勤八小时就能看出差别。",
            "我们测了成膜速度、泛白程度和跟妆表现。",
            "它在三秒内成膜，纸巾按压不粘，说明不搓泥。",
            "上脸是自然哑光感，没有假白和油光。",
            "如果你也是油皮通勤党，这支值得试。",
        ],
    ],
    STYLE_STORY: [
        [
            "关于「%1」，我想讲讲自己的经历。",
            "以前总觉得，防晒和清爽不能同时拥有。",
            "直到通勤路上被太阳晒到泛红，我才认真找替代。",
            "这支是朋友递给我的，第一次用就被质地惊到。",
            "水感、三秒成膜，戴口罩也不闷、不搓泥。",
            "这就是我和它之间的故事。",
        ],
        [
            "%1，是我最近最想分享的一件事。",
            "三年来，我的通勤包里换过很多支防晒。",
            "要么太油，要么搓泥，跟妆永远像在赌运气。",
            "直到用上这支水感防晒，鼻翼才没有再闷痘。",
            "现在回购第三次了，也推荐给同样通勤的你。",
        ],
    ],
}


def _clean_prompt_title(prompt: str) -> str:
    title = re.sub(r"\s+", " ", prompt or "")
    title = re.sub(r"[。！？!?\s]+$", "", title)
    return title.strip()


def _looks_like_original_copy(prompt: str) -> bool:
    trimmed = (prompt or "").strip()
    without_trailing = re.sub(r"[。！？!?\s]+$", "", trimmed)
    has_multiple = bool(re.search(r"[。！？!?\n]", without_trailing))
    ends_with_period = trimmed.endswith("。") or trimmed.endswith(".")
    return util.utf16_len(trimmed) > 40 or has_multiple or ends_with_period


def split_prompt_sentences(prompt: str) -> List[str]:
    """对应 StudioData::splitPromptSentences：按换行与句末标点断句。"""
    result: List[str] = []
    current: List[str] = []
    for ch in prompt or "":
        if ch == "\r":
            continue
        if ch == "\n":
            text = "".join(current).strip()
            if text:
                result.append(text)
            current = []
            continue
        current.append(ch)
        if ch in "。！？!?":
            text = "".join(current).strip()
            if text:
                result.append(text)
            current = []
    text = "".join(current).strip()
    if text:
        result.append(text)
    return result


def generate_script(style: str, variant: int = 0) -> str:
    seeds = SCRIPT_SEEDS.get(normalize_style(style), SCRIPT_SEEDS[DEFAULT_STYLE])
    index = 0 if not seeds else abs(int(variant)) % len(seeds)
    return "\n".join(seeds[index])


def _prompt_script(title: str, style: str, variant: int) -> str:
    clean_title = _clean_prompt_title(title)
    if not clean_title:
        clean_title = util.truncate_utf16(title, 24)
    seeds = PROMPT_SCRIPTS.get(normalize_style(style), PROMPT_SCRIPTS[DEFAULT_STYLE])
    selected = seeds[abs(int(variant)) % len(seeds)]
    lines = [
        line.replace("%1", clean_title) if "%1" in line else line
        for line in selected
    ]
    return "\n".join(lines)


def generate_script_from_prompt(prompt: str, style: str = DEFAULT_STYLE,
                                variant: int = 0) -> str:
    """对应 StudioData::generateMixcutScriptFromPrompt。

    - 空提示词 → 该风格的默认示例文案；
    - 看起来是完整原文（>40 字 / 多句 / 句号结尾）→ 原文最多 8 句 + 一句 CTA；
    - 否则视为标题 → 按风格模板扩写。
    """
    clean = (prompt or "").strip()
    if not clean:
        return generate_script(style, variant)
    if _looks_like_original_copy(clean):
        sentences = split_prompt_sentences(clean)
        if len(sentences) > 8:
            sentences = sentences[:8]
        ctas = PROMPT_CTAS.get(
            normalize_style(style), PROMPT_CTAS[DEFAULT_STYLE]
        )
        sentences.append(ctas[abs(int(variant)) % len(ctas)])
        return "\n".join(sentences)
    return _prompt_script(clean, style, variant)


def script_source(prompt: str) -> str:
    """文案来源：default / original_copy / title_template。"""
    clean = (prompt or "").strip()
    if not clean:
        return "default"
    return "original_copy" if _looks_like_original_copy(clean) else "title_template"


def script_lines(script: str) -> List[str]:
    return [line.strip() for line in (script or "").split("\n") if line.strip()]


def script_stats(script: str) -> Dict[str, Any]:
    lines = script_lines(script)
    compact = re.sub(r"\s", "", script or "")
    chars = util.utf16_len(compact)
    sentences = [
        part for part in re.split(r"[。！？!?\n]", script or "") if part.strip()
    ]
    seconds = max(6, util.qt_round(chars / 4.2))
    return {
        "chars": chars,
        "sentences": len(sentences),
        "seconds": seconds,
        "durationLabel": util.format_elapsed(seconds * 1000),
        "lines": lines,
    }


def default_voice_summary() -> Dict[str, Any]:
    voice = get_voice(DEFAULT_VOICE_ID)
    return {
        "id": voice["id"],
        "name": voice["name"],
        "label": voice["label"],
    }
