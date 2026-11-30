# 一键口播包装全流程

对应 LiveMix/src/oral/OralPipelineService.cpp。一次 `run` 依次执行：

```text
剪气口（默认） → 降噪（可选）
→ 理解口播（ASR + 语义分析）
→ 匹配素材（本地特征 + 大模型理解 + B-Roll 规划）
→ 智能包装（字幕/音频计划 + 上传/落轨 + 封面）
→ 渲染成片（云渲染 + 下载 + 预览帧）
```

四个阶段在客户端里的名称是：**理解口播 / 匹配素材 / 智能包装 / 渲染成片**。

---

## 1. 人声处理

### 1.1 剪气口（默认开启）

输入：口播原片。输出：一条连续的剪口视频（没有需要删除的内容时直接用原片）。

1. 提取 16kHz 单声道 MP3（与源视频等长，`aresample=async=1:first_pts=0,apad`，
   偏差 >500ms 视为失败）。
2. ASR 首选 `volc.bigasr.auc_turbo`；未开通时回退标准版 / qwen。
3. 用 ASR 时间线把识别结果钳制到视频时长。
4. 内置提示词让 `deepseek-flash` 输出可整词删除的语气词区间（全局词序号闭区间）：
   - 可删：嗯/啊/呃/额/哦/唔/唉/诶/呀/哎呀/哎/哈/咦；纯填充口头禅
     （这个/那个/就是/然后/其实/怎么说/你知道吗/对吧/对不对/是吧，限删除后通顺）；
     结巴与重复起音（「我我」「这个这个」只保留最后一个完整词）；
   - 不删：承载信息的词、实际连接词、表示肯定/否定/回应的语气词；
   - 拿不准就不删；一次最多 300 处；没有逐词时间线时跳过语气词识别。
   - 额外删除指令（≤200 字）追加到提示词，参与缓存指纹。
5. 本地计算删除区间：
   - 语音区间优先取逐词时间线，缺失时退整句；
   - 相邻语音间隔 > **500ms** 视为静音；静音两端各保留 **200ms**；
   - 删除语气词时向相邻短间隙延伸 **80ms**，但不越过相邻词语音；
   - 小于 **120ms** 的保留碎片并入删除；
   - 语气词删除总量 > 总时长 **25%** 时整体放弃语气词删除（保留静音裁剪）。
6. 保留区间不足 500ms 时放弃裁剪。
7. 一次 ffmpeg `select/aselect` 完成裁剪 + 拼接：
   `[0:v:0]select='gte(t,a)*lt(t,b)+…',setpts=N/FRAME_RATE/TB[v]`
   `[0:a:0]aselect='…',asetpts=N/SR/TB[a]`，H.264 veryfast crf20 + AAC 128k。
8. 缓存：`cache/oral/trim/trim_<sha1>.mp4`，指纹
   `sha1(源文件绝对路径|大小|修改时间 + "|oral-trim-v2|" + 额外指令)`；
   旁边 `.trim.json` 保存删除统计。
9. 裁剪失败 / 结果无法读取 / 写入缓存失败：记录日志并回退原片，不阻断成片。
10. 没有实际删除时，理解阶段直接复用这次 ASR；有删除时对剪口视频重新识别。

### 1.2 降噪（默认关闭）

- 三档映射到 strength：轻度 0.3 / 标准 0.6 / 强力 0.85。
- 本地 STFT 频域降噪（`denoise.py`）：
  - 帧长 1024、帧移 256、periodic Hann；
  - 先逐帧算总能量，取最安静 **18%** 的帧（跳过能量恰为 0 的数字静音帧）
    做逐 bin 平均，乘 1.15 偏置，再做 3 点频率平滑；
  - 逐帧 `decision-directed` 先验 SNR（α=0.98）+ Wiener 增益；
    过减因子 `0.8 + 2.6×strength`，增益下限 `12 + 16×strength` dB；
  - 增益 3 点平滑，快起慢落（上升直接跟随，下降 `0.55×旧 + 0.45×新`）；
  - 共轭对称后 ISTFT 重叠相加，按窗平方和归一化。
- 音轨解码为 f32le → 处理 → 与画面重新封装（`-c:v copy`，AAC 192k）；
  尾部对齐用 `apad,atrim` 在封装阶段完成。
- 缓存：`cache/oral/denoise/denoise_<sha1>.mp4`，指纹
  `sha1(输入指纹 + "|oral-denoise-v2|" + 强度)`。
- 失败只记录日志并回退未降噪人声，不阻断成片。

> 降噪是纯 Python DSP。默认关闭；开启后长视频会明显耗时，建议先短片段试跑。

---

## 2. 理解口播

### 2.1 ASR

| 顺序 | 模型 | 输入 | 触发条件 |
| --- | --- | --- | --- |
| 1 | `volc.bigasr.auc_turbo` | 本地 MP3 multipart `file` | 默认 |
| 2 | `volc.seedasr.auc` | `upload_file` 后的公网 URL `file_url` | 首选错误包含 not granted / not_supported / model_not_supported / resource / permission / forbidden |
| 3 | `qwen3-asr-flash` | 本地文件，≤7MB | 标准版也失败 |

