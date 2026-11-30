# 成片与剪映草稿生成规则

对应 LiveMix/src/oral/OralCapCutClient.cpp 与 `OralPipelineService` 的合成部分。
所有时间提交给剪映小助手时统一为**微秒**；计划 JSON 内部为毫秒。

## 1. 轨道结构

| 轨 | 内容 | 关键参数 |
| --- | --- | --- |
| V1 | 口播视频（剪气口后的连续视频；未剪除时为原片） | 音量 1.0，起点 0，终点 = 成片时长；`scale = clamp(coverScale, 0.1, 5.0)` |
| V2 | 视频 B-Roll | 音量 0；每镜头按 `sourceIn` 截取并预处理到画布尺寸；转场开启时透明度关键帧 240ms |
| V3 | 图片 B-Roll | 预处理成画布尺寸 JPG；转场开启时渐显/渐隐 240ms + 1.0→1.05 缓推 |
| V4 | 封面海报 | 压在最上层，覆盖 `0–10000` 微秒（10ms） |
| T1 | 片头标题花字 | 单独文本轨，从片头开始；封面写入后起点顺延到 10ms |
| T2 | 正文关键词字幕 | 一条轨；关键词用 `|` 分隔 |
| A1 | BGM | 音量 0.12；短于成片按整首循环 |
| A2 | 音效 | 音量 0.1；最多 8 处 |

`coverScale = max(canvasW / sourceW, canvasH / sourceH)`，即等比铺满画布。

---

## 2. 剪映小助手接口

基地址 `https://capcut-mate.jcaigc.cn`，前缀 `/openapi/capcut-mate/v1`。
业务错误同样以 HTTP 200 返回，真实结果看 `code`（0 为成功）。

### 2.1 `create_draft`

```json
{"width": 1080, "height": 1920}
```

返回 `draft_url`（含 `draft_id` 查询参数），后续写接口原样透传。

### 2.2 `upload_file`

multipart：字段 `apiKey` + 文件字段 `file`。返回 `url`。
单文件上限 500MB。口播视频、B-Roll、封面参考图、封面海报、ASR 音频都走这个接口。

### 2.3 `add_videos`

```json
{
  "draft_url": "...",
  "video_infos": "[{\"video_url\":\"...\",\"width\":1080,\"height\":1920,
    \"start\":0,\"end\":3000000,\"duration\":3000000,\"volume\":1.0}]",
  "scale_x": 1.5,
  "scale_y": 1.5,
  "alpha": 1.0,
  "transform_x": 0,
  "transform_y": 0
}
```

- `video_infos` 是 **JSON 字符串**；
- 可选 `transition` / `transition_duration`（本技能口播轨不设置视频转场，
  改用关键帧做淡入淡出）；
- 返回 `segment_ids`，用于写关键帧。

### 2.4 `add_images`

```json
{
  "draft_url": "...",
  "image_infos": "[{\"image_url\":\"...\",\"width\":1080,\"height\":1920,
    \"start\":0,\"end\":3000000,\"in_animation\":\"渐显\",
    \"in_animation_duration\":240000,\"out_animation\":\"渐隐\",
    \"out_animation_duration\":240000}]",
  "scale_x": 1.0,
  "scale_y": 1.0,
  "transform_x": 0,
  "transform_y": 0,
  "alpha": 1.0
}
```

### 2.5 `add_captions`

```json
{
  "draft_url": "...",
  "captions": "[{\"start\":0,\"end\":1200000,\"text\":\"字幕\",
    \"keyword\":\"关键词|卖点\",\"keyword_color\":\"#6E8BFF\",
    \"keyword_font_size\":13,\"in_animation\":\"渐显\",
    \"in_animation_duration\":160000}]",
  "text_color": "#FFFFFF",
  "border_color": "#000000",
  "border_alpha": 0.35,
  "border_width": 18.0,
  "alignment": 1,
  "font_size": 11,
  "transform_x": 0,
  "transform_y": -768,
  "bold": false,
  "has_shadow": true,
  "font": "抖音美好体"
}
```

