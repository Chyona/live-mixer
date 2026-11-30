---
name: livemix-mixcut
description: 当用户想用「标题或文案 + 视频/图片素材」自动生成一条 AI 配音混剪短视频时使用：先输入标题或完整文案，按 LiveMix 客户端规则生成/整理口播文案；文案确认后从 40 个豆包音色中选择配音；用户确认后，再对素材做场景切片、画面理解、语义分析、镜头规划、关键词字幕、转场/特效/滤镜、BGM 与音效，最后通过剪映小助手云渲染成片并下载剪映草稿。本技能逐参数复刻开源客户端 LiveMix Studio 的「智能混剪」功能，脚本全部使用 Python 标准库。触发词：智能混剪、混剪成片、AI 混剪、文案混剪、配音混剪、AI 配音、选择音色、场景切片、镜头规划、画中画、关键词字幕、剪映草稿、LiveMix。
description_zh: 当用户想用「标题或文案 + 视频/图片素材」自动生成一条 AI 配音混剪短视频时使用：先输入标题或完整文案，按 LiveMix 客户端规则生成/整理口播文案；文案确认后从 40 个豆包音色中选择配音；用户确认后，再对素材做场景切片、画面理解、语义分析、镜头规划、关键词字幕、转场/特效/滤镜、BGM 与音效，最后通过剪映小助手云渲染成片并下载剪映草稿。本技能逐参数复刻开源客户端 LiveMix Studio 的「智能混剪」功能，脚本全部使用 Python 标准库。触发词：智能混剪、混剪成片、AI 混剪、文案混剪、配音混剪、AI 配音、选择音色、场景切片、镜头规划、画中画、关键词字幕、剪映草稿、LiveMix。
description_en: "Turn a title or script plus video/image materials into an AI-voiced short video exactly like LiveMix Studio's Smart Mixcut: first generate or normalize the spoken script from the title/copy, let the user confirm it, show the 40 Doubao voices and let the user pick one, then analyze materials (scene cutting, visual understanding, semantic analysis), plan shots and picture-in-picture, add keyword captions, transitions/effects/filters, BGM and SFX, cloud render through CapCut Mate and download the Jianying/CapCut draft. Python-only scripts, parameter-for-parameter parity with the LiveMix client. Triggers: smart mixcut, AI mixcut, script to video, voiceover, voice selection, scene cutting, shot planning, picture-in-picture, keyword captions, Jianying draft, LiveMix."
slug: livemix-mixcut
version: 1.0.0
display_name: 智能混剪助手
display_name_en: Smart Mixcut
summary: 逐参数复刻 LiveMix Studio 的智能混剪：标题/文案 → 文案确认 → 配音选择 → 视频/图片素材 → 场景切片/语义/镜头规划 → 字幕/转场/特效/滤镜/BGM/音效 → MP4 成片与剪映草稿。所有内容参数使用客户端默认值，脚本全部为 Python 标准库实现。
tags:
  - 智能混剪
  - AI 混剪
  - 文案混剪
  - 配音混剪
  - AI 配音
  - 音色选择
  - 场景切片
  - 镜头规划
  - 画中画
  - 关键词字幕
  - 剪映草稿
  - CapCut
  - TTS
  - ASR
  - 短视频
  - LiveMix
  - 开源
license: Apache-2.0
homepage: https://gogoshine.com
repository: https://github.com/Chyona/live-mixer
disable: false
---

<p align="center">
  <img src="_icon.png" width="88" alt="LiveMix 智能混剪助手">
</p>

# 智能混剪助手

