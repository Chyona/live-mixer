package com.yihuijian.mobile.core.data

object MockData {
    val prompts = listOf(
        PromptOption("default", "默认提示词", "高光切片 · 每 30 分钟 1 条"),
        PromptOption("sales", "带货切片", "突出卖点与转化话术"),
        PromptOption("knowledge", "知识干货", "保留完整观点与结论"),
    )

    val models = listOf(
        ModelOption("auto", "自动", "沿用默认模型 qwen3.8-flash"),
        ModelOption("qwen", "qwen3.8-flash", "通义千问 · 输入 ¥0.8 / 输出 ¥2（元/百万 token）"),
        ModelOption("deepseek", "deepseek-v3.2", "深度求索 · 输入 ¥2 / 输出 ¥8（元/百万 token）"),
    )

    val oralTemplates = listOf(
        OralTemplate("qingtou", "清透讲解", "干净留白 · 轻字幕", true, 0xFF6E8BFF),
        OralTemplate("shengxue", "升学规划", "干货拆解 · 关键词标注", true, 0xFF3982F6),
        OralTemplate("news", "新闻播报", "资讯快读 · 即将上线", false, 0xFF5A637A),
        OralTemplate("sales", "带货种草", "卖点清单 · 即将上线", false, 0xFF5A637A),
        OralTemplate("story", "故事叙述", "口播字幕 · 即将上线", false, 0xFF5A637A),
        OralTemplate("minimal", "极简字幕", "大字幕 · 即将上线", false, 0xFF5A637A),
        OralTemplate("interview", "访谈精剪", "双栏排版 · 即将上线", false, 0xFF5A637A),
    )

    val avatars = listOf(
        AvatarOption("a1", "知性主播", "知", 0xFF3A4B8F, 0xFF1A2145),
        AvatarOption("a2", "商务顾问", "商", 0xFF2D5A58, 0xFF142C2C),
        AvatarOption("a3", "财经讲师", "财", 0xFF4A3A6B, 0xFF211A33),
        AvatarOption("a4", "亲切学姐", "学", 0xFF5A3D3A, 0xFF2A1B1A),
    )

    val myAvatars = listOf(
        AvatarOption("ma1", "我的形象 · 正脸 01", "我", 0xFF31456E, 0xFF16203A),
    )

    val digitalVoices = listOf(
        DigitalVoice("v1", "温柔知性", "中文 · 女声", "自然亲切，适合知识讲解"),
        DigitalVoice("v2", "沉稳商务", "中文 · 男声", "稳重可信，适合商业内容"),
        DigitalVoice("v3", "活力少女", "中文 · 女声", "轻快有感染力，适合种草"),
        DigitalVoice("v4", "磁性旁白", "中文 · 男声", "低沉有质感，适合纪录片"),
        DigitalVoice("v5", "知心姐姐", "中文 · 女声", "温柔陪伴，适合情感与成长"),
    )

    val myVoices = listOf(
        DigitalVoice("mv1", "我的声音 · 晓雯", "克隆音色 · 中文女声", "云端同步的克隆音色"),
    )

    val digitalTemplates = listOf("知识付费", "商业认知", "财经金融")

    const val GENERATED_SCRIPT =
        "大家好，今天想和你聊一个很多人忽略的问题：为什么你每天都很忙，却总觉得没有进步？其实不是不够努力，而是没有把时间放在真正重要的事情上。接下来三分钟，我会分享三个可以立刻用起来的方法，帮你找到自己的节奏。第一，先做减法。把每天要做的事情列出来，只保留最重要的三件，其余全部延后。第二，给每件事设定明确的完成标准，避免在细节上反复消耗。第三，每天结束前花五分钟复盘：今天哪件事最值得，哪件事可以明天做得更好。坚持两周，你会明显感觉到自己的专注力和产出都在提升。如果这期内容对你有帮助，记得点赞收藏，我们下期见。"

    val mixcutVoices = listOf(
        MixcutVoice("mc1", "温柔亲切", "中文", "女声", "知识讲解"),
        MixcutVoice("mc2", "新闻播报", "中文", "男声", "资讯播报"),
        MixcutVoice("mc3", "活力解说", "中文", "女声", "带货种草"),
        MixcutVoice("mc4", "沉稳旁白", "中文", "男声", "纪录片"),
        MixcutVoice("mc5", "Allison", "外语", "女声", "英文解说"),
        MixcutVoice("mc6", "Ryan", "外语", "男声", "英文旁白"),
    )

