import Foundation

struct PipelinePrompt: Identifiable, Equatable {
    let id: String
    let name: String
    let desc: String
}

struct PipelineModel: Identifiable, Equatable {
    let id: String
    let name: String
    let desc: String
}

struct OralTemplate: Identifiable, Equatable {
    let id: String
    let name: String
    let desc: String
    let available: Bool
    let accent: UInt32
}

struct AvatarItem: Identifiable, Equatable {
    let id: String
    let name: String
    let initial: String
    let tone: Int
}

struct VoiceItem: Identifiable, Equatable {
    let id: String
    let name: String
    let tag: String
    let desc: String
}

struct MixcutVoice: Identifiable, Equatable {
    let id: String
    let name: String
    let lang: String
    let gender: String
    let scene: String

    var summary: String { "\(lang) · \(gender) · \(scene)" }
}

struct MixcutMaterial: Identifiable, Equatable {
    let id: String
    let type: MixcutMaterialType
    let tone: Int
}

enum MixcutMaterialType: String {
    case video
    case image

    var label: String { self == .video ? "视频" : "图片" }
}

enum MixcutStyle: String, CaseIterable {
    case planting = "种草"
    case review = "评测"
    case story = "故事"

    var copy: String {
        switch self {
        case .planting: return MockData.mixcutSampleCopy
        case .review:
            return "今天认真测评一款最近很火的桌面补光灯。先说结论：亮度够、体积小、显色也稳，拍视频和开视频会议都更上镜。接下来从亮度、续航和便携性三个方面逐个来看。亮度三档可调，最亮档在晚上也完全够用；续航大约六小时，Type-C 充电半小时能用一整天；重量只有两百克，放进包里几乎没有负担。如果你也经常在室内拍内容，这款值得考虑。"
        case .story:
            return "上周有个朋友问我，为什么他每天拍素材、剪视频，账号却一直没起色。我翻了他的主页才发现，问题不在勤奋，而在每条视频都想讲太多事情。后来我建议他每条只讲一件事，开头三秒直接给结论，中间用素材佐证，结尾留一个简单的问题。三周之后，他的完播率提升了一倍。创作从来不是做加法，而是先把一件事讲透。"
        }
    }
}

enum MockData {
    static let coversCount = 6

    static let initialSources: [SourceItem] = {
        let now = Date()
        return [
            SourceItem(
                id: "s1",
                title: "新品发布会直播回放",
                kind: .local,
                status: .ready,
                progress: 100,
                duration: "02:46:08",
                durationSec: 9968,
                resolution: "1080p · 60fps",
                createdAt: now.addingTimeInterval(-60 * 60),
                cover: 0
            ),
            SourceItem(
                id: "s2",
                title: "双十二带货专场直播",
                kind: .live,
                status: .ready,
                progress: 100,
                duration: "01:12:30",
                durationSec: 4350,
                resolution: "1080p · 30fps",
                createdAt: now.addingTimeInterval(-5 * 60 * 60),
                cover: 3
            )
        ]
    }()

