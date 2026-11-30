# 常见问题与排查

先运行：

```bash
python3 scripts/mixcut.py doctor --ping
```

它会检查 ffmpeg / ffprobe、API 密钥、配置路径与默认目录。

---

## 缺少输入

### `缺少确认后的文案或素材，未开始混剪。`（退出码 2）

按顺序补齐：

1. `script --prompt "标题或文案"` 生成文案，并让用户确认；
2. `voices` 选择音色；
3. `run --script "<确认后的文案>" --voice <音色ID> --materials <素材...>`。

### `尚未配置 API 密钥`（退出码 2）

```bash
export LIVEMIX_API_KEY="你的密钥"
# 或
python3 scripts/mixcut.py init
# 然后编辑 ~/.livemix/config.json 的 service.apiKey
```

### `提供的素材都不可用`（退出码 2）

- 视频只支持 MP4 / MOV / M4V / MKV / AVI / WEBM；
- 图片只支持 PNG / JPG / JPEG / WEBP / HEIC / GIF；
- 路径必须是真实存在的文件；目录会展开并跳过不支持的文件。

### `未知音色`（退出码 2）

运行 `python3 scripts/mixcut.py voices` 查看 40 个音色 ID。
不传 `--voice` 时默认 `zh_female_vv_uranus_bigtts`（Vivi）。

---

## ffmpeg / ffprobe

### `未找到 ffmpeg / ffprobe`

- 安装 ffmpeg，并确认 `ffmpeg -version` 与 `ffprobe -version` 可执行；
- 或 `export LIVEMIX_FFMPEG_DIR=/path/to/bin`；
- 或把配置文件的 `recording.ffmpegPath` 指向 ffmpeg 可执行文件或所在目录。

### `视频「…」读取失败，已跳过。`

- 文件损坏或编码不受支持；
- 用 `ffprobe <file>` 检查是否有视频流；
- 云端素材若只有音频，也会被跳过。

### `场景检测失败，按整段使用`

- ffmpeg 解码失败或超时；
- 不影响成片：该视频整段作为一个镜头；
- 长视频可先压缩到 1080p 以内再试。

### `视频「…」预处理失败，已跳过。`

- 素材内区间或时长异常；
- 检查磁盘空间与 ffmpeg 是否支持源编码；
- 该镜头会被跳过，其他镜头继续合成。

---

## TTS / 配音

### `配音合成失败：…`

- 检查密钥额度与 `service.apiUrl`；
- 超长文案会自动分段，但每段仍需通过服务端限制；
- 429 / 5xx / 网络错误会自动重试 3 次，仍失败则原样返回服务端错误。

### `音色「…」与配音模型 seed-tts-2.0 不配套`

音色 ID 必须以 `_uranus_bigtts` 结尾；使用 `voices` 输出的 ID。

### `合成的配音无法读取时长`

- 服务端返回的音频损坏或为空；
- 删除 `<cache>/mixcut/tts/` 下对应缓存后重试。

### 重复混剪仍显示「正在合成配音」

只有「模型 + 音色 + 文案」完全一致才会复用缓存；改一个字都会重新合成。

---

## ASR / 字幕

### 字幕是「按文案估算」的

- 豆包极速版未开通且 qwen 回退失败；
- 或 ASR 结果与配音时长不匹配；
- 成片仍会输出，只是时间轴按字数比例估算。

### `字幕轨写入失败`

- 检查草稿 URL 是否有效、密钥额度；
- 字幕过多时服务端可能超时；可缩短文案后重试。

### 片尾字幕被截断

字幕会以配音时长为准裁剪；这是客户端行为，避免字幕越过片尾。

---

## 镜头 / 画中画

### 没有画中画

- 成片短于 12 秒；
- 语义段都短于 6 秒；
- 没有不与主镜头同素材的可用素材；
- 模型给出的画中画全部重叠或越界。

### 主画面有黑场 / 空档

脚本会在最终时间轴前再次校验并本地补齐。若仍出现：

- 检查是否有镜头预处理失败（日志里有「已跳过」）；
- 素材全部不可读时 `run` 会直接失败，而不是输出空片。

### 某个素材完全没出现

- 场景切片后镜头太短（<600ms）；
- 质量分低且语义不匹配，被其他镜头挤掉；
- 素材读取失败被跳过（日志有提示）。

---

## 云渲染 / 下载

### `云渲染失败：…`

- 服务端返回的失败原因原样展示；
- 常见原因：草稿无效、素材 URL 过期、渲染队列异常、密钥额度不足；
- 草稿仍保存在服务端，可稍后重试或用剪映打开。

### `云渲染超时（超过 30 分钟）`

- 成片较长或服务端繁忙；
- 稍后用 `download-draft` 取回草稿，在剪映中手动导出。

### `成片下载失败`

- 成片 URL 可能已过期；
- 草稿仍可用；可在剪映中重新导出，或稍后重试 `run`（会重新生成新草稿）。

### `剪映草稿下载失败`

- 不影响成片；
- 检查 `--draft-dir` 是否可写；
- 用 `download-draft --draft-url ...` 重试。

---

## 文案

### 生成的文案总是「防晒」内容

LiveMix 客户端对**短标题**使用内置的风格模板（种子文案是通勤防晒示例）。
这是客户端行为，不是模型编造。

处理方式：

- 直接让用户改写文案，然后把改写后的文本传给 `run --script`；
- 或换 `--style` / `--variant` 得到另一版模板；
- 想要完全贴合主题，建议用户直接提供完整原文。

### 文案少了最后一句 / 多了 CTA

完整原文按客户端规则最多保留 8 句，并自动追加一句该风格的 CTA。
如果这不是用户想要的，直接把用户原文作为 `--script` 传给 `run`（`script`
只是生成/整理工具，`run` 使用你给的最终文案）。

---

## 结果与文件

### 成片在哪里？

`result.filePath`，默认在：

- macOS：`~/Movies/LiveMix/混剪成片/`
- Windows：`~/Videos/LiveMix/混剪成片/`

### 剪映草稿在哪里？

`result.draftPath`，默认在 `<Movies>/LiveMix/CapDraft/<标题>_<draftId>/`。

### 剪辑计划在哪里？

`result.editPlanPath`，默认在 `<cache>/mixcut/plans/`；同名
`_timeline.json` 是精简时间轴。

### 如何复现问题？

```bash
python3 scripts/mixcut.py selftest
python3 scripts/mixcut.py doctor --ping
python3 scripts/mixcut.py run ... --keep-work --json-out /tmp/result.json
```

- `selftest` 不联网，先确认纯逻辑正常；
- `--keep-work` 保留 `work_<runId>` 下的关键帧、TTS 分段、预处理素材；
- 结果 JSON 含完整 `logs` 数组，按阶段定位失败点。
