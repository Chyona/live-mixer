# 智能混剪助手

用一句标题或一段文案，加一些杂乱的视频/图片素材，自动生成一条 AI 配音混剪成片：

**标题/文案 → 文案确认 → 选择配音 → 视频/图片素材 → 场景切片与画面理解 →
语义/镜头规划 → 字幕、转场、特效、滤镜、BGM、音效 → MP4 成片 / 剪映草稿。**

本技能是开源客户端 [LiveMix Studio](https://github.com/Chyona/live-mixer) 的
脚本化实现，成片与剪映草稿的生成规则与客户端的「智能混剪」逐参数一致。
所有脚本使用 **Python 3.9+ 标准库**，不需要 Node.js，也不需要安装 pip 依赖；
外部依赖仅为 `ffmpeg` / `ffprobe`。

## 三步交互

1. **先输入标题或文案**：

   ```bash
   python3 scripts/mixcut.py script --prompt "夏天通勤防晒"
   ```

   脚本返回完整口播文案、字数与预估时长。把文案给用户确认。

2. **文案确认后，选择配音**：

   ```bash
   python3 scripts/mixcut.py voices --recommended
   ```

   用户不选时默认 Vivi（`zh_female_vv_uranus_bigtts`）。

3. **文案与配音都确认后，准备素材并混剪**：

   ```bash
   python3 scripts/mixcut.py run \
     --script "用户确认后的完整文案" \
     --voice zh_female_vv_uranus_bigtts \
     --materials ./素材1.mp4 ./素材2.jpg
   ```

   视频：MP4 / MOV / M4V / MKV / AVI / WEBM；
   图片：PNG / JPG / JPEG / WEBP / HEIC / GIF；
   至少 1 个，可混合，也可以直接给素材目录。

## 开始前准备

- **API 密钥**：`export LIVEMIX_API_KEY="你的密钥"`，或编辑
  `~/.livemix/config.json` 的 `service.apiKey`；
- **ffmpeg / ffprobe**：加入 `PATH`，或用 `LIVEMIX_FFMPEG_DIR` 指定。

其它内容参数全部使用 LiveMix 默认值，无需配置。

## 快速检查

```bash
python3 scripts/mixcut.py doctor --ping
python3 scripts/mixcut.py selftest
```

## 命令

| 命令 | 作用 |
| --- | --- |
| `script` | 按标题或原文生成/整理口播文案 |
| `voices` | 查看 40 个豆包音色 |
| `run` | 用户确认文案与配音后开始混剪 |
| `doctor` | 检查 ffmpeg、配置与 API 密钥 |
| `download-draft` | 下载并安装剪映草稿到本机 |
| `init` | 写入默认配置 |
| `selftest` | 14 项纯逻辑自检（不联网） |

## 默认口径（与客户端一致）

- 画布 1080×1920、30fps；默认种草风格、Vivi 音色；
- TTS `seed-tts-2.0`；ASR 首选豆包极速版，未开通自动回退 qwen；
- 语义/素材/镜头/音效固定 `deepseek-flash`；
- 视频按场景切片、单素材最多 8 个镜头；主镜头连续覆盖、单镜头 ≤6 秒；
- 智能关键词字幕、转场、特效、滤镜、BGM、音效开启；
- 成片与剪映草稿同时交付。

完整说明见 [SKILL.md](SKILL.md) 与 [references/](references/)。

## 费用说明

技能本体开源免费（Apache-2.0）。TTS、ASR、大模型、剪映小助手的
`upload_file` 与 `gen_video` 由服务方按用量计费；调用前请向使用者说明，
具体单价以服务方页面为准。

## 许可

Apache-2.0。
