---
name: livemix-oral
description: 当用户想用一段真人口播视频（相关素材可选）自动生成包装好的短视频时使用：剪气口删除语气词与长静音、可选的本地人声降噪、豆包 ASR 逐词转写、DeepSeek 语义分段与素材理解、自动规划 B-Roll 镜头、智能关键词字幕、片头标题花字、封面图生图、BGM 与音效，最后通过剪映小助手云渲染成片，并可下载剪映草稿。没有相关素材时按纯口播成片。本技能逐参数复刻开源客户端 LiveMix Studio 的「智能口播」功能，脚本全部使用 Python 标准库。触发词：智能口播、口播包装、口播成片、真人口播、口播视频、相关素材、B-Roll、自动字幕、剪气口、语气词删除、人声降噪、封面海报、剪映草稿、口播切片、LiveMix。
description_zh: 当用户想用一段真人口播视频（相关素材可选）自动生成包装好的短视频时使用：剪气口删除语气词与长静音、可选的本地人声降噪、豆包 ASR 逐词转写、DeepSeek 语义分段与素材理解、自动规划 B-Roll 镜头、智能关键词字幕、片头标题花字、封面图生图、BGM 与音效，最后通过剪映小助手云渲染成片，并可下载剪映草稿。没有相关素材时按纯口播成片。本技能逐参数复刻开源客户端 LiveMix Studio 的「智能口播」功能，脚本全部使用 Python 标准库。触发词：智能口播、口播包装、口播成片、真人口播、口播视频、相关素材、B-Roll、自动字幕、剪气口、语气词删除、人声降噪、封面海报、剪映草稿、口播切片、LiveMix。
description_en: "Turn a talking-head video (related image/video materials optional) into a fully packaged short video exactly like LiveMix Studio's Smart Oral feature: remove filler words and long silences, optional local voice denoise, Doubao ASR with word timing, DeepSeek semantic segmentation and optional material understanding, automatic B-Roll planning when materials exist, keyword captions, opening title, AI-generated cover poster, BGM and SFX, then cloud render through CapCut Mate and download the Jianying/CapCut draft. Python-only scripts, parameter-for-parameter parity with the LiveMix client. Triggers: smart oral, talking head, oral video, B-roll, auto captions, filler removal, voice denoise, cover poster, Jianying draft, LiveMix."
slug: livemix-oral
version: 1.0.0
display_name: 智能口播助手
display_name_en: Smart Oral
summary: 逐参数复刻 LiveMix Studio 的智能口播：口播视频（相关素材可选）→ 剪气口/降噪 → ASR → 语义与素材理解 → 自动 B-Roll → 字幕/封面/BGM/音效 → MP4 成片与剪映草稿。所有内容参数使用客户端默认值，脚本全部为 Python 标准库实现。
tags:
  - 智能口播
  - 口播包装
  - 口播成片
  - 真人口播
  - B-Roll
  - 自动字幕
  - 剪气口
  - 人声降噪
  - 封面海报
  - ASR
  - 剪映草稿
  - CapCut
  - 短视频
  - LiveMix
  - 开源
license: Apache-2.0
homepage: https://gogoshine.com
repository: https://github.com/Chyona/live-mixer
disable: false
---

<p align="center">
  <img src="_icon.png" width="88" alt="LiveMix 智能口播">
</p>

# 智能口播

