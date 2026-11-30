# 命令行参考

入口：`python3 scripts/mixcut.py <command>`。
所有命令把**进度写 stderr、结果 JSON 写 stdout**，便于脚本与 Agent 集成。

退出码：

| 退出码 | 含义 |
| --- | --- |
| `0` | 成功 |
| `1` | 运行失败（网络、服务、渲染等） |
| `2` | 缺少输入（文案、素材、密钥、ffmpeg、音色等） |
| `130` | 用户中断 |

通用参数（除 `selftest` 外均可用）：

| 参数 | 说明 |
| --- | --- |
| `--config PATH` | 配置文件路径，默认 `~/.livemix/config.json` |
| `--api-url URL` | 网关地址，默认 `https://api.jcaigc.cn/v1` |
| `--api-key KEY` | API 密钥；也可用 `LIVEMIX_API_KEY` |
| `--output-dir DIR` | 成片输出目录 |
| `--draft-dir DIR` | 剪映草稿根目录 |
| `--cache-dir DIR` | 智能混剪缓存目录 |
| `--quiet` | 不输出过程日志 |

---

## script（第一步：标题/文案 → 最终文案）

```bash
python3 scripts/mixcut.py script --prompt "夏天通勤防晒"
python3 scripts/mixcut.py script --prompt "完整原文…" --style review --variant 1
```

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `--prompt`, `-p` | 空 | 标题或完整口播原文；留空生成该风格默认示例文案 |
| `--style` | `planting` | `planting` / `review` / `story`，也接受 `种草` / `评测` / `故事` |
| `--variant` | `0` | 换一版模板；同一提示词 `+1` 换下一版 |
| `--ratio` | `9:16` | 仅用于输出画幅提示 |

输出：

```json
{
  "ok": true,
  "prompt": "夏天通勤防晒",
  "source": "title_template",
  "source_note": "输入被判定为标题，已按所选风格模板扩写；请让用户确认，或直接改写文案。",
  "style": "planting",
  "style_name": "种草",
  "variant": 0,
  "script": "夏天通勤防晒？\n油皮通勤，先看质地和成膜速度。\n…",
  "lines": ["夏天通勤防晒？", "…"],
  "stats": {
    "chars": 104,
    "sentences": 6,
    "seconds": 25,
    "durationLabel": "00:25",
    "lines": ["…"]
  },
  "default_voice": {"id": "zh_female_vv_uranus_bigtts", "name": "Vivi", "label": "通用"},
  "ratio": "9:16",
  "ratio_dimensions": "1080×1920",
  "ratio_hint": "适合抖音 / 视频号",
  "note": "…"
}
```

`source` 取值：

| 值 | 含义 |
| --- | --- |
| `title_template` | 输入被判定为标题，按客户端风格模板扩写 |
| `original_copy` | 输入被判定为完整原文，最多 8 句 + 一句 CTA |
| `default` | 空输入，使用该风格默认示例文案 |

判定规则（与客户端一致）：去掉结尾标点后仍含 `。！？!?` 或换行，或 UTF-16 长度
大于 40，或原文以 `。` / `.` 结尾 → 完整原文；否则视为标题。

---

## voices（第二步：选择配音）

```bash
python3 scripts/mixcut.py voices --recommended
python3 scripts/mixcut.py voices
```

| 参数 | 说明 |
| --- | --- |
| `--recommended` | 只列出 6 个推荐音色 |

输出：

```json
{
  "ok": true,
  "default": "zh_female_vv_uranus_bigtts",
  "default_voice": {"id": "zh_female_vv_uranus_bigtts", "name": "Vivi", "label": "通用"},
  "count": 40,
  "recommended_only": false,
  "voices": [
    {
      "id": "zh_female_vv_uranus_bigtts",
      "name": "Vivi",
      "label": "通用",
      "gender": "女声",
      "language": "中文",
      "scene": "通用",
      "tags": ["女声", "通用"],
      "description": "中文 · 通用 · 豆包语音 2.0",
      "recommended": true
    }
  ],
  "note": "…"
}
```

推荐音色（6 个）：

| ID | 名称 | 性别 |
| --- | --- | --- |
| `zh_female_vv_uranus_bigtts` | Vivi（默认） | 女声 |
| `zh_male_m191_uranus_bigtts` | 云舟 | 男声 |
| `zh_female_shuangkuaisisi_uranus_bigtts` | 爽快思思 | 女声 |
| `zh_male_cixingjieshuonan_uranus_bigtts` | 磁性解说男声 | 男声 |
| `zh_female_wenroumama_uranus_bigtts` | 温柔妈妈 | 女声 |
| `zh_female_gaolengyujie_uranus_bigtts` | 高冷御姐 | 女声 |

其余 34 个音色见 `voices` 输出。

---

## run（第三步：确认后混剪）