    const val MIXCUT_SAMPLE_COPY =
        "双十二快到了，这期给你整理了三件真正值得入手的数码好物。第一件是降噪耳机，通勤路上戴上它，世界瞬间安静；第二件是便携充电宝，小巧但容量够用一整天；第三件是桌面补光灯，拍视频、开视频会议都更上镜。这三件都不贵，但能实打实提升日常体验。链接放在主页，按需入手就好。"

    val copyByStyle = mapOf(
        "种草" to MIXCUT_SAMPLE_COPY,
        "评测" to "今天认真测评一款最近很火的桌面补光灯。先说结论：亮度够、体积小、显色也稳，拍视频和开视频会议都更上镜。接下来从亮度、续航和便携性三个方面逐个来看。亮度三档可调，最亮档在晚上也完全够用；续航大约六小时，Type-C 充电半小时能用一整天；重量只有两百克，放进包里几乎没有负担。如果你也经常在室内拍内容，这款值得考虑。",
        "故事" to "上周有个朋友问我，为什么他每天拍素材、剪视频，账号却一直没起色。我翻了他的主页才发现，问题不在勤奋，而在每条视频都想讲太多事情。后来我建议他每条只讲一件事，开头三秒直接给结论，中间用素材佐证，结尾留一个简单的问题。三周之后，他的完播率提升了一倍。创作从来不是做加法，而是先把一件事讲透。",
    )

    fun initialSources(now: Long): List<Source> = listOf(
        Source(
            id = "s1",
            title = "新品发布会直播回放",
            kind = SourceKind.Local,
            status = SourceStatus.Ready,
            progress = 100f,
            duration = "02:46:08",
            durationSec = 9968,
            resolution = "1080p · 60fps",
            createdAt = now - 60 * 60 * 1000L,
            cover = 0,
        ),
        Source(
            id = "s2",
            title = "双十二带货专场直播",
            kind = SourceKind.Live,
            status = SourceStatus.Ready,
            progress = 100f,
            duration = "01:12:30",
            durationSec = 4350,
            resolution = "1080p · 30fps",
            createdAt = now - 5 * 60 * 60 * 1000L,
            cover = 3,
        ),
    )