    static let initialWorks: [WorkItem] = {
        let now = Date()
        return [
            WorkItem(
                id: "w1",
                title: "直播高光 · 三分钟讲透直播切片",
                kind: .clip,
                durationSec: 42,
                createdAt: now.addingTimeInterval(-15 * 60),
                cover: 0,
                caption: WorkCaption(
                    title: "直播切片不是简单裁剪，选对片段才是关键",
                    desc: "3 分钟讲透直播切片的核心逻辑：ASR 转写、AI 选片、成片一次生成。",
                    topics: ["#直播切片", "#短视频运营", "#AI剪辑"]
                ),
                detail: [
                    "来源：新品发布会直播回放",
                    "画幅：9:16 竖屏（1080 × 1920）",
                    "批次：6 条成片中的第 1 条",
                    "ASR 转写：02:46:08 · 3 段并发",
                    "AI 选片：按目标条数均分时间窗",
                    "输出：9:16 竖屏 MP4 成片"
                ]
            ),
            WorkItem(
                id: "w2",
                title: "口播包装 · 为什么你的直播没有流量",
                kind: .oral,
                durationSec: 58,
                createdAt: now.addingTimeInterval(-2 * 60 * 60),
                cover: 1,
                caption: WorkCaption(
                    title: "为什么你的直播没有流量？先检查这三件事",
                    desc: "一段真人口播，加上清透讲解模板与相关素材包装，3 分钟找到直播间冷启动的关键。",
                    topics: ["#直播运营", "#口播", "#短视频干货"]
                ),
                detail: [
                    "模板：清透讲解",
                    "相关素材：4 个",
                    "声音包装：BGM 开 · 音效 开 · 剪气口 开",
                    "输出：9:16 竖屏 MP4 成片（自动保存到相册）"
                ]
            ),
            WorkItem(
                id: "w3",
                title: "数字人口播 · 知识付费三分钟开场",
                kind: .digital,
                durationSec: 65,
                createdAt: now.addingTimeInterval(-26 * 60 * 60),
                cover: 2,
                caption: WorkCaption(
                    title: "知识付费口播开场，三分钟抓住听众注意力",
                    desc: "用数字人形象与温柔知性音色生成的口播成片，适合课程与专栏开场。",
                    topics: ["#数字人", "#知识付费", "#口播文案"]
                ),
                detail: [
                    "形象：知性主播",
                    "音色：温柔知性 · 语速 1.0×",
                    "模板：知识付费",
                    "画幅：9:16 竖屏（1080 × 1920）",
                    "口播稿：deepseek-flash 生成"
                ]
            ),
            WorkItem(
                id: "w4",
                title: "混剪 · 双十二数码好物推荐",
                kind: .mixcut,
                durationSec: 36,
                createdAt: now.addingTimeInterval(-3 * 24 * 60 * 60),
                cover: 3,
                caption: WorkCaption(
                    title: "双十二数码好物清单，这三件值得入手",
                    desc: "多段素材 + 口播文案 + 音色，一键生成带字幕、音效与 BGM 的混剪成片。",
                    topics: ["#双十二", "#数码好物", "#好物推荐"]
                ),
                detail: [
                    "音色：温柔亲切",
                    "镜头匹配：13 个镜头",
                    "字幕：关键词高亮 · 卡点音效 · 情绪 BGM",
                    "输出：9:16 竖屏 MP4 成片"
                ]
            ),
            WorkItem(
                id: "w5",
                title: "直播高光 · 连麦答疑名场面",
                kind: .clip,
                durationSec: 51,
                createdAt: now.addingTimeInterval(-2 * 24 * 60 * 60),
                cover: 4,
                caption: WorkCaption(
                    title: "连麦答疑名场面：一句话讲清楚直播间留存",
                    desc: "直播切片自动选出的高互动片段，已导出为 9:16 竖屏成片。",
                    topics: ["#直播切片", "#连麦", "#直播干货"]
                ),
                detail: [
                    "来源：连麦答疑专场",
                    "画幅：9:16 竖屏（1080 × 1920）",
                    "批次：4 条成片中的第 1 条",
                    "输出：9:16 竖屏 MP4 成片"
                ]
            )
        ]
    }()