片头标题额外带 `has_background=true` 与 `background_info`：

```json
{
  "background_color": "#000000",
  "background_style": 1,
  "background_alpha": 0.35,
  "background_round_radius": 0.12,
  "background_height": 0.18,
  "background_width": 0.18
}
```

### 2.6 `add_audios`

```json
{
  "draft_url": "...",
  "audio_infos": "[{\"audio_url\":\"...\",\"start\":0,\"end\":1200000,
    \"duration\":800000,\"volume\":0.1}]"
}
```

BGM 与音效分别调用；先音效后 BGM，保证混音顺序。

### 2.7 `add_keyframes`

```json
{
  "draft_url": "...",
  "keyframes": "[{\"segment_id\":\"...\",\"property\":\"KFTypeAlpha\",
    \"offset\":0,\"value\":0.0}]"
}
```

`offset` 是片段内绝对偏移（微秒）。属性：
`KFTypeAlpha`、`KFTypeScaleX`、`KFTypeScaleY`。

### 2.8 `gen_video` / `gen_video_status`

```json
{"draft_url": "...", "apiKey": "..."}
{"draft_url": "..."}
```

状态：`pending / processing / completed / failed`，字段
`status / progress / video_url / error_message`。轮询间隔 4 秒，最长 30 分钟。

### 2.9 `get_draft`

`GET /openapi/capcut-mate/v1/get_draft?draft_id=...` → `files[]`。

---

## 3. 字幕样式（与客户端逐参数一致）

公共：字体 `抖音美好体`、白色文字、对齐 1（居中）、阴影开启、
关键词颜色 `#6E8BFF`。

| 预设 | 字号 | 描边 | 位置 transform_y | 其他 |
| --- | --- | --- | --- | --- |
| 智能关键词 | 11 | 黑 `#000000`，alpha 0.35，宽 18 | `-0.40 × 画布高` | 关键词字号 +2；入场「渐显」 |
| 大字强调 | 16 | 黑，alpha 0.45，宽 26 | `-0.36 × 画布高` | 加粗；入场「弹近」 |
| 极简白字 | 9 | 无 | `-0.41 × 画布高` | 阴影；入场「渐显」 |

片头标题：字号 14、白字、黑描边 alpha 0.35 / 宽 20、加粗、
黑底 alpha 0.35、`transform_y = +0.30 × 画布高`、入场「渐显」200ms。
理由：剪映草稿坐标里 `transform.y` 正方向向上，标题在上、正文在下，
避免两条文本轨在画面中间重叠。

正文每条字幕入场动画时长 **160ms**。

---

## 4. B-Roll 预处理

### 图片

1. 等比铺满画布 + 居中裁剪：
   `scale=W:H:force_original_aspect_ratio=increase,crop=W:H`；
2. 输出 JPG（质量约 92）；
3. 同一素材只上传一次，多个镜头复用同一 URL。

### 视频

```bash
ffmpeg -y -nostdin -hide_banner -loglevel error \
  -stream_loop -1 -i <素材> \
  -ss <sourceIn 秒，3 位小数> -t <镜头时长秒，3 位小数> \
  -an \
  -vf "scale=W:H:force_original_aspect_ratio=increase,crop=W:H,fps=30" \
  -c:v libx264 -preset veryfast -crf 20 -pix_fmt yuv420p \
  -movflags +faststart <输出.mp4>
```

- `-stream_loop -1` 保证素材短于镜头时循环；
- `-an` 去掉 B-Roll 原声，声音只来自 V1 口播；
- 每个镜头单独截取、单独上传（同一素材不同时间点结果不同）。

### 转场关键帧

视频（镜头时长 ≥600ms）：

| 偏移 | 属性 | 值 |
| --- | --- | --- |
| 0 | `KFTypeAlpha` | 0.0 |
| 240000 | `KFTypeAlpha` | 1.0 |
| 时长−240000 | `KFTypeAlpha` | 1.0 |
| 时长 | `KFTypeAlpha` | 0.0 |

