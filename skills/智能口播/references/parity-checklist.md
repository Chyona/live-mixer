# 与 LiveMix Studio 客户端的 1:1 对照清单

本技能的基准是 LiveMix Studio 客户端（Qt/C++）源码，而不是二手文档。
下表把 `LiveMix/src/oral/` 的实现逐项映射到 Python，便于审计与回归。

## 1. 模块映射

| 客户端（LiveMix/src） | 技能（scripts） | 说明 |
| --- | --- | --- |
| `oral/OralTypes.*` | `plan.py`、各模块字典 | 领域模型与 Edit Plan / Timeline JSON 字段一致 |
| `oral/OralPipelineService.*` | `pipeline.py` | 四阶段编排、缓存、封面、渲染、结果 |
| `oral/OralTrimPlan.*` | `trim.py` | 剪气口保留区间 |
| `media/AudioDenoiser.*` | `denoise.py` | STFT 频域降噪 |
| `oral/OralAsrClient.*` | `asr.py` | 豆包极速版 + 回退 |
| `oral/OralLlmClient.*` | `llm.py` | DeepSeek 语义/素材/镜头/音效 |
| `oral/OralMediaUtils.*` | `media.py` | 探测、关键帧、视觉特征、画布预处理 |
| `oral/OralEditPlanBuilder.*` | `subtitles.py`、`shots.py` | 字幕系统与镜头规划 |
| `oral/OralAudioAssetsClient.*` | `assets.py` | BGM / 音效素材服务（HMAC） |
| `oral/OralSfxCatalog.*` | `sfx_catalog.py` | 13 种内置音效 |
| `oral/OralCoverPrompts.*` | `cover.py` | 内置提示词 1 |
| `oral/OralCoverClient.*` | `cover.py` | 提示词 2 + 图生图 |
| `oral/OralCapCutClient.*` | `capcut.py`、`draft_download.py` | 剪映小助手接口与草稿下载 |
| `media/FfmpegUtils.*` | `ffmpeg.py` | MP3、区间裁剪、画布预处理、降噪封装 |
| `media/MediaProbe.*`、`FfmpegLocator.*` | `probe.py`、`locator.py` | 探测与定位 |
| `api/HttpClient.*` | `http_client.py` | urllib 同步 HTTP |
| `core/AppConfig.*`、`ServiceEndpoints.*` | `config.py`、`capcut.py`、`assets.py` | 配置与服务地址 |
| `pages/OralPage.*`（默认值） | `cli.py`、`config.py` | 默认参数与目录 |
| `ui/*` | `cli.py` | 命令行替代界面与过程页 |

## 2. 逐项一致性

### 2.1 默认值

- [x] 模板 `clean`（清透讲解）；
- [x] 字幕 `keyword`（智能关键词）；
- [x] 密度 `medium`（12 处）；
- [x] 转场、片头标题、BGM、音效开启；
- [x] 剪气口开启、降噪关闭（开启时默认强力）；
- [x] 比例 `9:16`，画布 1080×1920，30fps；
- [x] `outputBoth=false`：只输出 MP4，草稿保留在服务端；
- [x] 成片目录 `<Movies>/LiveMix/口播成片`；
- [x] 缓存目录 `CacheLocation/oral`；
- [x] 草稿根目录 `storage.draftDir` 或 `<Movies>/LiveMix/CapDraft`。

### 2.2 人声处理

- [x] 剪气口 ASR → 提示词识别语气词 → 本地区间计算 → 一次 `select/aselect`；
- [x] 静音阈值 500ms、语音两侧 200ms、语气词延伸 80ms、最小保留 120ms、
      误删阈值 25%；
- [x] 缓存指纹 `源指纹|oral-trim-v2|额外指令`；
- [x] 无变化时复用 ASR；有裁剪时重新识别；
- [x] 裁剪失败回退原片；
- [x] 降噪 STFT 1024/256、最安静 18% 帧、跳过数字静音帧、3 点平滑、
      decision-directed + Wiener、快起慢落、ISTFT 窗平方和归一化；
- [x] 三档 strength 0.3 / 0.6 / 0.85；
- [x] 只重编码音轨、画面 copy、`apad,atrim` 尾部对齐；
- [x] 降噪缓存指纹 `输入指纹|oral-denoise-v2|强度`；
- [x] 降噪失败回退未降噪人声。

### 2.3 ASR / LLM

- [x] 首选 `volc.bigasr.auc_turbo`，回退 `volc.seedasr.auc` /
      `qwen3-asr-flash`；
- [x] 回退触发条件与错误关键词一致；
- [x] multipart 字段、`verbose_json`、逐词时间线、35 分钟超时；
- [x] 分句/说话人/逐词解析与默认时间补齐；
- [x] `deepseek-flash`、temperature 0.25 / 0.2 / 0.4 / 0.3 / 0.2 / 0.6；
- [x] 语义提示词、素材提示词、镜头提示词、语气词提示词、音效提示词逐字一致；
- [x] JSON 解析兼容 Markdown 围栏与前后解释；失败用严格提示重试一次；
- [x] 429/5xx/网络重试次数与退避一致；
- [x] 标签去 `#`、去重、≤18 字、最多 8 个；
- [x] 素材关键帧最多 12 张、最长边 512、JPEG；
- [x] 模型不支持图片时降级纯文本。