    static let initialTasks: [CreationTask] = {
        let now = Date()
        return [
            CreationTask(
                id: "t-init-1",
                type: .clip,
                title: "一键成片 · 新品发布会直播回放",
                subtitle: "默认提示词 · 6 条成片",
                stages: [
                    TaskStage(label: "ASR 分段识别", logs: []),
                    TaskStage(label: "AI 选片", logs: []),
                    TaskStage(label: "生成成片", logs: [])
                ],
                thresholds: [35, 70, 100],
                progress: 100,
                status: .done,
                elapsed: 1180,
                createdAt: now.addingTimeInterval(-16 * 60),
                workId: "w1",
                sourceId: "s1",
                resultCount: 6
            ),
            CreationTask(
                id: "t-init-2",
                type: .clip,
                title: "一键成片 · 连麦答疑专场",
                subtitle: "知识干货 · 4 条成片",
                stages: [
                    TaskStage(label: "ASR 分段识别", logs: []),
                    TaskStage(label: "AI 选片", logs: []),
                    TaskStage(label: "生成成片", logs: [])
                ],
                thresholds: [35, 70, 100],
                progress: 100,
                status: .done,
                elapsed: 940,
                createdAt: now.addingTimeInterval(-2 * 24 * 60 * 60),
                workId: "w5",
                resultCount: 4
            ),
            CreationTask(
                id: "t-init-3",
                type: .mixcut,
                title: "智能混剪 · 双十二预热",
                subtitle: "8 个素材 · 温柔亲切",
                stages: [
                    TaskStage(label: "解析文案", logs: []),
                    TaskStage(label: "生成配音", logs: []),
                    TaskStage(label: "匹配画面", logs: []),
                    TaskStage(label: "字幕与音效", logs: []),
                    TaskStage(label: "渲染成片", logs: [])
                ],
                thresholds: [20, 40, 60, 80, 100],
                progress: 62,
                status: .failed,
                elapsed: 93,
                createdAt: now.addingTimeInterval(-45 * 60),
                failReason: "云端渲染超时（RENDER_TIMEOUT），已完成的配音与镜头匹配已保留，重试将从断点继续。"
            )
        ]
    }()

    static let stageTemplates: [TaskType: [TaskStage]] = [
        .clip: [
            TaskStage(label: "ASR 分段识别", logs: [
                "提取对齐音频（16 kHz 单声道）",
                "规划分片：本场分为 3 段，最多 5 段并发",
                "分段识别进行中 · 进度为估算，实际以服务返回为准"
            ]),
            TaskStage(label: "AI 选片", logs: [
                "按目标条数均分为等长时间窗，最多 3 个窗口并发",
                "实时思考：正在挑选冲突强、信息密度高的片段",
                "正在汇总候选切片与字幕"
            ]),
            TaskStage(label: "生成成片", logs: [
                "最多 3 条成片并行渲染",
                "按 9:16 · 1080 × 1920 合成成片 → 添加字幕",
                "添加音效 → 添加 BGM → 云渲染"
            ])
        ],
        .oral: [
            TaskStage(label: "理解口播", logs: [
                "分析口播语义与节奏",
                "识别可插入 B-Roll 的语义点"
            ]),
            TaskStage(label: "匹配素材", logs: [
                "按口播语义匹配相关素材",
                "没有相关素材时按纯口播成片"
            ]),
            TaskStage(label: "智能包装", logs: [
                "清透讲解模板 · 字幕与关键词标注",
                "BGM / 音效 / 剪气口处理"
            ]),
            TaskStage(label: "渲染成片", logs: [
                "合成 9:16 · 1080 × 1920 竖屏成片",
                "输出 MP4 并自动保存到相册"
            ])
        ],
        .digital: [
            TaskStage(label: "解析与上传", logs: [
                "解析口播稿与模板参数",
                "上传形象与声音配置"
            ]),
            TaskStage(label: "语音合成", logs: [
                "按当前语速合成配音",
                "生成逐字时间轴"
            ]),
            TaskStage(label: "视频对口型", logs: [
                "驱动数字人形象口型",
                "匹配表情与镜头节奏"
            ]),
            TaskStage(label: "包装与云渲染", logs: [
                "套用模板字幕与包装",
                "合成 9:16 · 1080 × 1920 竖屏成片",
                "输出 MP4 成片"
            ])
        ],
        .mixcut: [
            TaskStage(label: "解析文案", logs: [
                "拆分口播文案句读",
                "提取镜头匹配关键词"
            ]),
            TaskStage(label: "生成配音", logs: [
                "按所选音色合成配音",
                "生成字幕时间轴"
            ]),
            TaskStage(label: "匹配画面", logs: [
                "按语义从素材库挑选镜头",
                "自动裁切与对齐节奏"
            ]),
            TaskStage(label: "字幕与音效", logs: [
                "关键词高亮字幕",
                "卡点音效与情绪 BGM"
            ]),
            TaskStage(label: "渲染成片", logs: [
                "合成 9:16 · 1080 × 1920 竖屏成片",
                "交付 MP4 成片"
            ])
        ]
    ]

