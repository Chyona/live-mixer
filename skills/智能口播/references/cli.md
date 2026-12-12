# CLI 完整参考

技能入口：`python3 scripts/koubo.py`。所有命令的进度写 stderr，
结果 JSON 写 stdout。退出码：

| 退出码 | 含义 |
| --- | --- |
| `0` | 成功 |
| `1` | 运行失败（服务、ffmpeg、文件等） |
| `2` | 缺少输入或输入不合法（不会开始剪辑） |
| `130` | 用户中断（Ctrl+C） |

---

## 1. `run` — 一键智能口播

```bash
# 纯口播：只给口播视频，不插入 B-Roll
python3 scripts/koubo.py run --video ./口播.mp4

# 口播视频 + 相关素材（自动插入 B-Roll）
python3 scripts/koubo.py run \
  --video ./口播.mp4 \
  --materials ./素材1.jpg ./素材2.mp4 ./素材3.png
```

### 输入

| 参数 | 说明 |
| --- | --- |
| `--video` / `-v` | 必填。口播视频路径；支持 MP4 / MOV / M4V / MKV / AVI / WEBM |
| `--materials` / `-m` | 可选。相关素材路径，可一次给多个；也接受素材目录；最多 24 个 |

`--material` 与 `--materials` 等价，可重复出现；`--materials` 也可以重复出现。
素材目录会按文件名排序展开，自动过滤不支持的扩展名并打印提示。

> 缺少 `--video` 时：只打印「还没有开始剪辑」的准备提示，stdout 输出
> `ok=false`，退出码 `2`，**不会调用任何付费接口**。
> 相关素材是可选项；没有素材或素材都不可用时照常生成纯口播成片，不插入 B-Roll。

### 可选开关（默认即客户端默认值）

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `--ratio {9:16,16:9}` | `9:16` | 画布比例；9:16 → 1080×1920，16:9 → 1920×1080 |
| `--density {low,medium,high}` | `medium` | B-roll 目标 8 / 12 / 16 处 |
| `--subtitle-style {keyword,big,minimal}` | `keyword` | 智能关键词 / 大字强调 / 极简白字 |
| `--no-transitions` | 转场开 | 关闭图片入出场动画与视频透明度关键帧 |
| `--no-title-fx` | 标题开 | 关闭片头标题花字 |
| `--no-bgm` | BGM 开 | 关闭背景音乐 |
| `--no-sfx` | 音效开 | 关闭音效 |
| `--no-breath-cut` | 剪气口开 | 关闭剪气口 |
| `--breath-cut-instruction TEXT` | 空 | 剪气口额外删除要求，最多 200 字 |
| `--denoise` | 关闭 | 开启本地人声降噪 |
| `--denoise-level {light,standard,strong}` | `strong` | 降噪强度 |
| `--both` | 关闭 | 成片 + 剪映草稿都下载到本机 |
| `--keep-work` | 关闭 | 保留临时工作目录，排障用 |
| `--json-out PATH` | 空 | 把完整结果 JSON 另存一份 |

### 通用参数

| 参数 | 说明 |
| --- | --- |
| `--config PATH` | 配置文件路径，默认 `~/.livemix/config.json` |
| `--api-url URL` | 网关地址，默认 `https://api.jcaigc.cn/v1` |
| `--api-key KEY` | API 密钥；优先级高于环境变量与配置文件 |
| `--output-dir DIR` | 成片输出目录，默认 `~/Movies/LiveMix/口播成片` |
| `--draft-dir DIR` | 剪映草稿根目录，默认 `~/Movies/LiveMix/CapDraft` |
| `--cache-dir DIR` | 智能口播缓存目录，默认系统缓存目录下的 `LiveMix/oral` |
| `--quiet` | 不输出过程日志（结果 JSON 仍输出） |

### 输出 JSON

```json
{
  "ok": true,
  "message": "智能口播成片已生成并自动下载",
  "edit_plan_path": "/cache/oral/plans/plan_...json",
  "draft_url": "https://capcut-mate.../draft?draft_id=...",
  "draft_id": "...",
  "result": {
    "id": "oral-...",
    "projectName": "标题前12字 · 智能口播",
    "title": "...",
    "description": "...",
    "tags": ["#..."],
    "templateId": "clean",
    "ratio": "9:16",
    "durationLabel": "01:23",
    "fileSize": "12.3 MB",
    "outputBoth": false,
    "generatedAt": 1796000000000,
    "sourceLabel": "真人口播 · 01:23",
    "script": "口播全文…",
    "subtitleCount": 42,
    "brollCount": 12,
    "draftGenerated": false,
    "filePath": "/Users/.../口播成片/标题 · 智能口播.mp4",
    "previewPath": "/cache/oral/previews/....png",
    "draftPath": "",
    "draftId": "...",
    "editPlanPath": "...",
    "videoCodec": "H.264",
    "sourcePath": "/path/to/口播.mp4",
    "breathCut": true,
    "breathCutInstruction": "",
    "denoise": false,
    "denoiseLevel": "strong",
    "materials": [
      {"id": "upload-...", "name": "素材1", "tag": "图片素材", "kind": "图片",
       "duration": "", "visual": "", "filePath": "/path/素材1.jpg",
       "paletteFrom": "#ffd8a15a", "paletteTo": "#ff5a3520"}
    ],
    "highlights": [
      ["字幕", "42 条 · 智能关键词"],
      ["素材", "12 处 B-Roll"],
      ["剪气口", "8 处 · 省 3.2 秒"],
      ["节奏", "11 个转场"],
      ["模板", "清透讲解"],
      ["音效", "5 处"],
      ["BGM", "轻快日常"],
      ["语义", "6 个段落"],
      ["说话人", "1 位"]
    ]
  },
  "logs": [
    {"id": "...", "stage": "理解口播", "atMs": 123, "text": "...", "tone": "info"}
  ]
}
```

