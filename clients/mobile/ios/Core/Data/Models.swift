import Foundation

enum LMAppInfo {
    static let name = "宜慧剪"
    static let version = "1.0.0"
    static let apiAddress = "https://api.jcaigc.cn/v1"
    static let apiKeyURL = "https://jcaigc.cn"
    static let capcutBase = "https://capcut-mate.jcaigc.cn/openapi/capcut-mate/v1"
    static let outputLabel = "9:16 竖屏"
    static let outputResolution = "1080 × 1920"
}

enum Tab: String, CaseIterable, Hashable {
    case home
    case works
    case tasks
    case profile

    var label: String {
        switch self {
        case .home: return "首页"
        case .works: return "成片"
        case .tasks: return "任务"
        case .profile: return "我的"
        }
    }
}

enum TaskType: String, CaseIterable, Hashable {
    case clip
    case oral
    case digital
    case mixcut

    var label: String {
        switch self {
        case .clip: return "直播切片"
        case .oral: return "智能口播"
        case .digital: return "数字人"
        case .mixcut: return "智能混剪"
        }
    }

    var pageTitle: String {
        switch self {
        case .clip: return "一键成片"
        case .oral: return "智能口播"
        case .digital: return "数字人口播"
        case .mixcut: return "智能混剪"
        }
    }

    /// Simulated duration of a full task, matching the prototype engine.
    var simulatedDuration: Double {
        switch self {
        case .clip: return 9
        case .oral: return 8
        case .digital: return 9
        case .mixcut: return 8.5
        }
    }
}

enum SourceKind: String, Hashable {
    case live
    case local

    var label: String { self == .live ? "直播" : "本地" }
}

enum SourceStatus: String, Hashable {
    case connecting
    case recording
    case ready
}

struct SourceItem: Identifiable, Equatable {
    let id: String
    var title: String
    var kind: SourceKind
    var status: SourceStatus
    var progress: Double
    var duration: String?
    var durationSec: Int?
    var resolution: String?
    var createdAt: Date
    var cover: Int
    var localPath: String = ""
    var recordedSec: Int = 0
}

struct WorkCaption: Equatable {
    var title: String
    var desc: String
    var topics: [String]
}

struct WorkItem: Identifiable, Equatable {
    let id: String
    var title: String
    var kind: TaskType
    var durationSec: Int
    var createdAt: Date
    var cover: Int
    var caption: WorkCaption
    var detail: [String]
    var localPath: String = ""
    var videoUrl: String = ""
}

enum TaskStatus: String, Hashable {
    case queued
    case running
    case done
    case failed
}

struct TaskStage: Equatable, Identifiable {
    var label: String
    var logs: [String]

    var id: String { label }
}

struct CreationTask: Identifiable, Equatable {
    let id: String
    var type: TaskType
    var title: String
    var subtitle: String?
    var stages: [TaskStage]
    var thresholds: [Double]
    var progress: Double
    var status: TaskStatus
    var elapsed: Double
    var createdAt: Date
    var failReason: String?
    var workId: String?
    var sourceId: String?
    var resultCount: Int?
    var promptId: String?
    var modelId: String?
    var workIds: [String] = []
}

struct ToastItem: Identifiable, Equatable {
    let id: Int
    var message: String
    var actionLabel: String?
    var actionRoute: Route?
}

enum Route: Hashable {
    case sourceLibrary
    case create
    case oral
    case digital
    case mixcut
    case progress(taskId: String)
    case work(workId: String)

    var screenKey: String {
        switch self {
        case .sourceLibrary: return "source-library"
        case .create: return "create"
        case .oral: return "oral"
        case .digital: return "digital"
        case .mixcut: return "mixcut"
        case .progress(let taskId): return "progress-\(taskId)"
        case .work(let workId): return "work-\(workId)"
        }
    }
}

struct StartClipOptions: Equatable {
    var promptId: String
    var promptName: String
    var modelId: String
    var modelName: String
    var count: Int
}

struct PromptEntry: Identifiable, Equatable {
    let id: String
    let name: String
    let desc: String
    let content: String
}

enum ModelCatalog {
    static let autoModel = "qwen3.8-flash"

    static let models: [PipelineModel] = [
        PipelineModel(id: "auto", name: "自动", desc: "默认 qwen3.8-flash · 阿里百炼"),
        PipelineModel(id: "qwen3.8-flash", name: "qwen3.8-flash", desc: "阿里百炼 · 输入 ¥0.8 / 输出 ¥2.7（元/百万 token）"),
        PipelineModel(id: "qwen3.8-max", name: "qwen3.8-max", desc: "阿里百炼 · 输入 ¥12 / 输出 ¥36（元/百万 token）"),
        PipelineModel(id: "deepseek-flash", name: "deepseek-flash", desc: "深度求索 · 输入 ¥0.04 / 输出 ¥8（元/百万 token）"),
        PipelineModel(id: "doubao-seed-2.1-pro", name: "doubao-seed-2.1-pro", desc: "火山方舟 · 输入 ¥3 / 输出 ¥15（元/百万 token）")
    ]