    static let stageThresholds: [TaskType: [Double]] = [
        .clip: [35, 70, 100],
        .oral: [25, 50, 75, 100],
        .digital: [25, 50, 75, 100],
        .mixcut: [20, 40, 60, 80, 100]
    ]

    static let pipelinePrompts: [PipelinePrompt] = [
        PipelinePrompt(id: "default", name: "默认提示词", desc: "高光切片 · 每 30 分钟 1 条"),
        PipelinePrompt(id: "sales", name: "带货切片", desc: "突出卖点与转化话术"),
        PipelinePrompt(id: "knowledge", name: "知识干货", desc: "保留完整观点与结论")
    ]

    static let pipelineModels: [PipelineModel] = [
        PipelineModel(id: "auto", name: "自动", desc: "沿用默认模型 qwen3.8-flash"),
        PipelineModel(id: "qwen", name: "qwen3.8-flash", desc: "通义千问 · 输入 ¥0.8 / 输出 ¥2（元/百万 token）"),
        PipelineModel(id: "deepseek", name: "deepseek-v3.2", desc: "深度求索 · 输入 ¥2 / 输出 ¥8（元/百万 token）")
    ]

    static let oralTemplates: [OralTemplate] = [
        OralTemplate(id: "qingtou", name: "清透讲解", desc: "干净留白 · 轻字幕", available: true, accent: 0x6E8BFF),
        OralTemplate(id: "shengxue", name: "升学规划", desc: "干货拆解 · 关键词标注", available: true, accent: 0x3982F6),
        OralTemplate(id: "news", name: "新闻播报", desc: "资讯快读 · 即将上线", available: false, accent: 0x5A637A),
        OralTemplate(id: "sales", name: "带货种草", desc: "卖点清单 · 即将上线", available: false, accent: 0x5A637A),
        OralTemplate(id: "story", name: "故事叙述", desc: "口播字幕 · 即将上线", available: false, accent: 0x5A637A),
        OralTemplate(id: "minimal", name: "极简字幕", desc: "大字幕 · 即将上线", available: false, accent: 0x5A637A),
        OralTemplate(id: "interview", name: "访谈精剪", desc: "双栏排版 · 即将上线", available: false, accent: 0x5A637A)
    ]

    static let digitalAvatars: [AvatarItem] = [
        AvatarItem(id: "a1", name: "知性主播", initial: "知", tone: 0),
        AvatarItem(id: "a2", name: "商务顾问", initial: "商", tone: 1),
        AvatarItem(id: "a3", name: "财经讲师", initial: "财", tone: 2),
        AvatarItem(id: "a4", name: "亲切学姐", initial: "学", tone: 3)
    ]

    static let digitalMyAvatars: [AvatarItem] = [
        AvatarItem(id: "ma1", name: "我的形象 · 正脸 01", initial: "我", tone: 4)
    ]

    static let digitalVoices: [VoiceItem] = [
        VoiceItem(id: "v1", name: "温柔知性", tag: "中文 · 女声", desc: "自然亲切，适合知识讲解"),
        VoiceItem(id: "v2", name: "沉稳商务", tag: "中文 · 男声", desc: "稳重可信，适合商业内容"),
        VoiceItem(id: "v3", name: "活力少女", tag: "中文 · 女声", desc: "轻快有感染力，适合种草"),
        VoiceItem(id: "v4", name: "磁性旁白", tag: "中文 · 男声", desc: "低沉有质感，适合纪录片"),
        VoiceItem(id: "v5", name: "知心姐姐", tag: "中文 · 女声", desc: "温柔陪伴，适合情感与成长")
    ]

