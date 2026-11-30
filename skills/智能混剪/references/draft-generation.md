# 剪映草稿生成规则

对应 `MixcutPipelineService::composeDraft` 与 `MixcutCapCutClient`。
所有时间提交剪映小助手时从毫秒换算成**微秒**；列表字段序列化成 JSON 字符串。

---

## 轨道结构

| 轨道 | 内容 | 说明 |
| --- | --- | --- |
| V1 | 主视频镜头 | 预处理成画布尺寸、无音轨、音量 0 |
| V2 | 主图片镜头 | 渐显/渐隐 + 1.0→1.05 推近关键帧 |
| V3+ | 画中画 | 按「位置 + 类型」分组，每组一条轨，缩放 0.42 |
| T1 | 片头标题 | 白色加粗、黑色半透明底、渐显 200ms |
| T2 | 正文关键词字幕 | 风格由口播风格映射 |
| A1 | AI 配音 | 音量 1.0 |
| A2 | 音效 | 音量 0.18 |
| A3 | BGM | 音量 0.12，短于成片循环铺满 |

主视频与主图片的时间窗不重叠；视频轨与图片轨是两个独立 API 调用。

---

## 主画面

### 视频镜头

1. `prepareCanvasVideo`：

   ```bash
   ffmpeg -y -nostdin -hide_banner -loglevel error \
     -stream_loop -1 -i <source> -ss <sourceIn 秒> -t <镜头时长 秒> -an \
     -vf "scale=W:H:force_original_aspect_ratio=increase,crop=W:H,fps=FPS" \
     -c:v libx264 -preset veryfast -crf 20 -pix_fmt yuv420p \
     -movflags +faststart <work>/main_<index>.mp4
   ```

2. 上传得到 URL；
3. `add_videos`（scale_x=1, scale_y=1, alpha=1, transform=0,0）：

   ```json
   {
     "video_url": "...", "width": 1080, "height": 1920,
     "start": "镜头开始微秒", "end": "镜头结束微秒",
     "duration": "end-start", "volume": 0.0,
     "transition": "叠化", "transition_duration": 400000
   }
   ```

   只有同时满足以下条件才写转场：

   - 全局转场开启；
   - 下一个镜头存在且也是视频；
   - 下一个镜头与本镜头首尾相接（`|next.start - shot.end| < 120ms`）；
   - 本镜头 transition 非空。

### 图片镜头

1. `prepareCanvasImage`：

   ```bash
   ffmpeg -y -nostdin -hide_banner -loglevel error -i <image> \
     -vf "scale=W:H:force_original_aspect_ratio=increase,crop=W:H" \
     -frames:v 1 -q:v 2 <work>/main_i_<clipId>.jpg
   ```

   同一 clip 的图片在本次运行中只上传一次；
2. 图片信息：

   - 第一张图片（`startMs == 0`）**不做淡入**，避免配音已开始但画面黑场；
   - 其余图片 `in_animation=渐显`，300ms；
   - 所有图片 `out_animation=渐隐`，300ms；
   - 与下一个图片首尾相接且转场开启时写 `transition`（400ms）。

3. 推近关键帧：对每个成功写入的图片段：

   ```json
   [
     {"segment_id": "...", "property": "KFTypeScaleX", "offset": 0, "value": 1.0},
     {"segment_id": "...", "property": "KFTypeScaleY", "offset": 0, "value": 1.0},
     {"segment_id": "...", "property": "KFTypeScaleX", "offset": "时长微秒", "value": 1.05},
     {"segment_id": "...", "property": "KFTypeScaleY", "offset": "时长微秒", "value": 1.05}
   ]
   ```

   关键帧写入失败只记录日志，图片保持静态。

---

## 画中画

- 分组键：`(position, kind)`；第一次出现的顺序即轨道顺序；
- 变换计算：

  ```text
  margin = round(min(W,H) × 0.04)
  halfW  = round(W × 0.42 / 2)
  halfH  = round(H × 0.42 / 2)
  x = max(margin, W/2 - halfW - margin)
  y = max(margin, H/2 - halfH - margin)

  top_left     → (-x,  y)
  top_right    → ( x,  y)
  bottom_left  → (-x, -y)
  bottom_right → ( x, -y)
  ```

- 视频：预处理成画布尺寸，`add_videos(scale=0.42, scale_y=0.42, alpha=1.0, x, y)`，音量 0；
- 图片：预处理成画布尺寸，`add_images(scale=0.42, x, y)`；
  渐显/渐隐各 220ms；
- 写入失败只记录日志，不阻断成片。

---

## 字幕