    fun initialWorks(now: Long): List<Work> = listOf(
        Work(
            id = "w1",
            title = "直播高光 · 三分钟讲透直播切片",
            kind = TaskType.Clip,
            durationSec = 42,
            createdAt = now - 15 * 60 * 1000L,
            cover = 0,
            caption = WorkCaption(
                title = "直播切片不是简单裁剪，选对片段才是关键",
                desc = "3 分钟讲透直播切片的核心逻辑：ASR 转写、AI 选片、成片一次生成。",
                topics = listOf("#直播切片", "#短视频运营", "#AI剪辑"),
            ),
            detail = listOf(
                "来源：新品发布会直播回放",
                "画幅：9:16 竖屏（1080 × 1920）",
                "批次：6 条成片中的第 1 条",
                "ASR 转写：02:46:08 · 3 段并发",
                "AI 选片：按目标条数均分时间窗",
                "输出：9:16 竖屏 MP4 成片",
            ),
        ),
        Work(
            id = "w2",
            title = "口播包装 · 为什么你的直播没有流量",
            kind = TaskType.Oral,
            durationSec = 58,
            createdAt = now - 2 * 60 * 60 * 1000L,
            cover = 1,
            caption = WorkCaption(
                title = "为什么你的直播没有流量？先检查这三件事",
                desc = "一段真人口播，加上清透讲解模板与相关素材包装，3 分钟找到直播间冷启动的关键。",
                topics = listOf("#直播运营", "#口播", "#短视频干货"),
            ),
            detail = listOf(
                "模板：清透讲解",
                "相关素材：4 个",
                "声音包装：BGM 开 · 音效 开 · 剪气口 开",
                "输出：9:16 竖屏 MP4 成片（自动保存到相册）",
            ),
        ),
        Work(
            id = "w3",
            title = "数字人口播 · 知识付费三分钟开场",
            kind = TaskType.Digital,
            durationSec = 65,
            createdAt = now - 26 * 60 * 60 * 1000L,
            cover = 2,
            caption = WorkCaption(
                title = "知识付费口播开场，三分钟抓住听众注意力",
                desc = "用数字人形象与温柔知性音色生成的口播成片，适合课程与专栏开场。",
                topics = listOf("#数字人", "#知识付费", "#口播文案"),
            ),
            detail = listOf(
                "形象：知性主播",
                "音色：温柔知性 · 语速 1.0×",
                "模板：知识付费",
                "画幅：9:16 竖屏（1080 × 1920）",
                "口播稿：deepseek-flash 生成",
            ),
        ),
        Work(
            id = "w4",
            title = "混剪 · 双十二数码好物推荐",
            kind = TaskType.Mixcut,
            durationSec = 36,
            createdAt = now - 3 * 24 * 60 * 60 * 1000L,
            cover = 3,
            caption = WorkCaption(
                title = "双十二数码好物清单，这三件值得入手",
                desc = "多段素材 + 口播文案 + 音色，一键生成带字幕、音效与 BGM 的混剪成片。",
                topics = listOf("#双十二", "#数码好物", "#好物推荐"),
            ),
            detail = listOf(
                "音色：温柔亲切",
                "镜头匹配：13 个镜头",
                "字幕：关键词高亮 · 卡点音效 · 情绪 BGM",
                "输出：9:16 竖屏 MP4 成片",
            ),
        ),
        Work(
            id = "w5",
            title = "直播高光 · 连麦答疑名场面",
            kind = TaskType.Clip,
            durationSec = 51,
            createdAt = now - 2 * 24 * 60 * 60 * 1000L,
            cover = 4,
            caption = WorkCaption(
                title = "连麦答疑名场面：一句话讲清楚直播间留存",
                desc = "直播切片自动选出的高互动片段，已导出为 9:16 竖屏成片。",
                topics = listOf("#直播切片", "#连麦", "#直播干货"),
            ),
            detail = listOf(
                "来源：连麦答疑专场",
                "画幅：9:16 竖屏（1080 × 1920）",
                "批次：4 条成片中的第 1 条",
                "输出：9:16 竖屏 MP4 成片",
            ),
        ),
    )

    fun initialTasks(now: Long): List<Task> = listOf(
        Task(
            id = "t-init-1",
            type = TaskType.Clip,
            title = "一键成片 · 新品发布会直播回放",
            subtitle = "默认提示词 · 6 条成片",
            stages = stageTemplates.getValue(TaskType.Clip),
            thresholds = stageThresholds.getValue(TaskType.Clip),
            progress = 100f,
            status = TaskStatus.Done,
            elapsed = 1180.0,
            createdAt = now - 16 * 60 * 1000L,
            workId = "w1",
            sourceId = "s1",
            resultCount = 6,
        ),
        Task(
            id = "t-init-2",
            type = TaskType.Clip,
            title = "一键成片 · 连麦答疑专场",
            subtitle = "知识干货 · 4 条成片",
            stages = stageTemplates.getValue(TaskType.Clip),
            thresholds = stageThresholds.getValue(TaskType.Clip),
            progress = 100f,
            status = TaskStatus.Done,
            elapsed = 940.0,
            createdAt = now - 2 * 24 * 60 * 60 * 1000L,
            workId = "w5",
            resultCount = 4,
        ),
        Task(
            id = "t-init-3",
            type = TaskType.Mixcut,
            title = "智能混剪 · 双十二预热",
            subtitle = "8 个素材 · 温柔亲切",
            stages = stageTemplates.getValue(TaskType.Mixcut),
            thresholds = stageThresholds.getValue(TaskType.Mixcut),
            progress = 62f,
            status = TaskStatus.Failed,
            elapsed = 93.0,
            createdAt = now - 45 * 60 * 1000L,
            failReason = "云端渲染超时（RENDER_TIMEOUT），已完成的配音与镜头匹配已保留，重试将从断点继续。",
        ),
    )

