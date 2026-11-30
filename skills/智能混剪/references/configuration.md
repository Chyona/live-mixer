# 配置与目录

## 配置文件

默认路径：`~/.livemix/config.json`（可用 `LIVEMIX_CONFIG_PATH` 或 `--config` 覆盖）。
与 LiveMix 客户端共用同一份配置：

```json
{
  "version": 4,
  "service": {
    "apiUrl": "https://api.jcaigc.cn/v1",
    "apiKey": "你的密钥"
  },
  "storage": {
    "draftDir": "/Users/you/Movies/LiveMix/CapDraft",
    "cacheDir": "/Users/you/Library/Caches/LiveMix"
  },
  "recording": {
    "ffmpegPath": ""
  },
  "finish": {
    "transitions": true,
    "effects": true,
    "filters": true,
    "bgm": true,
    "sfx": true
  }
}
```

| 字段 | 用途 |
| --- | --- |
| `service.apiUrl` | TTS / ASR / 大模型网关，默认 `https://api.jcaigc.cn/v1` |
| `service.apiKey` | 同一密钥用于 TTS、ASR、大模型与剪映小助手上传 |
| `storage.draftDir` | 剪映草稿输出根目录，默认 `<Movies>/LiveMix/CapDraft` |
| `recording.ffmpegPath` | ffmpeg 可执行文件或所在目录；留空则使用环境变量 / PATH |
| `finish.transitions` | 主轨转场开关，默认 `true` |
| `finish.effects` | 画面特效开关，默认 `true` |
| `finish.filters` | 滤镜开关，默认 `true` |
| `finish.bgm` | BGM 开关，默认 `true` |
| `finish.sfx` | 音效开关，默认 `true` |

智能混剪**不读取** `storage.cacheDir` 作为工作缓存：与客户端 MixcutPage 一致，
固定使用系统缓存目录下的 `mixcut/`（见下）。

`finish` 与客户端「设置 → 成片设置」共用。`run` 不传对应的 `--no-*` 开关时，
按 `finish` 的值执行；客户端默认全部开启。显式传 `--no-bgm` 等参数可临时覆盖。

## 优先级

```text
命令行参数 > 环境变量 > ~/.livemix/config.json > 内置默认值
```

## 环境变量

| 变量 | 说明 |
| --- | --- |
| `LIVEMIX_API_KEY` | API 密钥，覆盖配置文件 |
| `LIVEMIX_API_URL` | 网关地址，覆盖配置文件 |
| `LIVEMIX_CONFIG_PATH` | 配置文件路径 |
| `LIVEMIX_FFMPEG_DIR` | ffmpeg / ffprobe 所在目录 |
| `LIVEMIX_MIXCUT_OUTPUT_DIR` | 默认成片输出目录（也可用 `--output-dir`） |

## 默认目录

| 目录 | 默认值 |
| --- | --- |
| 成片输出 | `<Movies>/LiveMix/混剪成片` |
| 剪映草稿 | `<Movies>/LiveMix/CapDraft` |
| 工作缓存 | macOS：`~/Library/Caches/LiveMix/mixcut`；Windows：`%LOCALAPPDATA%\LiveMix\cache\mixcut`；Linux：`~/.cache/livemix/mixcut` |

其中 `<Movies>` 在 macOS 为 `~/Movies`，在 Windows 为 `~/Videos`（存在时）。

## 缓存结构

```text
<cache>/mixcut/
├── work_<runId>/          # 本次运行的临时目录（默认成功后删除）
│   ├── frames/            # 每个视频镜头的关键帧与运动参考帧
│   ├── tts_<key10>/       # TTS 分段临时文件
│   ├── main_000.mp4       # 主画面预处理视频
│   ├── main_i_<id>.jpg    # 主画面预处理图片
│   └── overlay_*.mp4/.jpg # 画中画预处理素材
├── tts/<sha1>.mp3         # 按「模型 + 音色 + 文案」缓存的配音
├── plans/                 # plan_<runId>_<timestamp>.json 与 *_timeline.json
└── previews/              # preview_<timestamp>.jpg 成片预览图
```

TTS 缓存键：

```text
sha1("seed-tts-2.0|" + voiceId + "|" + script)
```

同一音色、同一文案重复混剪不会重复合成配音；修改任何一个字都会重新合成。

## ffmpeg 定位顺序

1. `--ffmpeg` 没有独立参数；使用配置文件 `recording.ffmpegPath`：
   - 指向可执行文件：直接使用；若它是 `ffmpeg`，同一目录的 `ffprobe` 自动配对；
   - 指向目录：在该目录下查找 `ffmpeg` / `ffprobe`；
2. `LIVEMIX_FFMPEG_DIR`；
3. 脚本目录旁的 `ffmpeg/` 与当前工作目录；
4. `PATH`；
5. macOS Homebrew 常见目录 `/opt/homebrew/bin` 与 `/usr/local/bin`。

## 固定服务与模型

| 用途 | 服务 / 模型 |
| --- | --- |
| TTS | `POST {apiUrl}/audio/speech`，`seed-tts-2.0`，豆包 `*_uranus_bigtts` 音色 |
| ASR | `POST {apiUrl}/audio/transcriptions`，`volc.bigasr.auc_turbo` |
| ASR 回退 | `qwen3-asr-flash`（本地文件 ≤7MB） |
| 素材/语义/镜头/音效 | `deepseek-flash` |
| 剪映小助手 | `https://capcut-mate.jcaigc.cn/openapi/capcut-mate/v1/` |
| 素材服务 | `https://assets.gogoshine.com/openapi/assets/v1/`（HMAC-SHA256） |

这些是客户端的固定配置，不提供修改入口。

## 密钥安全

- 不要把密钥写进文案、提示词、素材文件名或提交到 Git；
- `--api-key` 会出现在 shell 历史里，敏感环境建议用 `LIVEMIX_API_KEY`；
- 配置文件的 `service.apiKey` 只保存在本机。
