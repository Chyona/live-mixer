# 智能口播

把一段真人口播视频（相关素材可选），自动包装成可直接发布的短视频：

**口播视频（+ 可选相关素材）→ 剪气口 / 降噪 → 整片 ASR → 语义与素材理解 →
自动 B-roll、字幕、封面、BGM、音效 → MP4 成片 / 剪映草稿。**

没有相关素材时按纯口播成片，不插入 B-Roll。

本技能是开源客户端 [LiveMix Studio](https://github.com/Chyona/live-mixer) 的
脚本化实现，成片与剪映草稿的生成规则与客户端的「智能口播」逐参数一致。
所有脚本使用 **Python 3.9+ 标准库**，不需要 Node.js，也不需要安装 pip 依赖；
外部依赖仅为 `ffmpeg` / `ffprobe`。

## 开始前准备

1. **口播视频（必填）**：MP4 / MOV / M4V / MKV / AVI / WEBM；
2. **相关素材（可选）**：最多 24 个图片或视频，可给文件或目录；
3. **API 密钥**：`export LIVEMIX_API_KEY="你的密钥"`，或编辑
   `~/.livemix/config.json` 的 `service.apiKey`。

其它内容参数全部使用 LiveMix 默认值，无需配置。

## 快速开始

```bash
# 1. 检查环境（可选 --ping 验证 API 密钥）
python3 scripts/koubo.py doctor --ping

# 2. 查看准备提示（不带参数）
python3 scripts/koubo.py

# 3. 一键智能口播（纯口播）
python3 scripts/koubo.py run --video ./口播.mp4

# 有相关素材时自动插入 B-Roll
python3 scripts/koubo.py run \
  --video ./口播.mp4 \
  --materials ./素材1.jpg ./素材2.mp4

# 4. 同时下载剪映草稿
python3 scripts/koubo.py run --video ./口播.mp4 --materials ./素材 --both

# 或稍后按 draft_url / draft_id 下载草稿
python3 scripts/koubo.py download-draft --draft-url "..." --title "口播成片"
```

进度写 stderr，结果 JSON 写 stdout，便于脚本与 Agent 集成。

## 命令

| 命令 | 作用 |
| --- | --- |
| `run` | 一键智能口播包装（口播视频；相关素材可选） |
| `doctor` | 检查 ffmpeg、配置与 API 密钥 |
| `download-draft` | 下载并安装剪映草稿到本机 |
| `init` | 写入默认配置 |
| `selftest` | 13 项纯逻辑自检（不联网） |

## 默认口径（与客户端一致）

- 画布 1080×1920、30fps；只支持「清透讲解」模板；
- 剪气口开启，降噪关闭；ASR 首选豆包极速版，未开通自动回退；
- 语义/素材/镜头/音效固定 `deepseek-flash`；
- 智能关键词字幕、B-roll 12 处、动态转场、片头标题、BGM、音效开启；
- 封面每次成片用首帧图生图重新生成，占片头 10ms；
- 默认只输出 MP4，剪映草稿保留在服务端，可稍后下载。

完整说明见 [SKILL.md](SKILL.md) 与 [references/](references/)。

## 费用说明

技能本体开源免费（Apache-2.0）。ASR、大模型、封面图生图、剪映小助手的
`upload_file` 与 `gen_video` 由服务方按用量计费；调用前请向使用者说明，
具体单价以服务方页面为准。

## 许可

Apache-2.0。