    val stageTemplates: Map<TaskType, List<TaskStage>> = mapOf(
        TaskType.Clip to listOf(
            TaskStage(
                "ASR 分段识别",
                listOf(
                    "提取对齐音频（16 kHz 单声道）",
                    "规划分片：本场分为 3 段，最多 5 段并发",
                    "分段识别进行中 · 进度为估算，实际以服务返回为准",
                ),
            ),
            TaskStage(
                "AI 选片",
                listOf(
                    "按目标条数均分为等长时间窗，最多 3 个窗口并发",
                    "实时思考：正在挑选冲突强、信息密度高的片段",
                    "正在汇总候选切片与字幕",
                ),
            ),
            TaskStage(
                "生成成片",
                listOf(
                    "最多 3 条成片并行渲染",
                    "按 9:16 · 1080 × 1920 合成成片 → 添加字幕",
                    "添加音效 → 添加 BGM → 云渲染",
                ),
            ),
        ),
        TaskType.Oral to listOf(
            TaskStage("理解口播", listOf("分析口播语义与节奏", "识别可插入 B-Roll 的语义点")),
            TaskStage("匹配素材", listOf("按口播语义匹配相关素材", "没有相关素材时按纯口播成片")),
            TaskStage("智能包装", listOf("清透讲解模板 · 字幕与关键词标注", "BGM / 音效 / 剪气口处理")),
            TaskStage("渲染成片", listOf("合成 9:16 · 1080 × 1920 竖屏成片", "输出 MP4 并自动保存到相册")),
        ),
        TaskType.Digital to listOf(
            TaskStage("解析与上传", listOf("解析口播稿与模板参数", "上传形象与声音配置")),
            TaskStage("语音合成", listOf("按当前语速合成配音", "生成逐字时间轴")),
            TaskStage("视频对口型", listOf("驱动数字人形象口型", "匹配表情与镜头节奏")),
            TaskStage(
                "包装与云渲染",
                listOf("套用模板字幕与包装", "合成 9:16 · 1080 × 1920 竖屏成片", "输出 MP4 成片"),
            ),
        ),
        TaskType.Mixcut to listOf(
            TaskStage("解析文案", listOf("拆分口播文案句读", "提取镜头匹配关键词")),
            TaskStage("生成配音", listOf("按所选音色合成配音", "生成字幕时间轴")),
            TaskStage("匹配画面", listOf("按语义从素材库挑选镜头", "自动裁切与对齐节奏")),
            TaskStage("字幕与音效", listOf("关键词高亮字幕", "卡点音效与情绪 BGM")),
            TaskStage("渲染成片", listOf("合成 9:16 · 1080 × 1920 竖屏成片", "交付 MP4 成片")),
        ),
    )

    val stageThresholds: Map<TaskType, List<Int>> = mapOf(
        TaskType.Clip to listOf(35, 70, 100),
        TaskType.Oral to listOf(25, 50, 75, 100),
        TaskType.Digital to listOf(25, 50, 75, 100),
        TaskType.Mixcut to listOf(20, 40, 60, 80, 100),
    )

    val taskDurationSec: Map<TaskType, Double> = mapOf(
        TaskType.Clip to 9.0,
        TaskType.Oral to 8.0,
        TaskType.Digital to 9.0,
        TaskType.Mixcut to 8.5,
    )