### 片头标题

| 字段 | 值 |
| --- | --- |
| 文本 | `semantics.title` 或首段标题，最多 20 字 |
| 时间 | 0 – `clamp(1800ms, 18% 全片, 2800ms)` |
| 字体 | 抖音美好体 |
| 字号 | 14 |
| 颜色 | `#FFFFFF` |
| 描边 | `#000000`，alpha 0.35，宽度 20 |
| 对齐 | 1 |
| 位置 | `transformY = 画布高 × 0.30` |
| 加粗 | 是 |
| 背景 | `#000000`，alpha 0.35 |
| 动画 | 渐显 200ms |

### 正文字幕

| 风格 | 预设 | 字号（竖/横） | 描边 | 位置 | 其他 |
| --- | --- | --- | --- | --- | --- |
| 种草 | keyword | 11 / 10 | `#000000` 0.35 / 18 | `-画布高 × 0.40` | 白字 |
| 评测 | big | 16 / 14 | `#000000` 0.45 / 26 | `-画布高 × 0.36` | 加粗 |
| 故事 | minimal | 9 / 8 | 无 | `-画布高 × 0.41` | 阴影 |

- 字体统一使用「抖音美好体」（客户端 CapCutCaptionStyle 默认值）；
- 每条字幕：`in_animation` 由预设决定（keyword/minimal 渐显，big 弹近），
  时长 180ms；
- 关键词：`keyword` 字段用 `|` 连接，颜色 `#FFD166`；
  keyword 预设下关键词字号 13（竖屏）/12（横屏）；
- 字幕文本已去掉句末标点与首部标点；
- 智能关键词最多高亮 2 个词，且跳过「这个 / 然后 / 就是」等泛词。

---

## 音频

### 配音

```json
{"audio_url": "...", "start": 0, "end": "全片微秒", "duration": "全片微秒", "volume": 1.0}
```

写入失败视为致命错误（没有配音就没有成片）。

### 音效

- 只写 `url` 非空且 `end > start` 的条目；
- `duration` = 音效资源时长 × 1000（0 时不写）；
- 音量 0.18；
- 写入失败只记录日志。

### BGM

- 资源时长 ≤0：单段 0–片尾，音量 0.12，不写 duration；
- 资源时长为 `trackMs`：按 `[cursor, min(片尾, cursor+trackMs))` 首尾相接循环，
  每段写 `duration = (end-cursor)×1000`；
- 写入失败只记录日志。

---

## 特效与滤镜

```json
// add_effects
{"effect_infos": "[{\"effect_title\":\"细闪 II\",\"start\":0,\"end\":3000000}]"}

// add_filters
{"filter_infos": "[{\"filter_title\":\"清透感\",\"start\":0,\"end\":25000000,\"intensity\":32.0}]"}
```

| 风格 | 特效 | 滤镜 | 强度 |
| --- | --- | --- | --- |
| 种草 | 细闪 II | 清透感 | 32 |
| 评测 | 变清晰 | 电影画质 | 22 |
| 故事 | 秋日暖黄 | 电影柔光 | 42 |

特效覆盖 hook 段开始 +300ms 起 3 秒；滤镜覆盖全片。
失败只记录日志。

---

## 云渲染与下载

- `gen_video` 提交 `{draft_url, apiKey}`；
- 每 4 秒查询 `gen_video_status`，最长 30 分钟；
  - `failed` → 失败，错误信息原样返回；
  - `completed` → 读取 `video_url`；
- 成片文件名：`<语义标题或风格名>_<yyyyMMdd_HHmmss>.mp4`；
  标题先做安全化并截断 32 字；
- 下载完成后再下载草稿（默认）；草稿下载失败不影响成片；
- 预览帧：成片 `min(1200ms, max(300ms, 全片/3))` 处，640 宽 JPG。

---

## 草稿本地化

`draft_download.py` 与客户端 `OralCapCutClient::downloadDraft` 一致：

1. `get_draft?draft_id=...` 取文件列表；
2. 先读取所有 JSON 配置，非 JSON 文件直接下载；
3. 从 `materials.videos/audios/images` 收集远程素材并下载到
   `assets/<videos|audios|images>/<name>_<hash6>.<suffix>`；
4. 把远程 URL 改写为 `##_draftpath_placeholder_..._##/相对路径`；
5. 设置 `config.material_save_mode = 1`；
6. `draft_meta_info.json` 的 `draft_fold_path` / `draft_root_path` 改写为本地目录；
7. 写入提示 txt 后原子改名到最终目录：
   `<draftDir>/<标题>_<draftId>/`。