```bash
python3 scripts/mixcut.py run \
  --script "用户确认后的完整文案" \
  --prompt "原始标题" \
  --voice zh_female_vv_uranus_bigtts \
  --materials ./素材1.mp4 ./素材2.jpg ./素材目录
```

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `--script` | 空 | **必填**，用户确认后的最终文案 |
| `--prompt` | 空 | 原始标题/提示词，仅写入剪辑计划 |
| `--voice` | Vivi | 音色 ID 或展示名（如「磁性解说男声」）；未知音色会报错并提示运行 `voices` |
| `--style` | `planting` | 需与 `script` 生成时一致 |
| `--ratio` | `9:16` | `9:16` / `16:9` |
| `--materials`, `-m` | — | 素材路径或目录，可给多组 |
| `--material` | — | 追加素材（与 `--materials` 等价） |
| `--no-transitions` | 开启 | 关闭主轨转场 |
| `--no-effects` | 开启 | 关闭画面特效 |
| `--no-filters` | 开启 | 关闭滤镜 |
| `--no-bgm` / `--no-sfx` | 开启 | 关闭 BGM / 音效 |
| `--no-draft` | 开启 | 不下载剪映草稿；默认同时下载 |
| `--run-id` | `1` | 运行编号，写入计划文件名 |
| `--keep-work` | 关闭 | 保留临时工作目录 |
| `--json-out PATH` | 空 | 把完整结果 JSON 另存到文件 |

素材格式：视频 `MP4/MOV/M4V/MKV/AVI/WEBM`；图片 `PNG/JPG/JPEG/WEBP/HEIC/GIF`。
目录会按文件名排序展开；不支持的文件会跳过并在 stderr 提示。

> `--no-transitions` / `--no-effects` / `--no-filters` / `--no-bgm` / `--no-sfx`
> 不传时读取 `~/.livemix/config.json` 的 `finish` 配置（客户端默认全部开启）；
> 显式传入则临时关闭，不修改配置文件。

输出（节选）：

```json
{
  "ok": true,
  "message": "智能混剪成片已生成并自动下载，剪映草稿已写入本地目录",
  "result": {
    "id": "mixcut-…",
    "projectName": "通勤防晒 · 智能混剪",
    "title": "…",
    "description": "…",
    "tags": ["#…"],
    "captionTitle": "夏天通勤防晒指南",
    "voiceId": "zh_female_vv_uranus_bigtts",
    "style": 0,
    "ratio": "9:16",
    "durationLabel": "00:25",
    "fileSize": "12.3 MB",
    "generatedAt": 1796000000000,
    "scriptPrompt": "原始标题",
    "script": "最终文案",
    "sceneCount": 24,
    "subtitleCount": 18,
    "sfxCount": 5,
    "bgm": "轻快通勤",
    "draftGenerated": true,
    "filePath": "/Users/…/Movies/LiveMix/混剪成片/标题_20261130_104829.mp4",
    "previewPath": "/Users/…/Library/Caches/LiveMix/mixcut/previews/preview_….jpg",
    "draftPath": "/Users/…/Movies/LiveMix/CapDraft/标题_….draft_id",
    "draftId": "…",
    "editPlanPath": "/Users/…/Library/Caches/LiveMix/mixcut/plans/plan_1_….json",
    "videoCodec": "H.264",
    "outputBoth": true,
    "materials": [
      {
        "id": "mat-…",
        "name": "素材1.mp4",
        "kind": "video",
        "filePath": "/…",
        "durationMs": 92000,
        "resolution": "3840×2160",
        "size": "268 MB",
        "shots": 8,
        "scenes": ["…"],
        "topics": ["…"]
      }
    ],
    "highlights": [
      ["配音音色", "Vivi · 通用"],
      ["镜头匹配", "24 个 · 2 处画中画"],
      ["智能字幕", "18 条 · 智能关键词"],
      ["卡点音效", "5 处"],
      ["智能包装", "18 个转场 · 滤镜「清透感」"],
      ["BGM", "轻快通勤"]
    ]
  },
  "edit_plan_path": "/…/plans/plan_1_….json",
  "draft_url": "https://…/draft?draft_id=…",
  "draft_id": "…",
  "logs": [
    {"id": "1-0", "stage": "素材整理", "atMs": 0, "text": "…", "tone": "info"}
  ]
}
```

`result.style` 是客户端的枚举整数：`0` 种草、`1` 评测、`2` 故事。

---

## doctor

```bash
python3 scripts/mixcut.py doctor --ping
```

检查 ffmpeg / ffprobe、配置文件、密钥、默认路径、默认参数、模型与音色数量。
`--ping` 会请求 `<API 地址>/models` 验证密钥；失败时整体 `ok=false`。

---

## download-draft

```bash
python3 scripts/mixcut.py download-draft \
  --draft-url "https://…/draft?draft_id=…" --title "智能混剪"
```

| 参数 | 说明 |
| --- | --- |
| `--draft-url` | `create_draft` 返回的草稿地址 |
| `--draft-id` | 也可以直接给 `draft_id` |
| `--title` | 草稿文件夹名称前缀，默认「智能混剪」 |

草稿会下载并改写为剪映占位符路径，安装到
`<Movies>/LiveMix/CapDraft/<标题>_<draft_id>/`。

---

## init

```bash
python3 scripts/mixcut.py init
python3 scripts/mixcut.py init --force
```

写入最小配置到 `~/.livemix/config.json`；已有文件且未 `--force` 时不覆盖。

---

## selftest

```bash
python3 scripts/mixcut.py selftest
```

14 项纯逻辑自检，不联网、不依赖 ffmpeg 或 API 密钥：文案模板/原文/统计、
音色库、场景区间、字幕词级对齐、主镜头覆盖、画中画校验、ASR 解析、
素材结构、计划轨道、结果命名、TTS 分段、音效目录。