### 2.4 镜头 / 字幕

- [x] 相关素材可选：无素材或素材都不可用时跳过素材理解与 B-Roll，
      分析缓存可只含 ASR / 语义；
- [x] B-roll 目标 8 / 12 / 16；
- [x] 每 2.5 秒最多 1 处、片头片尾 0.8 秒安全区、镜头 1.5–4 秒、间隔 200ms；
- [x] 模型给多均匀抽样、给少本地补齐；
- [x] 素材打分：quality/2 + 标签匹配 18 + 段落类型亲和 + 轮换；
- [x] 字幕最大字数 13/17、10/13、15/19；
- [x] 标点断句、强制断行、1–2 字尾巴合并；
- [x] 逐词时间对齐、比例兜底、重叠顺延、120ms 过滤；
- [x] 关键词高亮最多 2 个、泛词过滤；
- [x] 标题 20 字、时长 clamp(0.18×时长, 1800, 2800)。

### 2.5 音频 / 封面

- [x] BGM 随机、音量 0.12、整首循环；
- [x] 音效 13 种、最多 8 处、音量 0.1、重叠去重、重点句/片头兜底；
- [x] 封面提示词 1 逐字一致；
- [x] 提示词 2 用 `deepseek-flash`、temperature 0.6、提取主版本；
- [x] 首帧先上传公网 URL，再图生图；
- [x] `gemini-3.1-flash-lite-image`、随机 seed、`watermark=false`、
      502/503 重试一次、504 不重试；
- [x] 封面占 `0–10ms`，标题/正文顺延；
- [x] 封面每次成片重新生成，不跨成片复用。

### 2.6 合成 / 渲染 / 草稿

- [x] `create_draft` → 上传 → V1/V2/V3/V4/T1/T2/A1/A2；
- [x] 口播 V1 音量 1.0、cover 缩放 clamp 0.1–5.0；
- [x] B-roll 视频音量 0、逐镜头截取、素材循环；
- [x] 图片渐显/渐隐 240ms、视频透明度关键帧 240ms、图片 1.0→1.05；
- [x] 字幕样式字号/描边/位置/动画/关键词颜色/字号 +2；
- [x] 片头标题样式与背景信息；
- [x] 音效先写、BGM 后写；
- [x] `gen_video` 4 秒轮询、30 分钟超时、完成后再取一次 `video_url`；
- [x] 草稿下载 `.livemix-oral-staging`、占位符路径、`material_save_mode=1`、
      `draft_meta_info.json` 本地化、BOM 提示文件、原子发布；
- [x] 成片 0 秒帧预览；
- [x] 结果 JSON 字段与 `oralResultToJson` 一致；
- [x] Edit Plan / Timeline JSON 字段与 `OralTypes.cpp` 一致。

## 3. 已知差异（不影响成片/草稿可用性）

| 差异 | 说明 |
| --- | --- |
| 界面 | 客户端有过程页、结果页、实时预览；技能用 stderr 日志与 stdout JSON。业务逻辑一致。 |
| 结果历史 | 客户端把结果写入本地历史并可在结果页重新包装；技能输出结果 JSON 与剪辑计划文件，重新运行即重新包装。 |
| 随机序列 | 客户端用 `QRandomGenerator`，技能用系统随机源；分布与取值规则相同，具体抽取结果不同。 |
| 本地素材文件名 6 位防重名后缀 | 客户端用 Qt `qHash`；技能用 SHA-256 前 6 位。同一 URL 稳定、不重名；草稿内相对路径与播放不受影响。 |
| 图片缩放/JPEG 质量 | 客户端用 QImage SmoothTransformation + JPG 92；技能用 ffmpeg `scale/crop` + qscale 2。缩放算法与质量略有差异，画布尺寸与构图一致。 |
| 字符长度 | Qt 按 UTF-16 code unit，Python 按 Unicode code point；中文/常见文本一致，emoji 等增补平面字符的极端断句可能不同。 |
| 降噪浮点细节 | 同为 1024 点 radix-2 FFT 与同一套增益公式；Python 浮点运算顺序与 C++ 可能不同，输出存在极小数值差异。 |
| 进程模型 | 客户端在工作线程运行并可取消；技能是同步 CLI，Ctrl+C 退出。 |
| 上传重试 | 口播视频、B-roll、封面与 BGM/音效每次成片都重新上传/重新通过 AK/SK 获取地址，不复用旧链接。 |
| 抖音/素材服务变化 | 服务端接口变化时两者都需要同步更新；技能不包含直播录制/选片等其它业务。 |

## 4. 回归建议

1. 修改任何提示词、模型名、ffmpeg 参数或区间算法时，同步递增缓存版本号
   （`oral-trim-v2` / `oral-denoise-v2`），否则旧缓存会掩盖差异；
2. 运行 `python3 scripts/koubo.py selftest` 覆盖纯逻辑；
3. 用同一段口播 + 同一组素材分别跑客户端与技能，对比：
   - `plan_*.json` 的字幕条数、B-roll 时间窗、音频 Cue；
   - 草稿轨道与样式字段；
   - 成片首帧、封面、字幕位置。