请求字段：`model`、`language=zh`、`response_format=verbose_json`、
`timestamp_granularities[]=word`；超时 35 分钟。

解析：

- `text`、`language`、`duration`（秒→毫秒）；
- `speakers` 与每个 segment 的 speaker / speaker_id / speakerId / spk / channel，
  排序后映射为「说话人 1 / 2 …」；
- 逐句 `segments` 与 `utterances` 都追加（与客户端一致）；
- 逐词 `words[].word|text`、`start/end` 秒→毫秒；
- 句子没有起止时间时用首尾词补齐；仍无时间则 `end=start+1000`；
- 没有分句但有全文时生成一条整段 utterance；
- 完全没有可用内容时报错「语音识别没有返回可用内容…」。

### 2.2 语义分析（deepseek-flash，temperature 0.25）

输入：`## 口播转写` + 总时长 + `[序号] (MM:SS - MM:SS) 句子`，以及说话人列表。

输出并做兜底：

- 标题 2–20 字、描述 ≤120 字、4 个带 `#` 的话题；
- 3–6 个话题、6–12 个关键词（去 `#`、去重、≤18 字、最多 8 个）；
- 语义段：`start/end/title/summary/type/keywords/visualHint`，
  type ∈ hook/pain/point/example/evidence/conclusion/cta/other；
- 重点句：`start/end/text/words`；
- 模型没给分段时生成一个 `0..max(1000,时长)` 的「口播内容」段；
- 标题为空时取首段标题或「口播包装」；描述为空时取全文前 120 字。

随后 `normalizeSemanticTimes`：

- 段落按开始时间排序；
- `start = max(cursor, min(start, 时长-300))`，`end = min(max(start+300,end), 时长)`；
- 重点句 `start` 钳到 `0..时长-100`，`end` 至少 `start+100`。

### 2.3 素材分析

本地阶段（每个素材）：

1. 判断图片/视频：客户端 `kind == 视频`，或后缀
   `mp4/mov/m4v/mkv/webm`；
2. ffprobe 读尺寸与时长；
3. 图片直接用原图；视频抽取 **15% / 50% / 85%** 三帧（640 宽 JPG）；
4. 计算本地视觉特征：
   - 缩放到最长边 64 的 RGB 采样；
   - 亮度、HSV 饱和度、对比度、水平梯度细节密度；
   - 主色：每 4 像素采样一次，颜色按 32 级分桶，取最多的 3 个；
   - 运动量：前两帧每 2 像素的 RGB 平均差 ×3（仅视频）；
5. 初始 `description=文件名`、`role=other`、`quality=60`。

大模型阶段（deepseek-flash，temperature 0.2）：

- 文本清单包含 id / 名称 / 类型 / 尺寸 / 时长 / 主色 / 亮度 / 饱和度 /
  细节密度 / 运动量；
- 每个素材最多 12 张关键帧以 data URL 附带（最长边 ≤512，JPEG 约 72）；
- 模型不支持图片时自动降级为纯文本重试；
- 输出 `description / tags / role / bestFor / quality`；
  role ∈ product/scene/detail/person/text/other；
- 模型漏项保留本地值；描述为空用名称，标签为空用「视频素材/图片素材」，
  quality ≤0 用 60。

### 2.4 B-Roll 规划

目标数量由密度决定：低 8 / 中 12 / 高 16。

1. 大模型按语义段 + 素材标签规划，要求：数量准确、1.5–4 秒、不重叠、
   避开片头/片尾 0.8 秒、相邻镜头不重复素材、视频可给 `sourceIn`；
2. 本地校验每个镜头：
   - 时间钳到安全区，前一镜头后至少 200ms；
   - 时长 1.5–4 秒；
   - 视频 `sourceIn` 不超过素材时长减去镜头时长；
   - 关闭转场时清空，否则空值补「叠化」；
3. 模型给多：均匀抽样到目标数量；
4. 模型给少/没给：本地补齐——
   - 每 2.5 秒最多 1 处；
   - 在最大空隙中间放置，时长 2.2–3.2 秒；
   - 按语义段类型与素材 role/tags/quality 打分选素材，相邻镜头避免同一素材；
   - 语义段是 hook 时用人物镜头，role=detail 用细节镜头，否则切出；
5. 最终保证不重叠、不越界。

### 2.5 字幕系统

- 每条最多字数（竖屏 / 横屏）：
  - 智能关键词 13 / 17；
  - 大字强调 10 / 13；
  - 极简白字 15 / 19。
- 断句：在中英文标点处优先断（连续至少 3 字）；超过最大字数时在下一个
  非标点字符前强制断开。
- 清理：去掉块首标点/空白、去掉块尾标点；1–2 字的尾巴并入前一块
  （合并后最多超 4 字）。
- 时间：把每个词映射到句子文本的字符位置，得到逐字符起止时间；
  优先用块内字符的最早开始与最晚结束；不可用时按字符位置分摊整句时长。