图片：

| 偏移 | 属性 | 值 |
| --- | --- | --- |
| 0 | `KFTypeScaleX/Y` | 1.0 |
| 时长 | `KFTypeScaleX/Y` | 1.05 |

图片的入场/出场动画由 `add_images` 的 `in_animation/out_animation` 完成，
缩放关键帧负责轻微推进。

---

## 5. 封面海报

### 第一步：提示词 2

- 输入：内置「提示词 1」（视觉导演）+ 口播内容；
- 口播内容组织：
  ```text
  口播文案：
  <全文，最多 4000 字，超出加 …>

  可选补充：
  画幅：9:16
  视频标题：<标题>
  首帧图将在第二步作为图生图参考图提供；请严格按“以参考图人物为主体”的约束撰写提示词2。
  ```
- 模型 `deepseek-flash`，temperature 0.6，最多重试 3 次（429/5xx/网络）；
- 从响应中提取 `提示词2：` 后的主版本，去掉备选 B 版、一句话改动建议与
  代码围栏；
- 失败时使用本地兜底提示词（标题 14 字、3 个段落要点 60 字、6 个关键词）。

### 第二步：图生图

```json
{
  "model": "gemini-3.1-flash-lite-image",
  "prompt": "<提示词2>",
  "image": "<口播首帧公网 URL>",
  "size": "1080x1920",
  "seed": 123456789,
  "watermark": false
}
```

- 首帧必须先 `upload_file` 成公网 URL；不要传 data URI（网关会把 base64
  当 URL 解析并返回 invalid url）；
- `seed` 每次随机 `[1, 2147483646]`，保证重新成片得到不同封面；
- 502/503 重试一次；504 不重试（避免重复计费）；
- 响应 `data[0].url` 下载，或 `b64_json` 解码；
- 输出统一 `scale/crop` 到画布尺寸，先写 `.part.jpg` 再改名；
- 上传后 `add_images` 覆盖 `0–10ms`；
- 任何时候失败都只跳过封面，不阻断成片。

---

## 6. 音频

### BGM

- `GET /openapi/assets/v1/bgm/random?limit=1`（HMAC 签名）；
- 音量 `0.12`；
- 成片时长 > BGM 时长时，按整首循环切段：
  `[0,d] [d,2d] … [kd, end]`，每段 `duration=d`；
- 写入 A1。

### 音效

- `GET /openapi/assets/v1/sfx?page=1&page_size=100`，按 13 个内置
  `resource_id` 匹配，忽略缺货；
- 音量 `0.1`，最多 8 处，按字幕起点放置，超出片尾丢弃；
- 同一时间段只保留先出现的音效；
- 兜底顺序：模型选点 → 少于 3 处时重点句补「字幕音效-嘭」→
  仍为空时 300ms 处补「开篇提示水滴声」。

---

## 7. 草稿下载与本地化

1. `get_draft` 取文件列表；
2. 先读取全部 JSON 配置到内存，非 JSON 文件直接下载；
3. 下载 `materials.videos/audios/images` 中的远程素材到
   `assets/<videos|audios|images>/<name>_<hash6>.<suffix>`；
4. 把素材 URL 改写为：
   `##_draftpath_placeholder_0E685133-18CE-45ED-8CB8-2904A212EC80_##/<relative>`；
5. `config.material_save_mode = 1`；
6. `draft_meta_info.json` 的 `draft_name / draft_fold_path / draft_root_path`
   改成本机路径，`file_Path` 改成 `./<relative>`；
7. 写入 `【剪映草稿】请用剪映打开查看成片.txt`（UTF-8 BOM）；
8. 先写 `<draftRoot>/.livemix-oral-staging/<folder>`，成功后原子改名到
   `<draftRoot>/<title>_<draftId>`；失败保留暂存目录，重试可复用已下载文件。

> 下载到本机的剪映草稿由剪映管理，不要手改时间线、素材路径或
> `draft_meta_info.json`；需要调整就重新 `run` 生成新草稿。