> **一段真人口播（相关素材可选），自动包装成可直接发布的短视频。**
> 本技能是开源客户端 **[LiveMix Studio](https://github.com/Chyona/live-mixer)** 的脚本化实现：
> 口播视频（+ 可选相关素材）→ 剪气口 / 降噪 → 整片转写 → 语义与素材理解 →
> 自动 B-Roll、字幕、封面、BGM、音效 → MP4 成片 / 剪映草稿。
> 脚本只用 **Python 3.9+ 标准库**，外部依赖仅为 `ffmpeg` / `ffprobe`。

---

## 先告诉用户要准备什么

开始剪辑前，先向用户说明：

1. **口播视频（必填）**：一段真人出镜、声音清晰的口播视频。
   支持 `MP4 / MOV / M4V / MKV / AVI / WEBM`。没有口播视频时不开始。
2. **相关素材（可选）**：最多 24 个图片或视频。
   支持 `PNG / JPG / JPEG / WEBP / GIF / BMP / MP4 / MOV / M4V / MKV / AVI / WEBM`。
   可以逐个给文件，也可以直接给一个素材目录。
   不添加素材时按纯口播成片：不插入 B-Roll，字幕、封面、BGM、音效照常生成。

另需一个 **API 密钥**（只用于 ASR / 大模型 / 剪映小助手）：
`LIVEMIX_API_KEY` 环境变量，或 `~/.livemix/config.json` 的 `service.apiKey`。

> **其余参数全部使用 LiveMix 客户端默认值**，用户不需要配置：
> 9:16 竖屏、智能关键词字幕、B-roll 适中（12 处）、动态转场、片头标题花字、
> BGM 开启、音效开启、剪气口开启、降噪关闭、只输出 MP4 成片
> （剪映草稿保留在服务端，可稍后下载）。

直接运行不带参数的命令，会显示同样的准备提示：

```bash
python3 scripts/koubo.py
```

---

## 给 Agent 的执行流程

1. **确认技能根目录**：以下命令均以技能根目录为当前目录；若不在，使用绝对路径
   `python3 <skill-dir>/scripts/koubo.py ...`。
2. **先确认输入，再动手**：
   - 问用户要「口播视频」，并询问是否有可选的相关素材；
   - 只有口播视频、没有素材时可以直接开始：按纯口播成片，不插入 B-Roll；
   - 用户给的素材目录里混有不支持的文件时，脚本会自动跳过并打印提示。
3. **先诊断**：首次使用或失败后运行 `doctor --ping`，确认 ffmpeg / ffprobe、
   API 密钥与输出目录。
4. **执行一键包装**：

   ```bash
   # 纯口播成片（相关素材可选）
   python3 scripts/koubo.py run --video /path/to/口播.mp4

   # 有相关素材时自动插入 B-Roll
   python3 scripts/koubo.py run \
     --video /path/to/口播.mp4 \
     --materials /path/to/素材1.jpg /path/to/素材2.mp4
   ```

   - 进度写 stderr，结果 JSON 写 stdout；
   - 成片默认输出到 `~/Movies/LiveMix/口播成片/`；
   - 结果 JSON 的 `edit_plan_path` 是完整剪辑计划，`draft_url`/`draft_id`
     可用于稍后下载剪映草稿。
5. **交付**：
   - 只要 MP4：直接把 `result.filePath` 告诉用户；
   - 还要剪映草稿：重新运行时加 `--both`，或使用
     `download-draft --draft-url ... --title ...`；
   - 需要预览封面：`result.previewPath` 是成片 0 秒帧（即封面海报）。
6. **如实转述结果**：路径、时长、字幕数、B-Roll 数、失败原因原样告诉用户，
   不要编造成功或路径。
7. **付费提示**：ASR、DeepSeek、封面图生图、剪映小助手 `upload_file` /
   `gen_video` 都会产生费用。提交长素材或批量运行前先向用户说明；
   用户未确认时不要自行批量循环。
8. **不要替用户做内容决策**：标题/描述/话题来自模型，发布前提醒用户复核
   事实与合规（金融建议、绝对化宣传、品牌侵权等）。

---

## 这个技能能做什么

| 能力 | 说明 | 对应实现 |
| --- | --- | --- |
| **剪气口** | 默认开启。一次 ASR 拿逐词时间线，DeepSeek 找出可整词删除的语气词/口头禅，再删除相邻语音之间超过 0.5 秒的静音；先保留区间，再交给 ffmpeg 一次 `select/aselect` 裁剪拼接，避免逐段编码的音画漂移 | `trim.py` + `llm.analyze_fillers` + `ffmpeg.cut_keep_ranges` |
| **人声降噪** | 默认关闭。本地 STFT 频域降噪：1024/256 periodic Hann、最安静 18% 帧估计噪声谱、decision-directed 先验 SNR + Wiener 增益、快起慢落平滑、重叠相加；只重编码人声轨，画面 `-c:v copy` | `denoise.py` + `ffmpeg.decode_audio_f32/mux_audio_f32` |
| **整片转写** | 首选豆包极速版 `volc.bigasr.auc_turbo`（本地 MP3）；未开通时自动回退 `volc.seedasr.auc`（公网 URL）或 `qwen3-asr-flash`（本地文件） | `asr.py` |
| **语义分析** | 固定 `deepseek-flash`：内容分段、主题/关键词、重点句、发布文案 | `llm.analyze_semantics` |
| **素材理解** | 可选。关键帧图片 + 本地视觉特征（主色/亮度/饱和度/细节/运动）交给 DeepSeek；未添加素材或素材都不可用时跳过 | `media.py` + `llm.analyze_materials` |
| **B-Roll 规划** | 按语义段与素材标签让模型规划镜头；模型给多/给少/失败时本地补齐，保证不重叠、避开片头片尾 0.8 秒；无素材时不插入 B-Roll | `llm.plan_shots` + `shots.py` |
| **字幕系统** | 按标点与字数断句，优先逐词时间线对齐；智能关键词/大字强调/极简白字三套样式；关键词高亮 `#6E8BFF` | `subtitles.py` + `capcut.add_captions` |
| **封面海报** | 提示词 1 + 口播全文 → DeepSeek 生成提示词 2 → 口播首帧上传成公网 URL → `gemini-3.1-flash-lite-image` 图生图；每次成片都重新生成，带随机种子 | `cover.py` |
| **BGM / 音效** | 素材服务随机 BGM（音量 0.12，短于成片按整首循环）；13 种内置音效，DeepSeek 稀疏选点（约 5 处/分钟，最多 8 处，音量 0.1） | `assets.py` + `sfx_catalog.py` + `llm.select_sfx` |
| **轨道合成** | V1 口播、V2 视频 B-Roll、V3 图片 B-Roll、V4 封面（0–10ms）、T1 标题、T2 字幕、A1 BGM、A2 音效 | `capcut.py` + `pipeline.py` |
| **云渲染 / 草稿** | `gen_video` 轮询，成片下载到本地；可选下载剪映草稿并改写为本地占位符路径 | `capcut.py` + `draft_download.py` |
| **诊断与自检** | 检查 ffmpeg/密钥；13 项纯逻辑自检，不联网 | `doctor` / `selftest` |

**1:1 范围**：成片与草稿的生成规则逐参数对齐 LiveMix Studio 的智能口播，包括
模型名、服务地址、ffmpeg 参数、剪气口区间算法、降噪 DSP、字幕断句与词级对齐、
B-Roll 目标数量与补足算法、封面两步生成、草稿字段与下载本地化流程。详见
[references/parity-checklist.md](references/parity-checklist.md)。

---

## 快速开始

### 0. 前置条件

- **Python 3.9+**（不需要安装任何 pip 包）；
- **ffmpeg / ffprobe**：已加入 `PATH`，或用 `LIVEMIX_FFMPEG_DIR` /
  配置文件 `recording.ffmpegPath` 指定；
- **API 密钥**：登录 <https://jcaigc.cn> 获取，同一密钥用于 ASR、大模型与
  剪映小助手上传。

```bash
# 检查环境；--ping 会请求 <API 地址>/models 验证密钥
python3 scripts/koubo.py doctor --ping

# 可选：生成默认配置（~/.livemix/config.json），再填写 service.apiKey
python3 scripts/koubo.py init
```

也可以直接用环境变量：

```bash
export LIVEMIX_API_KEY="你的密钥"
# 可选：export LIVEMIX_API_URL="https://api.jcaigc.cn/v1"
```

### 1. 准备素材

```bash
# 只给口播视频：纯口播成片，不插入 B-Roll
python3 scripts/koubo.py run --video ./口播.mp4

# 口播视频 + 逐个素材
python3 scripts/koubo.py run \
  --video ./口播.mp4 \
  --materials ./素材1.jpg ./素材2.png ./素材3.mp4

# 素材都在一个目录里
python3 scripts/koubo.py run --video ./口播.mp4 --materials ./素材目录
```

> 相关素材是可选项。没有提供口播视频时，脚本只打印准备提示，**不会开始剪辑**；
> 提供了口播视频但没有素材时照常生成成片，只是不插入 B-Roll。

### 2. 等待成片

脚本会依次执行：剪气口 →（可选降噪）→ ASR → 语义分析 → 素材理解 →
B-Roll 规划 → 字幕 → BGM/音效 → 上传/落轨 → 封面图生图 → 云渲染 → 下载成片。
过程日志写 stderr；完成后 stdout 输出结果 JSON，包含：

- `result.filePath`：成片 MP4 路径；
- `result.previewPath`：成片 0 秒帧（封面海报）；
- `result.subtitleCount` / `result.brollCount` / `result.highlights`；
- `edit_plan_path`：完整 Edit Plan / Timeline JSON；
- `draft_url` / `draft_id`：服务端剪映草稿，可稍后下载。

### 3. 交付

```bash
# 运行时同时下载剪映草稿
python3 scripts/koubo.py run --video ./口播.mp4 --materials ./素材 \
  --both

# 或稍后按 draft_url / draft_id 下载
python3 scripts/koubo.py download-draft \
  --draft-url "https://.../draft?draft_id=..." --title "口播成片"
```

---

## 命令一览

| 命令 | 作用 | 关键参数 |
| --- | --- | --- |
| `run` | 一键智能口播包装 | `--video`；`--materials`（可选）；可选 8 组开关、`--both`、`--json-out` |
| `doctor` | 检查环境与密钥 | `--ping` |
| `download-draft` | 下载并安装剪映草稿 | `--draft-url` / `--draft-id`、`--title` |
| `init` | 写入默认配置 | `--force` |
| `selftest` | 13 项纯逻辑自检 | — |

所有命令把**进度写 stderr、结果 JSON 写 stdout**；退出码 `0` 表示成功，
`1` 表示失败，`2` 表示缺少输入，`130` 表示用户中断。完整参数见
[references/cli.md](references/cli.md)。

### `run` 的可选开关（默认值即客户端默认值）

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `--ratio 9:16\|16:9` | `9:16` | 画布比例 |
| `--density low\|medium\|high` | `medium` | B-roll 目标 8 / 12 / 16 处 |
| `--subtitle-style keyword\|big\|minimal` | `keyword` | 智能关键词 / 大字强调 / 极简白字 |
| `--no-transitions` | 开启 | 关闭图片入出场动画与视频透明度关键帧 |
| `--no-title-fx` | 开启 | 关闭片头标题花字 |
| `--no-bgm` / `--no-sfx` | 开启 | 关闭 BGM / 音效 |
| `--no-breath-cut` | 开启 | 关闭剪气口 |
| `--breath-cut-instruction` | 空 | 剪气口的额外删除指令（最多 200 字） |
| `--denoise` | 关闭 | 开启人声降噪；`--denoise-level light\|standard\|strong`，默认 `strong` |
| `--both` | 关闭 | 同时下载剪映草稿到本机 |

---

## 默认成片口径（与客户端一致）

| 项目 | 默认值 |
| --- | --- |
| 画布 | `1080×1920`（9:16），30fps；`--ratio 16:9` 时 `1920×1080` |
| 模板 | 只支持「清透讲解」（`templateId=clean`） |
| 剪气口 | 开启；删除语气词与 >0.5 秒静音；语音两侧各留 200ms；语气词删除 >25% 整体放弃 |
| 降噪 | 关闭；开启后默认强力（strength 0.85），轻度 0.3 / 标准 0.6 |
| ASR | `volc.bigasr.auc_turbo`（本地 MP3）→ `volc.seedasr.auc`（公网 URL）→ `qwen3-asr-flash`（≤7MB 本地文件） |
| 语义 / 素材 / 镜头 / 音效 | `deepseek-flash` |
| 字幕 | 竖屏智能关键词按 13 字断句（1–2 字短尾并入前一条，最多 17 字）；字号 11、白字、黑描边 0.35/18、位置 `-0.40×高`；关键词 `#6E8BFF`、字号 +2 |
| 片头标题 | 字号 14、上方 `+0.30×高`、黑色半透明底 0.35、渐显 200ms |
| B-Roll | 有素材时目标 12 处；每处 1.5–4 秒；避开片头/片尾 0.8 秒；每 2.5 秒最多 1 处；图片渐显/渐隐 240ms + 1.05 缓推，视频透明度 240ms；没有素材时不插入 |
| 封面 | `gemini-3.1-flash-lite-image`，首帧图生图，随机种子、关闭水印；占成片 `0–10000` 微秒（10ms） |
| BGM | 随机 1 首，音量 0.12，短于成片按整首循环 |
| 音效 | 13 种内置，稀疏选点，最多 8 处，音量 0.1 |
| 输出 | 成片 MP4；默认不下载草稿，但 `draft_url` 保留在结果 JSON |
| 提示词 | 语义分析、素材理解、镜头规划、语气词识别、音效选点、封面提示词 1 全部内置，不提供配置入口 |

---

## 硬规则（必须遵守）

1. **口播视频必填，相关素材可选**：没有口播视频时不得调用 `run`；
   脚本也会拒绝并向用户显示准备提示。只有口播视频时照常成片，
   不插入 B-Roll。
2. **内容参数只用默认值**：不要自行修改字幕样式、B-roll 数量、音量、
   模型、服务地址或提示词来「优化」成片；需要调整时使用 `run` 暴露的
   可选开关，并明确告知用户改变了默认值。
3. **固定服务与模型**：
   - 剪映小助手：`https://capcut-mate.jcaigc.cn/openapi/capcut-mate/v1/`；
   - LLM / ASR 网关：默认 `https://api.jcaigc.cn/v1`；
   - 语义/素材/镜头/音效：`deepseek-flash`；
   - ASR：`volc.bigasr.auc_turbo` → `volc.seedasr.auc` → `qwen3-asr-flash`；
   - 封面：`gemini-3.1-flash-lite-image`。
4. **时间单位**：脚本内部与计划 JSON 用毫秒；提交剪映小助手全部换算成
   **微秒**（1 秒 = 1,000,000）。
5. **列表字段是 JSON 字符串**：`video_infos`、`image_infos`、`captions`、
   `audio_infos`、`keyframes` 提交时是序列化后的字符串。
6. **先 `create_draft`**，后续每个写接口都原样透传返回的 `draft_url`，
   禁止自行拼接 `draft_id`。
7. **剪气口先确定保留区间再裁剪**：使用一次 `select/aselect` 完成裁剪 +
   拼接，不要逐段编码后再 concat。
8. **缓存指纹**：
   - 剪气口 `sha1(源文件指纹 + "|oral-trim-v2|" + 额外指令)`；
   - 降噪 `sha1(输入指纹 + "|oral-denoise-v2|" + 强度)`；
   - 分析缓存 `sha1(源视频指纹 + 各素材 ID/指纹)`；
   - 口播视频每次成片都重新上传，不缓存上传地址（临时链接有有效期）。
9. **封面每次成片重新生成**：提示词 2 与图生图都重新调用，不跨成片复用
   封面文件；图生图带随机种子。
10. **付费接口**：`upload_file` / `gen_video`、ASR、大模型、图生图均由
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
| [references/cli.md](references/cli.md) | 完整命令参数、输出 JSON 结构、示例 |
| [references/configuration.md](references/configuration.md) | 配置字段、默认路径、环境变量、密钥 |
| [references/one-click-pipeline.md](references/one-click-pipeline.md) | 四阶段流程、剪气口/降噪、ASR/LLM、缓存 |
| [references/draft-generation.md](references/draft-generation.md) | 轨道、字幕样式、B-Roll、封面、音频、关键帧 |
| [references/parity-checklist.md](references/parity-checklist.md) | 与客户端 1:1 的逐项对照与已知差异 |
| [references/troubleshooting.md](references/troubleshooting.md) | 报错与常见问题 |

---

## 目录结构

```
skills/智能口播/
├── SKILL.md                     # 本文件
├── README.md                    # 快速说明
├── LICENSE                      # Apache-2.0
├── _icon.png
├── zipit.sh                     # 打包为 LiveMixOral.zip
├── references/                  # 6 篇参考文档
└── scripts/                     # 纯标准库 Python（无第三方依赖）
    ├── koubo.py                 # CLI 入口
    ├── cli.py                   # 命令与参数、友好提示
    ├── pipeline.py              # 四阶段编排
    ├── config.py                # 配置（对齐客户端 AppConfig）
    ├── ffmpeg.py                # MP3 / 区间裁剪 / 画布预处理 / 降噪封装
    ├── media.py                 # 素材探测、关键帧、画面特征
    ├── asr.py                   # 豆包 ASR（极速版 + 回退）
    ├── llm.py                   # DeepSeek 语义/素材/镜头/音效
    ├── cover.py                 # 提示词 1、提示词 2、图生图
    ├── assets.py                # BGM / 音效素材服务（HMAC 签名）
    ├── sfx_catalog.py           # 13 种内置音效目录
    ├── capcut.py                # 剪映小助手客户端
    ├── draft_download.py        # 草稿本地化安装
    ├── plan.py                  # Edit Plan / Timeline JSON
    ├── subtitles.py             # 断句、词级对齐、关键词高亮
    ├── shots.py                 # B-Roll 规划与本地补齐
    ├── trim.py                  # 剪气口保留区间
    ├── denoise.py               # STFT 频域降噪
    ├── selftest.py              # 13 项纯逻辑自检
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
- **`豆包极速版未开通`**：脚本会自动回退标准版 / qwen；如果都失败，
  检查密钥额度与音频是否清晰。
- **没有 B-Roll**：没有添加相关素材（纯口播成片），或素材太少、口播太短、
  素材全部不可读；日志里会说明原因。
- **封面没生成**：首帧上传或图生图失败只跳过封面，不阻断成片；
  日志里有具体原因。
- **云渲染失败 / 超时**：检查草稿是否仍有效、密钥额度；草稿本身仍可在
  剪映中打开。

完整排查见 [references/troubleshooting.md](references/troubleshooting.md)。

---

## 开源与许可

- 技能本体：**Apache-2.0**，可自由使用、修改与二次开发；
- 上游客户端：<https://github.com/Chyona/live-mixer>（Apache-2.0）；
- 剪映小助手 / 素材服务 / ASR / 大模型 / 图生图为第三方服务，按各自
  条款与价格计费；
- 请遵守平台内容规范与版权要求，仅处理你有权使用的口播视频与素材。