    static let digitalMyVoices: [VoiceItem] = [
        VoiceItem(id: "mv1", name: "我的声音 · 晓雯", tag: "克隆音色 · 中文女声", desc: "云端同步的克隆音色")
    ]

    static let digitalTemplates = ["知识付费", "商业认知", "财经金融"]

    static let generatedScript = "大家好，今天想和你聊一个很多人忽略的问题：为什么你每天都很忙，却总觉得没有进步？其实不是不够努力，而是没有把时间放在真正重要的事情上。接下来三分钟，我会分享三个可以立刻用起来的方法，帮你找到自己的节奏。第一，先做减法。把每天要做的事情列出来，只保留最重要的三件，其余全部延后。第二，给每件事设定明确的完成标准，避免在细节上反复消耗。第三，每天结束前花五分钟复盘：今天哪件事最值得，哪件事可以明天做得更好。坚持两周，你会明显感觉到自己的专注力和产出都在提升。如果这期内容对你有帮助，记得点赞收藏，我们下期见。"

    static let mixcutVoices: [MixcutVoice] = [
        MixcutVoice(id: "mc1", name: "温柔亲切", lang: "中文", gender: "女声", scene: "知识讲解"),
        MixcutVoice(id: "mc2", name: "新闻播报", lang: "中文", gender: "男声", scene: "资讯播报"),
        MixcutVoice(id: "mc3", name: "活力解说", lang: "中文", gender: "女声", scene: "带货种草"),
        MixcutVoice(id: "mc4", name: "沉稳旁白", lang: "中文", gender: "男声", scene: "纪录片"),
        MixcutVoice(id: "mc5", name: "Allison", lang: "外语", gender: "女声", scene: "英文解说"),
        MixcutVoice(id: "mc6", name: "Ryan", lang: "外语", gender: "男声", scene: "英文旁白")
    ]

    static let mixcutSampleCopy = "双十二快到了，这期给你整理了三件真正值得入手的数码好物。第一件是降噪耳机，通勤路上戴上它，世界瞬间安静；第二件是便携充电宝，小巧但容量够用一整天；第三件是桌面补光灯，拍视频、开视频会议都更上镜。这三件都不贵，但能实打实提升日常体验。链接放在主页，按需入手就好。"

    static func generatedWork(for task: CreationTask, index: Int) -> WorkItem {
        let generated = GeneratedWorkCopy.forType(task.type)
        let i = index % generated.titles.count
        let title = generated.titles[i]
        let caption = generated.captions[index % generated.captions.count]
        let duration = generated.durationSec[i % generated.durationSec.count]
        let timestamp = Int(Date().timeIntervalSince1970 * 1000)
        let suffix = Int.random(in: 0..<1000)
        let detail: [String]
        if task.type == .clip {
            let source = task.title.replacingOccurrences(of: "一键成片 · ", with: "")
            detail = ["来源：\(source)"] + generated.detail(task.resultCount)
        } else {
            detail = generated.detail(nil)
        }
        return WorkItem(
            id: "w-\(timestamp)-\(suffix)",
            title: title,
            kind: task.type,
            durationSec: duration,
            createdAt: Date(),
            cover: (index + 1) % coversCount,
            caption: caption,
            detail: detail
        )
    }
}

private struct GeneratedWorkCopy {
    let titles: [String]
    let captions: [WorkCaption]
    let durationSec: [Int]
    let detail: (Int?) -> [String]