失败时：

```json
{
  "ok": false,
  "error": "具体失败原因",
  "logs": [ ... ]
}
```

缺少输入时：

```json
{
  "ok": false,
  "error": "缺少口播视频，未开始剪辑。",
  "missing": {"video": true},
  "hint": "准备口播视频后重新运行 run；相关素材可选。"
}
```

---

## 2. `doctor` — 环境诊断

```bash
python3 scripts/koubo.py doctor --ping
```

| 参数 | 说明 |
| --- | --- |
| `--ping` | 请求 `<api_url>/models` 验证 API 密钥 |
| 其余通用参数 | 同 `run` |

输出包含：

- `ok`：ffmpeg/ffprobe 是否可用（`--ping` 失败也会置为 false）；
- `config_path` / `config_exists`；
- `api_url` / `api_key_configured`；
- `ffmpeg` / `ffprobe` 绝对路径；
- `paths`：成片 / 草稿 / 缓存目录；
- `defaults`：与客户端一致的默认成片参数；
- `models`：LLM / ASR / 回退 / 封面模型名；
- `ping`：HTTP 状态与说明。

---

## 3. `download-draft` — 下载剪映草稿

```bash
python3 scripts/koubo.py download-draft \
  --draft-url "https://.../draft?draft_id=..." \
  --title "口播成片"
```

| 参数 | 说明 |
| --- | --- |
| `--draft-url` | `create_draft` 返回的 `draft_url`，脚本从中解析 `draft_id` |
| `--draft-id` | 也可以直接给 `draft_id` |
| `--title` | 草稿文件夹名称前缀，默认「口播成片」 |
| `--draft-dir` | 剪映草稿根目录 |

输出：

```json
{
  "ok": true,
  "draft_id": "...",
  "draft_root": "/Users/.../Movies/LiveMix/CapDraft",
  "local_path": "/Users/.../CapDraft/口播成片_<draft_id>"
}
```

下载流程：读取 `get_draft` 文件列表 → 读取 JSON 配置到内存 → 下载素材到
`.livemix-oral-staging/` → 把远程 URL 改写为剪映占位符相对路径 →
`config.material_save_mode=1` → 改写 `draft_meta_info.json` → 写入提示文件 →
原子改名到正式目录。

---

## 4. `init` — 写入默认配置

```bash
python3 scripts/koubo.py init [--force]
```

默认写入 `~/.livemix/config.json`，权限 `0600`，内容仅包含 `service`、
`storage`、`recording` 三个最小段。已有文件且未加 `--force` 时不覆盖。

---

## 5. `selftest` — 纯逻辑自检

```bash
python3 scripts/koubo.py selftest
```

13 项测试，不联网、不依赖 ffmpeg：

1. 剪气口 · 长静音；
2. 剪气口 · 语气词；
3. 剪气口 · 误删保护；
4. 字幕 · 断句；
5. 字幕 · 词级对齐；
6. 镜头 · 本地补齐（含无素材时不规划）；
7. ASR · 解析；
8. 封面 · 提示词 2 提取；
9. 音效 · 目录匹配；
10. 素材 · 结构；
11. 缓存 · 无素材；
12. 结果 · 命名；
13. 计划 · 轨道。

输出：

```json
{"ok": true, "tests": [{"name": "...", "ok": true, "detail": "..."}], "failures": []}
```

---

## 6. 常见调用示例

```bash
# 最小用法：纯口播成片
python3 scripts/koubo.py run -v ./口播.mp4

# 口播 + 素材
python3 scripts/koubo.py run -v ./口播.mp4 -m ./素材1.jpg ./素材2.mp4

# 素材目录
python3 scripts/koubo.py run -v ./口播.mp4 -m ./素材目录

# 横屏 + 大字字幕 + 丰富 B-roll
python3 scripts/koubo.py run -v ./口播.mp4 -m ./素材 \
  --ratio 16:9 --subtitle-style big --density high

# 开启降噪与剪气口额外指令
python3 scripts/koubo.py run -v ./口播.mp4 -m ./素材 \
  --denoise --denoise-level standard \
  --breath-cut-instruction "删掉每句开头的‘然后’和重复的‘就是’"

# 同时拿成片和剪映草稿
python3 scripts/koubo.py run -v ./口播.mp4 -m ./素材 --both

# 禁用所有包装，只要口播 + 字幕
python3 scripts/koubo.py run -v ./口播.mp4 -m ./素材 \
  --no-transitions --no-title-fx --no-bgm --no-sfx --no-breath-cut
```