    static func modelId(_ optionId: String?) -> String {
        guard let optionId, !optionId.isEmpty, optionId != "auto" else { return autoModel }
        return optionId
    }
}

enum TaskRules {
    /// Index of the stage currently in progress. Matches the prototype's
    /// `Math.max(0, thresholds.findIndex(progress < threshold))`.
    static func currentStageIndex(_ task: CreationTask) -> Int {
        guard !task.stages.isEmpty else { return 0 }
        let raw = task.thresholds.firstIndex(where: { task.progress < $0 }) ?? -1
        return min(max(0, raw), task.stages.count - 1)
    }

    static func stageLabel(_ task: CreationTask) -> String {
        guard !task.stages.isEmpty else { return "" }
        return task.stages[currentStageIndex(task)].label
    }

    /// Stage index used by the progress timeline. A completed task marks every
    /// stage as done.
    static func displayStageIndex(_ task: CreationTask) -> Int {
        if task.status == .done { return task.stages.count }
        return currentStageIndex(task)
    }

    /// Progress value a failed task resumes from.
    static func retryStartProgress(_ task: CreationTask) -> Double {
        guard !task.thresholds.isEmpty else { return 0 }
        let raw = task.thresholds.firstIndex(where: { task.progress < $0 }) ?? -1
        let index = max(0, raw)
        return index == 0 ? 0 : task.thresholds[index - 1]
    }

    static func isActive(_ task: CreationTask) -> Bool {
        task.status == .running || task.status == .queued
    }
}

enum Formatters {
    static func pad2(_ value: Int) -> String {
        String(format: "%02d", max(0, value))
    }

    /// mm:ss
    static func clock(_ totalSec: Int) -> String {
        let safe = max(0, totalSec)
        return "\(pad2(safe / 60)):\(pad2(safe % 60))"
    }

    static func clock(_ totalSec: Double) -> String {
        clock(Int(totalSec))
    }

    /// HH:MM:SS
    static func hms(_ totalSec: Int) -> String {
        let safe = max(0, totalSec)
        return "\(pad2(safe / 3600)):\(pad2((safe % 3600) / 60)):\(pad2(safe % 60))"
    }

    static func parseDuration(_ label: String) -> Int {
        label.split(separator: ":").reduce(0) { partial, part in
            guard let value = Int(part) else { return partial }
            return partial * 60 + value
        }
    }

    static func relative(_ date: Date, now: Date = Date()) -> String {
        let minutes = Int(max(0, now.timeIntervalSince(date)) / 60)
        if minutes < 1 { return "刚刚" }
        if minutes < 60 { return "\(minutes) 分钟前" }
        let hours = minutes / 60
        if hours < 24 { return "\(hours) 小时前" }
        if hours < 48 { return "昨天" }
        return "\(hours / 24) 天前"
    }

    static func dateTime(_ date: Date) -> String {
        let calendar = Calendar.current
        let components = calendar.dateComponents([.month, .day, .hour, .minute, .second], from: date)
        let month = components.month ?? 1
        let day = components.day ?? 1
        let hour = components.hour ?? 0
        let minute = components.minute ?? 0
        let second = components.second ?? 0
        return "\(month)月\(day)日 \(pad2(hour)):\(pad2(minute)):\(pad2(second))"
    }

    static func dateLabel(_ date: Date = Date()) -> String {
        let weekdays = ["周日", "周一", "周二", "周三", "周四", "周五", "周六"]
        let calendar = Calendar.current
        let components = calendar.dateComponents([.month, .day, .weekday], from: date)
        let month = components.month ?? 1
        let day = components.day ?? 1
        let weekday = components.weekday ?? 1
        return "\(month)月\(day)日 \(weekdays[(weekday - 1 + 7) % 7])"
    }

    static func greeting(_ date: Date = Date()) -> String {
        let hour = Calendar.current.component(.hour, from: date)
        if hour < 12 { return "早上好" }
        if hour < 18 { return "下午好" }
        return "晚上好"
    }

    static func maskApiKey(_ key: String) -> String {
        if key.count <= 10 {
            return String(key.prefix(2)) + "••••"
        }
        return String(key.prefix(6)) + "••••" + String(key.suffix(4))
    }
}