    static func forType(_ type: TaskType) -> GeneratedWorkCopy {
        switch type {
        case .clip:
            return GeneratedWorkCopy(
                titles: ["直播高光 · 转化话术拆解", "直播高光 · 开场留人技巧", "直播高光 · 产品卖点讲解"],
                captions: [
                    WorkCaption(
                        title: "直播间留人，不靠喊麦靠节奏",
                        desc: "AI 从直播回放中自动选出的高转化片段，开场 3 秒直接给结论。",
                        topics: ["#直播切片", "#直播运营", "#涨粉"]
                    ),
                    WorkCaption(
                        title: "这套转化话术，直播间成交率翻倍",
                        desc: "从产品介绍到促单，完整展示一套可复用的话术结构。",
                        topics: ["#直播带货", "#话术", "#电商运营"]
                    )
                ],
                durationSec: [42, 38, 47],
                detail: { count in
                    [
                        "批次：已生成 \(count ?? 6) 条成片",
                        "画幅：9:16 竖屏（1080 × 1920）",
                        "ASR 转写完成 · AI 选片完成",
                        "输出：9:16 竖屏 MP4 成片（自动保存到相册）"
                    ]
                }
            )
        case .oral:
            return GeneratedWorkCopy(
                titles: ["口播包装 · 三个方法提升直播间停留", "口播包装 · 新手也能做好口播", "口播包装 · 口播节奏怎么练"],
                captions: [
                    WorkCaption(
                        title: "三个方法，让你的直播间停留时长翻倍",
                        desc: "真人口播 + 清透讲解模板，帮你把观点讲得更有节奏。",
                        topics: ["#口播", "#直播运营", "#短视频"]
                    ),
                    WorkCaption(
                        title: "新手做口播，先把这三件事做好",
                        desc: "不用复杂设备，一段口播也能做出干净的包装成片。",
                        topics: ["#口播技巧", "#新手入门"]
                    )
                ],
                durationSec: [58, 51, 63],
                detail: { _ in
                    [
                        "模板：清透讲解",
                        "相关素材：按口播语义自动匹配 B-Roll",
                        "声音包装：BGM 开 · 音效 开 · 剪气口 开",
                        "输出：9:16 竖屏 MP4 成片（自动保存到相册）"
                    ]
                }
            )
        case .digital:
            return GeneratedWorkCopy(
                titles: ["数字人口播 · 知识付费开场白", "数字人口播 · 商业认知拆解", "数字人口播 · 每日财经简报"],
                captions: [
                    WorkCaption(
                        title: "每日财经简报：三分钟看懂今天的市场",
                        desc: "数字人讲师 + 温柔知性音色，适合日更栏目与课程导语。",
                        topics: ["#数字人", "#财经", "#口播"]
                    ),
                    WorkCaption(
                        title: "商业认知：为什么好产品也需要好叙事",
                        desc: "AI 生成口播稿，数字人形象稳定输出，保持栏目更新节奏。",
                        topics: ["#商业认知", "#数字人口播"]
                    )
                ],
                durationSec: [65, 72, 60],
                detail: { _ in
                    [
                        "形象：知性主播",
                        "音色：温柔知性 · 语速 1.0×",
                        "口播稿：deepseek-flash 生成",
                        "画幅：9:16 竖屏（1080 × 1920）",
                        "输出：9:16 竖屏 MP4 成片"
                    ]
                }
            )
        case .mixcut:
            return GeneratedWorkCopy(
                titles: ["混剪 · 冬季好物清单", "混剪 · 三分钟看懂新品亮点", "混剪 · 门店探店快剪"],
                captions: [
                    WorkCaption(
                        title: "冬季好物清单，这几件闭眼入",
                        desc: "多段素材智能匹配，文案、配音、字幕与音效一次完成。",
                        topics: ["#好物推荐", "#混剪", "#短视频"]
                    ),
                    WorkCaption(
                        title: "三分钟看懂新品亮点",
                        desc: "自动匹配镜头与字幕，一键交付 9:16 竖屏成片。",
                        topics: ["#新品推荐", "#混剪"]
                    )
                ],
                durationSec: [36, 41, 33],
                detail: { _ in
                    [
                        "音色：温柔亲切",
                        "镜头匹配：按文案语义自动挑选素材",
                        "字幕：关键词高亮 · 卡点音效 · 情绪 BGM",
                        "输出：9:16 竖屏 MP4 成片"
                    ]
                }
            )
        }
    }
}