- 关键词高亮（仅智能关键词）：
  - 候选 = 当前语义段关键词 + 全局关键词 + 命中重点句的词；
  - 过滤「这个/那个/然后/就是…」等泛词；
  - 每块最多 2 个命中词；命中重点句时标记 emphasis。
- 最终清理：按开始时间排序、逐条顺延避免重叠、最后一条不越片尾；
  时长 ≤120ms 的块丢弃。
- 片头标题：语义标题（最多 20 字），默认 `0–clamp(时长×0.18, 1800, 2800)ms`。

---

## 3. 智能包装

### 3.1 音频计划

- BGM：素材服务随机 1 首；音量 **0.12**；短于成片时按整首循环铺满；
  时长未知时跳过。
- 音效：
  - 拉取素材服务 sfx 列表（page=1&page_size=100），按 13 个内置
    resource_id 匹配；
  - 大模型从字幕里稀疏选点（1 分钟约 3–5 处，整片最多 8 处），
    类别必须与字幕语义匹配；
  - 同一时间段只保留先出现的音效；超出片尾的丢弃；
  - 模型选得少于 3 处时，给「字幕音效-嘭」在重点句补点，最多 3 处；
  - 仍为空且成片 >1.5 秒时，在 300ms 处补「开篇提示水滴声」；
  - 音量 **0.1**，最多 **8** 处。

### 3.2 Edit Plan

所有分析、镜头、字幕、音频、封面与渲染设置固化为
`cache/oral/plans/plan_<runId>_<ms>.json`。结构：

```json
{
  "version": 1,
  "kind": "livemix.oral.edit_plan",
  "templateId": "clean",
  "createdAt": "2026-01-01T12:00:00",
  "canvas": {"width":1080,"height":1920,"ratio":"9:16","fps":30},
  "durationMs": 123456,
  "outputBoth": false,
  "source": {"path":"...","name":"...","width":1080,"height":1920,"sizeBytes":123},
  "speech": {"text":"...","utterances":[...]},
  "semantics": {"title":"...","segments":[...],"emphasis":[...]},
  "materials": [...],
  "shotPlan": {"density":"medium","targetCount":12,"shots":[...]},
  "subtitles": {"preset":"keyword","titleFx":true,"cues":[...]},
  "audio": {"bgmEnabled":true,"sfxEnabled":true,"bgm":{...},"sfx":[...]},
  "cover": {"prompt":"...","localPath":"...","uploadedUrl":"...","startMs":0,"endMs":10},
  "timeline": {"video":[...],"audio":[...],"text":[...]}
}
```

`timeline` 只描述轨道与时间：V1 口播、V2 视频 B-roll、V3 图片 B-roll、
V4 封面、A1 BGM、A2 音效、T1 标题、T2 字幕。

### 3.3 分析与上传缓存

| 缓存 | 指纹 / 有效期 |
| --- | --- |
| 分析缓存 `analysis_<sha1>.json` | `sha1(源视频指纹 + 各素材 ID/指纹)`，按行排序；关键帧文件缺失即失效 |
| 剪气口 | `sha1(源指纹 + "|oral-trim-v2|" + 额外指令)` |
| 降噪 | `sha1(输入指纹 + "|oral-denoise-v2|" + 强度)` |
| 口播视频上传地址 `source_upload.json` | 源文件指纹相同且 < 6 天；上传失败会重新上传 |
| 封面 | 每次都重新生成，不跨成片复用；文件名只用于区分 |

---

## 4. 合成与渲染

1. `create_draft`（画布宽高）；
2. 上传口播视频 → `add_videos`（V1，音量 1.0，按画布 cover 缩放，限制 0.1–5.0）；
3. B-Roll：
   - 图片：预处理成画布尺寸 JPG，同一素材只上传一次；
   - 视频：每个镜头按 `sourceIn` 截取镜头时长，缩放/裁剪到画布并循环，
     逐镜头上传；
   - 图片轨带渐显/渐隐 240ms，视频轨音量 0；透明度/缩放关键帧在转场开启时写入；
4. 封面：提示词 1 + 口播全文 → 提示词 2 → 首帧上传 → 图生图 → 裁成画布 →
   上传 → `add_images` 覆盖 `0–10ms`；随后把标题与正文起点顺延到 10ms；
5. 字幕：标题花字单独一轨；正文一条轨，关键词与入场动画随预设；
6. 音频：先音效后 BGM；
7. `gen_video` 云渲染，4 秒轮询，最长 30 分钟；完成后取 `video_url` 下载；
8. 若 `outputBoth`：下载剪映草稿到草稿根目录；
9. 抽取成片 0 秒帧作为预览，生成结果 JSON。

失败处理：

- B-Roll 单张图片/单段视频失败只跳过该素材；
- 封面任何一步失败只跳过封面；
- 字幕轨道写入失败视为致命；
- 音效/BGM 写入失败只记录日志；
- 草稿下载失败不影响成片，可稍后重试。