> **用户先给标题或文案 → 确认文案 → 选择配音 → 确认 → 智能混剪成片。**
> 本技能是开源客户端 **[LiveMix Studio](https://github.com/Chyona/live-mixer)** 的脚本化实现：
> 标题/文案 + 视频/图片素材 → AI 配音 → 场景切片与画面理解 → 语义/镜头规划 →
> 字幕、转场、特效、滤镜、BGM、音效 → MP4 成片 / 剪映草稿。
> 脚本只用 **Python 3.9+ 标准库**，外部依赖仅为 `ffmpeg` / `ffprobe`。

---

## 交互顺序（必须严格遵守）

这是本技能与普通「一键成片」最大的区别：**先文案，再配音，最后才混剪。**

### 1. 先让用户输入标题或文案

只问这一件事：**「你想做什么主题？给我一个标题或一段完整文案。」**

用户给标题（例如「夏天通勤防晒」）或完整文案都行。拿到后立即运行：

```bash
python3 scripts/mixcut.py script --prompt "用户给的标题或完整文案"
```

脚本按 LiveMix 客户端规则得到最终口播文案：

- **标题** → 套用所选风格的客户端内置模板扩写（默认「种草」）；
- **完整原文**（>40 字 / 多句 / 句号结尾）→ 最多保留 8 句，并追加一句该风格的 CTA；
- **空输入** → 该风格的默认示例文案。

把 `script` 字段的**完整文案**原样展示给用户，告诉他文案来源与字数 / 预估时长，
请他确认或直接修改。**用户没有确认文案之前，不要进入下一步。**

> 文案不贴合时：让用户直接改写，改好的文本就是最终文案；不需要重新跑 `script`。
> 或者用 `--variant 1` 换一版模板，或换 `--style`（种草 / 评测 / 故事）后重新生成。

### 2. 文案确认后，再让用户选择配音

运行：

```bash
python3 scripts/mixcut.py voices --recommended
```

先把 6 个推荐音色按「名称 · 性别 · 语言/场景」展示给用户；用户想看全部时再运行：

```bash
python3 scripts/mixcut.py voices
```

用户明确选择后记下音色 ID；用户说「随便 / 默认」时使用默认 **Vivi**
（`zh_female_vv_uranus_bigtts`）。**用户没有确认音色之前，不要进入下一步。**

### 3. 文案与配音都确认后，才做混剪

此时再向用户要素材：至少 1 个、可混合视频与图片；可以逐个文件给，也可以给一个目录。
**没有素材不开始。**

```bash
python3 scripts/mixcut.py run \
  --script "用户确认后的最终文案" \
  --voice zh_female_vv_uranus_bigtts \
  --materials /path/to/素材1.mp4 /path/to/素材2.jpg
```

- `--script` 必须是第 1 步里用户确认过的那段文案；
- `--voice` 是第 2 步用户选择的音色 ID 或名称（不传则默认 Vivi）；
- `--prompt` 可选，把原始标题/提示词写入剪辑计划，便于回看；
- 进度写 stderr，结果 JSON 写 stdout；成片与剪映草稿同时交付。

---

## 必须向用户说明的素材要求

开始混剪前，先说明只需要两类输入，**素材没准备好就不开始**：

1. **标题或文案**：一个主题标题，或一段完整口播文案。
2. **视频 / 图片素材**：至少 1 个，可混合：
   - 视频：`MP4 / MOV / M4V / MKV / AVI / WEBM`
   - 图片：`PNG / JPG / JPEG / WEBP / HEIC / GIF`
   - 可以逐个给文件，也可以直接给一个素材目录。

另需一个 **API 密钥**（只用于 TTS / ASR / 大模型 / 剪映小助手）：
`LIVEMIX_API_KEY` 环境变量，或 `~/.livemix/config.json` 的 `service.apiKey`。

> **其余参数全部使用 LiveMix 客户端默认值**，用户不需要配置：
> 9:16 竖屏、种草风格、Vivi 音色、转场 / 特效 / 滤镜 / BGM / 音效开启、
> 视频单素材最多切 8 个场景镜头、成片与剪映草稿同时交付。
> 如果客户端 `config.json` 的 `finish` 开关被改过，`run` 未显式传
> `--no-transitions` 等参数时会跟随客户端设置（客户端默认全部开启）。

不带参数运行会显示同样的三步流程提示：

```bash
python3 scripts/mixcut.py
```

---

## 给 Agent 的执行流程

1. **确认技能根目录**：以下命令均以技能根目录为当前目录；若不在，使用绝对路径
   `python3 <skill-dir>/scripts/mixcut.py ...`。
2. **先文案**：问用户要标题或文案；不要一上来就问音色或素材。
3. **生成并展示文案**：`script`，把完整文案给用户确认。
4. **等确认**：用户确认或修改文案后，才进入音色步骤。
5. **选配音**：`voices --recommended`（需要全部时 `voices`），让用户明确选择；
   用户说默认时用 Vivi。等用户确认音色。
6. **要素材**：用户确认文案与音色后，再问视频 / 图片素材；至少 1 个。
7. **先诊断**：首次使用或失败后运行 `doctor --ping`，确认 ffmpeg / ffprobe、
   API 密钥与输出目录。
8. **执行混剪**：`run --script ... --voice ... --materials ...`。
9. **交付**：
   - `result.filePath`：成片 MP4；
   - `result.draftPath`：本机剪映草稿（默认同时下载）；
   - `result.previewPath`：成片约 1.2 秒处预览图；
   - `edit_plan_path`：完整 Edit Plan，同名 `_timeline.json` 是精简时间轴；
   - `draft_url` / `draft_id`：服务端草稿，可稍后用 `download-draft` 重取。
10. **如实转述结果**：路径、时长、镜头数、字幕数、音效数、失败原因原样告诉用户，
    不要编造成功或路径。
11. **付费提示**：TTS、ASR、DeepSeek、剪映小助手 `upload_file` / `gen_video`
    都会产生费用。提交长素材或批量运行前先向用户说明；用户未确认时不要自行批量循环。
12. **不要替用户做内容决策**：文案、标题、话题与画面匹配来自用户输入或模型，
    发布前提醒用户复核事实与合规（金融建议、绝对化宣传、品牌侵权等）。

---

## 这个技能能做什么

| 能力 | 说明 | 对应实现 |
| --- | --- | --- |
| **文案生成** | 标题按客户端风格模板扩写；完整原文最多 8 句 + 一句 CTA；空输入用示例文案 | `studio.py` |
| **AI 配音** | `seed-tts-2.0` + 豆包 `*_uranus_bigtts` 音色；长文案按句切成 ≤600 字分别合成后拼成一条 MP3；按「模型 + 音色 + 文案」缓存 | `tts.py` |
| **语音识别** | 首选豆包极速版 `volc.bigasr.auc_turbo`；未开通时回退 `qwen3-asr-flash`；不可用时按文案字数估算逐句时间轴，不阻断成片 | `asr.py` |
| **素材整理** | 视频用 `scene` 滤镜切场景（缩小到 320 宽），过短合并、单视频最多 8 个镜头；图片作为单个镜头；每个镜头抽关键帧与运动参考帧，计算主色/亮度/饱和度/对比度/细节/运动 | `media.py` + `pipeline.py` |
| **画面理解** | `deepseek-flash` 按关键帧给出描述、标签、用途、质量分与情绪；模型不支持图片时自动降级纯文本；最多前 32 个镜头做 AI 理解 | `llm.py` |
| **语义分析** | 内容分段、关键词、情绪、叙事结构、重点句与发布文案；失败时按风格元数据本地兜底 | `llm.analyze_semantics` |
| **镜头规划** | 模型规划主镜头与画中画；本地校验保证主画面 0–片尾连续覆盖、不重叠、单镜头 ≤6 秒；每 3.2 秒约 1 个，限制 4–40 个 | `llm.plan_timeline` + `shots.py` |
| **画中画** | 0–4 处，位置左上/右上/左下/右下；时间窗 2–6 秒且互不重叠；不与所在主镜头同素材；模型没给时按语义段自动补 0–3 处 | `shots.normalize_overlays` |
| **字幕系统** | 按标点与字数断句，逐词时间线对齐；种草=智能关键词 / 评测=大字强调 / 故事=极简白字；关键词高亮 `#FFD166` | `subtitles.py` + `capcut.add_captions` |
| **转场 / 动画** | 主轨相邻同类型镜头使用「叠化 / 闪白 / 推近」；图片渐显/渐隐 300ms 并叠加 1.0→1.05 推近关键帧 | `pipeline.py` |
| **特效 / 滤镜** | 按风格选择剪映支持的名称：种草 细闪 II + 清透感 32；评测 变清晰 + 电影画质 22；故事 秋日暖黄 + 电影柔光 42 | `pipeline.py` + `capcut.add_effects/add_filters` |
| **BGM / 音效** | 素材服务随机 BGM（音量 0.12，短于成片按整首循环）；13 种内置音效，模型稀疏选点，最多 8 处，音量 0.18 | `assets.py` + `sfx_catalog.py` + `llm.select_sfx` |
| **轨道合成** | V1 主视频、V2 主图片、V3+ 画中画（按位置/类型分轨，缩放 0.42）、T1 片头标题、T2 正文关键词字幕、A1 配音、A2 音效、A3 BGM | `capcut.py` + `pipeline.py` |
| **云渲染 / 草稿** | `gen_video` 每 4 秒轮询，最长 30 分钟；成片下载到本地；默认下载剪映草稿并本地化素材路径 | `capcut.py` + `draft_download.py` |
| **诊断与自检** | 检查 ffmpeg / 密钥 / 目录；14 项纯逻辑自检，不联网 | `doctor` / `selftest` |

**1:1 范围**：成片与草稿的生成规则逐参数对齐 LiveMix Studio 的智能混剪，包括
模型名、服务地址、ffmpeg 参数、场景切片与镜头区间算法、画面质量评分、语义与
镜头规划提示词、主镜头覆盖与画中画校验、字幕断句与词级对齐、字幕样式、
转场/特效/滤镜名称与强度、BGM/音效音量、草稿字段与下载本地化流程。
详见 [references/parity-checklist.md](references/parity-checklist.md)。

---

## 快速开始

### 0. 前置条件

- **Python 3.9+**（不需要安装任何 pip 包）；
- **ffmpeg / ffprobe**：已加入 `PATH`，或用 `LIVEMIX_FFMPEG_DIR` /
  配置文件 `recording.ffmpegPath` 指定；
- **API 密钥**：登录 <https://jcaigc.cn> 获取，同一密钥用于 TTS、ASR、
  大模型与剪映小助手上传。

```bash
# 检查环境；--ping 会请求 <API 地址>/models 验证密钥
python3 scripts/mixcut.py doctor --ping

# 可选：生成默认配置（~/.livemix/config.json），再填写 service.apiKey
python3 scripts/mixcut.py init
```

也可以直接用环境变量：

```bash
export LIVEMIX_API_KEY="你的密钥"
# 可选：export LIVEMIX_API_URL="https://api.jcaigc.cn/v1"
```

### 1. 生成文案

```bash
# 标题 → 客户端模板扩写
python3 scripts/mixcut.py script --prompt "夏天通勤防晒"

# 完整原文 → 最多 8 句 + 一句 CTA
python3 scripts/mixcut.py script --prompt "夏天通勤最怕底妆被晒花。这支防晒三秒成膜…"

# 换一版模板 / 换风格
python3 scripts/mixcut.py script --prompt "夏天通勤防晒" --variant 1 --style review
```

### 2. 选择配音

```bash
# 推荐音色（6 个）
python3 scripts/mixcut.py voices --recommended

# 全部 40 个豆包音色
python3 scripts/mixcut.py voices
```

### 3. 确认后混剪

```bash
python3 scripts/mixcut.py run \
  --script "用户确认后的完整文案" \
  --voice zh_female_vv_uranus_bigtts \
  --materials ./素材1.mp4 ./素材2.jpg ./素材目录
```

脚本会依次执行：素材整理 → AI 配音与 ASR → 语义分析 → 镜头规划 →
字幕/音频/特效 → 时间轴 → 落轨 → 云渲染 → 下载成片与剪映草稿。
过程日志写 stderr；完成后 stdout 输出结果 JSON，包含：

- `result.filePath`：成片 MP4 路径；
- `result.previewPath`：成片约 1.2 秒处预览图；
- `result.sceneCount` / `result.subtitleCount` / `result.sfxCount` / `result.bgm`；
- `edit_plan_path`：完整 Edit Plan；同目录 `_timeline.json` 是精简时间轴；
- `draft_url` / `draft_id`：服务端剪映草稿，可稍后重新下载；
- `result.materials`：素材时长、分辨率、镜头数、标签与用途。

---

## 命令一览

| 命令 | 作用 | 关键参数 |
| --- | --- | --- |
| `script` | 按标题或原文生成/整理口播文案（第一步） | `--prompt`、`--style`、`--variant` |
| `voices` | 列出豆包音色库（第二步） | `--recommended` |
| `run` | 用户确认文案与配音后开始混剪（第三步） | `--script`、`--voice`、`--materials`；可选 5 组开关、`--no-draft` |
| `doctor` | 检查环境与密钥 | `--ping` |
| `download-draft` | 下载并安装剪映草稿 | `--draft-url` / `--draft-id`、`--title` |
| `init` | 写入默认配置 | `--force` |
| `selftest` | 14 项纯逻辑自检 | — |

所有命令把**进度写 stderr、结果 JSON 写 stdout**；退出码 `0` 表示成功，
`1` 表示失败，`2` 表示缺少输入，`130` 表示用户中断。完整参数见
[references/cli.md](references/cli.md)。

### `run` 的可选开关（默认值即客户端默认值）

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `--style planting\|review\|story` | `planting` | 种草 / 评测 / 故事；需与生成文案时一致 |
| `--ratio 9:16\|16:9` | `9:16` | 画布比例 |
| `--voice <id>` | `zh_female_vv_uranus_bigtts` | 配音音色 ID 或名称；不传默认 Vivi |
| `--no-transitions` | 开启 | 关闭主轨转场 |
| `--no-effects` | 开启 | 关闭画面特效 |
| `--no-filters` | 开启 | 关闭滤镜 |
| `--no-bgm` / `--no-sfx` | 开启 | 关闭 BGM / 音效 |
| `--no-draft` | 开启 | 不下载剪映草稿（默认同时交付草稿） |

> 这些开关只对应客户端「设置 → 成片设置」的全局开关；不传时读取
> `config.json` 的 `finish` 配置（默认全部开启）。不要自行修改字幕样式、
> 音量、模型、服务地址或提示词来「优化」成片。

---

## 默认成片口径（与客户端一致）

| 项目 | 默认值 |
| --- | --- |
| 画布 | `1080×1920`（9:16），30fps；`--ratio 16:9` 时 `1920×1080` |
| 风格 | 种草（Planting）；评测/故事可选 |
| 文案 | 标题套客户端模板；完整原文最多 8 句 + CTA |
| 音色 | `zh_female_vv_uranus_bigtts`（Vivi）；共 40 个豆包音色 |
| TTS | `seed-tts-2.0`，`POST /v1/audio/speech`，长文案 ≤600 字分段拼接 |
| ASR | `volc.bigasr.auc_turbo` → `qwen3-asr-flash`；失败按文案字数估算 |
| 语义/素材/镜头/音效 | `deepseek-flash` |
| 场景切片 | `scale=320:-2,select='gt(scene,0.30)'`；切换点间隔 ≥1.2 秒；单视频最多 8 个镜头 |
| 主镜头 | 目标 `ceil(时长/3.2s)`，限制 4–40 个；单镜头 ≤6 秒；连续覆盖 |
| 画中画 | 0–4 处；2–6 秒；位置左上/右上/左下/右下；缩放 0.42 |
| 字幕 | 智能关键词按 13 字断句（竖屏）、关键词 `#FFD166`、字号 +2 |
| 转场 | 叠化 / 闪白 / 推近；默认叠化；`--no-transitions` 关闭 |
| 特效 | 种草「细闪 II」/ 评测「变清晰」/ 故事「秋日暖黄」，覆盖 Hook 段约 3 秒 |
| 滤镜 | 种草「清透感」32 / 评测「电影画质」22 / 故事「电影柔光」42，全片 |
| BGM | 随机 1 首，音量 0.12，短于成片按整首循环 |
| 音效 | 13 种内置，稀疏选点，最多 8 处，音量 0.18 |
| 输出 | 成片 MP4 + 本机剪映草稿（默认同时下载） |
| 提示词 | 素材理解、语义分析、镜头规划、音效选点全部内置，不提供配置入口 |

---

## 硬规则（必须遵守）

1. **三步顺序不可跳**：先让用户输入标题/文案 → `script` 生成并确认 →
   `voices` 选择并确认 → 才允许 `run`。用户未确认文案或音色时，不得开始混剪。
2. **先素材后混剪**：没有至少 1 个视频/图片素材时，不得调用 `run`；
   CLI 也会拒绝并返回 `missing`。
3. **内容参数只用默认值**：不要自行修改字幕样式、转场、特效、滤镜、音量、
   模型、服务地址或提示词；需要调整时只使用 `run` 暴露的开关，并明确告知用户
   改变了默认值。
4. **固定服务与模型**：
   - 剪映小助手：`https://capcut-mate.jcaigc.cn/openapi/capcut-mate/v1/`；
   - LLM / ASR / TTS 网关：默认 `https://api.jcaigc.cn/v1`；
   - 语义/素材/镜头/音效：`deepseek-flash`；
   - TTS：`seed-tts-2.0`；
   - ASR：`volc.bigasr.auc_turbo` → `qwen3-asr-flash`。
5. **时间单位**：脚本内部与计划 JSON 用毫秒；提交剪映小助手全部换算成
   **微秒**（1 秒 = 1,000,000）。
6. **列表字段是 JSON 字符串**：`video_infos`、`image_infos`、`captions`、
   `audio_infos`、`keyframes`、`effect_infos`、`filter_infos` 提交时是序列化后的字符串。
7. **先 `create_draft`**，后续每个写接口都原样透传返回的 `draft_url`，
   禁止自行拼接 `draft_id`。
8. **镜头校验在本地兜底**：无论模型给得好不好，主画面必须从 0 连续覆盖到片尾；
   画中画不得与主镜头同素材、不得重叠；单镜头不得超过 6 秒。
9. **缓存口径**：
   - TTS `sha1("seed-tts-2.0|音色|文案")`；
   - 混剪工作目录 `cache/mixcut/work_<runId>/`；
   - 剪辑计划 `cache/mixcut/plans/plan_<runId>_<timestamp>.json`。
10. **付费接口**：`upload_file` / `gen_video`、TTS、ASR、大模型均由
    服务方按用量计费。调用前向用户说明；具体单价以服务方页面为准。
11. **密钥安全**：`--api-key` / `LIVEMIX_API_KEY` / `config.json` 的
    `service.apiKey` 均可提供密钥；不要把密钥写进提示词、提交到 Git
    或发到外部服务。
12. **不要伪造结果**：`result.filePath` 必须真实存在，`draft_url` 来自
    服务端，失败原因原样报告。

---

## 参考文档

| 文档 | 何时阅读 |
| --- | --- |
| [references/cli.md](references/cli.md) | 完整命令参数、输出 JSON 结构、三步交互示例 |
| [references/configuration.md](references/configuration.md) | 配置字段、默认路径、环境变量、密钥 |
| [references/one-click-pipeline.md](references/one-click-pipeline.md) | 六阶段流程、场景切片、TTS/ASR、镜头规划、缓存 |
| [references/draft-generation.md](references/draft-generation.md) | 轨道、字幕样式、画中画、特效/滤镜、音频、关键帧 |
| [references/parity-checklist.md](references/parity-checklist.md) | 与客户端 1:1 的逐项对照与已知差异 |
| [references/troubleshooting.md](references/troubleshooting.md) | 报错与常见问题 |

---

## 目录结构

```
skills/智能混剪/
├── SKILL.md                     # 本文件
├── README.md                    # 快速说明
├── LICENSE                      # Apache-2.0
├── _icon.png
├── zipit.sh                     # 打包为 LiveMixMixcut.zip
├── references/                  # 6 篇参考文档
└── scripts/                     # 纯标准库 Python（无第三方依赖）
    ├── mixcut.py                # CLI 入口
    ├── cli.py                   # script / voices / run / doctor / ...
    ├── studio.py                # 风格、40 音色、文案生成
    ├── pipeline.py              # 六阶段编排
    ├── config.py                # 配置（对齐客户端 AppConfig）
    ├── tts.py                   # seed-tts-2.0 分段合成与缓存
    ├── asr.py                   # 豆包 ASR（极速版 + 回退）
    ├── llm.py                   # DeepSeek 素材/语义/镜头/音效
    ├── media.py                 # 场景检测、关键帧、画面特征、质量分
    ├── subtitles.py             # 断句、词级对齐、关键词高亮
    ├── shots.py                 # 主镜头覆盖与画中画校验
    ├── plan.py                  # Edit Plan / Timeline JSON
    ├── capcut.py                # 剪映小助手客户端（含特效/滤镜）
    ├── draft_download.py        # 草稿本地化安装
    ├── assets.py                # BGM / 音效素材服务（HMAC 签名）
    ├── sfx_catalog.py           # 13 种内置音效目录
    ├── selftest.py              # 14 项纯逻辑自检
    ├── ffmpeg.py                # TTS 拼接 / 抽帧 / 画布预处理
    ├── http_client.py           # urllib HTTP 客户端
    ├── probe.py / locator.py    # ffprobe / ffmpeg 定位
    ├── util.py                  # 时间、文件名、指纹、JSON
    └── requirements.txt         # 无第三方依赖
```

---

## 常见问题（摘要）

- **`未找到 ffmpeg`**：安装 ffmpeg 并确认 `ffmpeg -version` / `ffprobe -version`
  可执行；或 `export LIVEMIX_FFMPEG_DIR=/path/to/bin`。
- **`尚未配置 API 密钥`**：设置 `LIVEMIX_API_KEY` 或编辑
  `~/.livemix/config.json`。
- **文案像「防晒模板」**：这是客户端对短标题的默认扩写行为；让用户直接改写文案，
  或换 `--style` / `--variant`。
- **未知音色**：运行 `voices` 查看音色 ID；不指定时默认 Vivi。
- **豆包极速版未开通**：脚本会自动回退 `qwen3-asr-flash`；如果也失败，
  检查密钥额度与配音是否清晰。
- **没有画中画**：成片短于 12 秒、语义段不足 6 秒或素材太少时不会补画中画。
- **云渲染失败 / 超时**：检查草稿是否仍有效、密钥额度；草稿本身仍可在
  剪映中打开。
- **剪映草稿下载失败**：成片不受影响；可用 `download-draft` 稍后重试。

完整排查见 [references/troubleshooting.md](references/troubleshooting.md)。

---

## 开源与许可

- 技能本体：**Apache-2.0**，可自由使用、修改与二次开发；
- 上游客户端：<https://github.com/Chyona/live-mixer>（Apache-2.0）；
- 剪映小助手 / 素材服务 / TTS / ASR / 大模型为第三方服务，按各自条款与价格计费；
- 请遵守平台内容规范与版权要求，仅处理你有权使用的视频与图片素材。
