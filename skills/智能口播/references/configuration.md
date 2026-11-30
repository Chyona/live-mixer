# 配置与环境

智能口播的**内容参数全部使用 LiveMix 客户端默认值**，本技能只读取服务
地址、密钥、ffmpeg 与输出目录。配置文件沿用客户端
`~/.livemix/config.json` 的结构，可直接与客户端共用。

## 1. 配置优先级

```text
命令行参数 > 环境变量 > ~/.livemix/config.json > 内置默认值
```

| 配置项 | 环境变量 | 命令行 | 配置文件字段 |
| --- | --- | --- | --- |
| API 密钥 | `LIVEMIX_API_KEY` | `--api-key` | `service.apiKey` |
| 网关地址 | `LIVEMIX_API_URL` | `--api-url` | `service.apiUrl` |
| ffmpeg 目录 | `LIVEMIX_FFMPEG_DIR` | — | `recording.ffmpegPath`（也支持直接指向可执行文件） |
| 成片目录 | `LIVEMIX_ORAL_OUTPUT_DIR` | `--output-dir` | —（客户端固定为 `<Movies>/LiveMix/口播成片`） |
| 草稿根目录 | — | `--draft-dir` | `storage.draftDir` |
| 缓存目录 | — | `--cache-dir` | —（与客户端一致，固定在系统缓存目录的 `oral/`） |
| 配置路径 | `LIVEMIX_CONFIG_PATH` | `--config` | — |

> 客户端 OralPage 的智能口播缓存使用 `QStandardPaths::CacheLocation/oral`，
> 不读取设置页的 `storage.cacheDir`；本技能保持一致。

## 2. 默认路径

| 内容 | macOS | Windows | Linux |
| --- | --- | --- | --- |
| 成片 | `~/Movies/LiveMix/口播成片` | `~/Videos/LiveMix/口播成片` | `~/Videos/LiveMix/口播成片` |
| 草稿 | `~/Movies/LiveMix/CapDraft` | `~/Videos/LiveMix/CapDraft` | `~/Videos/LiveMix/CapDraft` |
| 缓存 | `~/Library/Caches/LiveMix/oral` | `%LOCALAPPDATA%/LiveMix/cache/oral` | `~/.cache/livemix/oral` |
| 配置 | `~/.livemix/config.json` | 同左 | 同左 |

`~/Movies` 不存在但 `~/Videos` 存在时，会自动改用 `~/Videos`。

## 3. 最小配置示例

`python3 scripts/koubo.py init` 写出的内容：

```json
{
  "version": 4,
  "service": {
    "apiUrl": "https://api.jcaigc.cn/v1",
    "apiKey": ""
  },
  "storage": {
    "draftDir": "/Users/you/Movies/LiveMix/CapDraft",
    "cacheDir": "/Users/you/Library/Caches/LiveMix"
  },
  "recording": {
    "ffmpegPath": ""
  }
}
```

填写 `service.apiKey` 后即可使用。文件权限为 `0600`。

## 4. 密钥安全

- 不要把密钥写进提示词、日志、Git 或外部服务；
- `--api-key` 会出现在 shell 历史中，长期使用建议用环境变量或配置文件；
- `doctor` 输出只显示「是否已配置」，不打印完整密钥；
- 技能不会把密钥写入任何缓存或剪辑计划 JSON。

## 5. 固定服务地址

| 服务 | 地址 |
| --- | --- |
| 剪映小助手 | `https://capcut-mate.jcaigc.cn/openapi/capcut-mate/v1/` |
| 素材服务 | `https://assets.gogoshine.com/openapi/assets/v1` |
| LLM / ASR 网关 | 默认 `https://api.jcaigc.cn/v1`，可通过 `service.apiUrl` 修改 |

剪映小助手与素材服务地址为编译期/技能内置常量，不提供改地址入口；
只有 LLM / ASR / 图生图网关地址跟随 `service.apiUrl`。

## 6. 固定模型

| 用途 | 模型 |
| --- | --- |
| 语义分析 / 素材理解 / 镜头规划 / 音效选点 / 语气词识别 / 封面提示词 2 | `deepseek-flash` |
| ASR 首选（本地 MP3） | `volc.bigasr.auc_turbo` |
| ASR 回退 1（公网 URL） | `volc.seedasr.auc` |
| ASR 回退 2（本地文件，≤7MB） | `qwen3-asr-flash` |
| 封面图生图 | `gemini-3.1-flash-lite-image` |

## 7. 目录与缓存内容

```text
<cache>/oral/
├── analysis_<sha1>.json          # 分析缓存（speech/semantics/materials）
├── analysis_<sha1>_frames/       # 素材关键帧
├── plans/plan_<runId>_<ms>.json  # 完整 Edit Plan / Timeline JSON
├── covers/cover_<sha1>.jpg       # 每次成片重新生成的封面
├── trim/trim_<sha1>.mp4          # 剪气口结果（+ .trim.json 统计）
├── denoise/denoise_<sha1>.mp4    # 降噪结果
├── source_upload.json            # 口播视频上传地址（6 天有效）
├── previews/                     # 成片 0 秒帧预览
└── work_<runId>_<ms>/            # 临时工作目录（默认成功后清理）
```

缓存可以随时删除；删除后下一次运行会重新 ASR / 生成封面，不会影响源文件
与已经输出的成片。