    val generatedWorks: Map<TaskType, GeneratedPreset> = mapOf(
        TaskType.Clip to GeneratedPreset(
            titles = listOf("直播高光 · 转化话术拆解", "直播高光 · 开场留人技巧", "直播高光 · 产品卖点讲解"),
            captions = listOf(
                WorkCaption(
                    "直播间留人，不靠喊麦靠节奏",
                    "AI 从直播回放中自动选出的高转化片段，开场 3 秒直接给结论。",
                    listOf("#直播切片", "#直播运营", "#涨粉"),
                ),
                WorkCaption(
                    "这套转化话术，直播间成交率翻倍",
                    "从产品介绍到促单，完整展示一套可复用的话术结构。",
                    listOf("#直播带货", "#话术", "#电商运营"),
                ),
            ),
            durationSec = listOf(42, 38, 47),
            detail = { count ->
                listOf(
                    "批次：已生成 ${count ?: 6} 条成片",
                    "画幅：9:16 竖屏（1080 × 1920）",
                    "ASR 转写完成 · AI 选片完成",
                    "输出：9:16 竖屏 MP4 成片（自动保存到相册）",
                )
            },
        ),
        TaskType.Oral to GeneratedPreset(
            titles = listOf("口播包装 · 三个方法提升直播间停留", "口播包装 · 新手也能做好口播", "口播包装 · 口播节奏怎么练"),
            captions = listOf(
                WorkCaption(
                    "三个方法，让你的直播间停留时长翻倍",
                    "真人口播 + 清透讲解模板，帮你把观点讲得更有节奏。",
                    listOf("#口播", "#直播运营", "#短视频"),
                ),
                WorkCaption(
                    "新手做口播，先把这三件事做好",
                    "不用复杂设备，一段口播也能做出干净的包装成片。",
                    listOf("#口播技巧", "#新手入门"),
                ),
            ),
            durationSec = listOf(58, 51, 63),
            detail = {
                listOf(
                    "模板：清透讲解",
                    "相关素材：按口播语义自动匹配 B-Roll",
                    "声音包装：BGM 开 · 音效 开 · 剪气口 开",
                    "输出：9:16 竖屏 MP4 成片（自动保存到相册）",
                )
            },
        ),
        TaskType.Digital to GeneratedPreset(
            titles = listOf("数字人口播 · 知识付费开场白", "数字人口播 · 商业认知拆解", "数字人口播 · 每日财经简报"),
            captions = listOf(
                WorkCaption(
                    "每日财经简报：三分钟看懂今天的市场",
                    "数字人讲师 + 温柔知性音色，适合日更栏目与课程导语。",
                    listOf("#数字人", "#财经", "#口播"),
                ),
                WorkCaption(
                    "商业认知：为什么好产品也需要好叙事",
                    "AI 生成口播稿，数字人形象稳定输出，保持栏目更新节奏。",
                    listOf("#商业认知", "#数字人口播"),
                ),
            ),
            durationSec = listOf(65, 72, 60),
            detail = {
                listOf(
                    "形象：知性主播",
                    "音色：温柔知性 · 语速 1.0×",
                    "口播稿：deepseek-flash 生成",
                    "画幅：9:16 竖屏（1080 × 1920）",
                    "输出：9:16 竖屏 MP4 成片",
                )
            },
        ),
        TaskType.Mixcut to GeneratedPreset(
            titles = listOf("混剪 · 冬季好物清单", "混剪 · 三分钟看懂新品亮点", "混剪 · 门店探店快剪"),
            captions = listOf(
                WorkCaption(
                    "冬季好物清单，这几件闭眼入",
                    "多段素材智能匹配，文案、配音、字幕与音效一次完成。",
                    listOf("#好物推荐", "#混剪", "#短视频"),
                ),
                WorkCaption(
                    "三分钟看懂新品亮点",
                    "自动匹配镜头与字幕，一键交付 9:16 竖屏成片。",
                    listOf("#新品推荐", "#混剪"),
                ),
            ),
            durationSec = listOf(36, 41, 33),
            detail = {
                listOf(
                    "音色：温柔亲切",
                    "镜头匹配：按文案语义自动挑选素材",
                    "字幕：关键词高亮 · 卡点音效 · 情绪 BGM",
                    "输出：9:16 竖屏 MP4 成片",
                )
            },
        ),
    )

    fun createWorkFromTask(task: Task, index: Int, now: Long): Work {
        val preset = generatedWorks.getValue(task.type)
        val titleIndex = index % preset.titles.size
        val caption = preset.captions[index % preset.captions.size]
        val detail = if (task.type == TaskType.Clip) {
            listOf("来源：${task.title.removePrefix("一键成片 · ")}") + preset.detail(task.resultCount)
        } else {
            preset.detail(null)
        }
        return Work(
            id = "w-$now-${(0..999).random()}",
            title = preset.titles[titleIndex],
            kind = task.type,
            durationSec = preset.durationSec[titleIndex % preset.durationSec.size],
            createdAt = now,
            cover = (index + 1) % Covers.gradients.size,
            caption = caption.copy(topics = caption.topics.toList()),
            detail = detail,
        )
    }
}
