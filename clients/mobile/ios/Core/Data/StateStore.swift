import Foundation
import Security

struct PersistedState {
    var sources: [SourceItem] = []
    var tasks: [CreationTask] = []
    var works: [WorkItem] = []
}

final class StateStore {
    private let fileManager = FileManager.default
    let rootDir: URL
    let sourcesDir: URL
    let worksDir: URL
    let tempDir: URL
    private let stateFile: URL
    private let keychainService = "com.yihuijian.mobile"
    private let keychainAccount = "api_key"

    init() {
        let appSupport = fileManager.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSTemporaryDirectory())
        rootDir = appSupport.appendingPathComponent("LiveMix", isDirectory: true)
        sourcesDir = rootDir.appendingPathComponent("sources", isDirectory: true)
        worksDir = rootDir.appendingPathComponent("works", isDirectory: true)
        tempDir = rootDir.appendingPathComponent("tmp", isDirectory: true)
        stateFile = rootDir.appendingPathComponent("state.json")
        for dir in [rootDir, sourcesDir, worksDir, tempDir] {
            try? fileManager.createDirectory(at: dir, withIntermediateDirectories: true)
        }
    }

    // MARK: - API key (Keychain)

    func loadKey() -> String? {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: keychainService,
            kSecAttrAccount as String: keychainAccount,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne
        ]
        var item: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &item)
        guard status == errSecSuccess, let data = item as? Data,
              let value = String(data: data, encoding: .utf8) else { return nil }
        let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }

    func saveKey(_ key: String) {
        let data = Data(key.utf8)
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: keychainService,
            kSecAttrAccount as String: keychainAccount
        ]
        let attributes: [String: Any] = [
            kSecValueData as String: data,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlock
        ]
        let status = SecItemUpdate(query as CFDictionary, attributes as CFDictionary)
        if status == errSecItemNotFound {
            var addQuery = query
            addQuery[kSecValueData as String] = data
            addQuery[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlock
            SecItemAdd(addQuery as CFDictionary, nil)
        }
    }

    // MARK: - Prompts

    func loadPrompts() -> [PromptEntry] {
        guard let url = Bundle.main.url(forResource: "prompts", withExtension: "json"),
              let data = try? Data(contentsOf: url),
              let array = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]] else {
            return []
        }
        return array.map { item in
            PromptEntry(
                id: item["name"] as? String ?? "",
                name: item["name"] as? String ?? "",
                desc: item["note"] as? String ?? "",
                content: item["content"] as? String ?? ""
            )
        }
    }

    // MARK: - State persistence

    private struct DTOState: Codable {
        var sources: [DTOSource] = []
        var tasks: [DTOTask] = []
        var works: [DTOWork] = []
    }

    private struct DTOSource: Codable {
        var id: String
        var title: String
        var kind: String
        var status: String
        var progress: Double
        var duration: String?
        var durationSec: Int?
        var resolution: String?
        var createdAt: Double
        var cover: Int
        var localPath: String?
        var recordedSec: Int?
    }

    private struct DTOStage: Codable {
        var label: String
        var logs: [String]
    }

    private struct DTOTask: Codable {
        var id: String
        var type: String
        var title: String
        var subtitle: String?
        var stages: [DTOStage]
        var thresholds: [Double]
        var progress: Double
        var status: String
        var elapsed: Double
        var createdAt: Double
        var failReason: String?
        var workId: String?
        var sourceId: String?
        var resultCount: Int?
        var promptId: String?
        var modelId: String?
        var workIds: [String]?
    }

    private struct DTOCaption: Codable {
        var title: String
        var desc: String
        var topics: [String]
    }

    private struct DTOWork: Codable {
        var id: String
        var title: String
        var kind: String
        var durationSec: Int
        var createdAt: Double
        var cover: Int
        var caption: DTOCaption
        var detail: [String]
        var localPath: String?
        var videoUrl: String?
    }

    func load() -> PersistedState {
        guard let data = try? Data(contentsOf: stateFile),
              let dto = try? JSONDecoder().decode(DTOState.self, from: data) else {
            return PersistedState()
        }
        let sources: [SourceItem] = dto.sources.compactMap { item in
            guard let kind = SourceKind(rawValue: item.kind),
                  let status = SourceStatus(rawValue: item.status) else { return nil }
            return SourceItem(
                id: item.id,
                title: item.title,
                kind: kind,
                status: status,
                progress: item.progress,
                duration: item.duration,
                durationSec: item.durationSec,
                resolution: item.resolution,
                createdAt: Date(timeIntervalSince1970: item.createdAt),
                cover: item.cover,
                localPath: item.localPath ?? "",
                recordedSec: item.recordedSec ?? 0
            )
        }
        let tasks: [CreationTask] = dto.tasks.compactMap { item in
            guard let type = TaskType(rawValue: item.type),
                  let status = TaskStatus(rawValue: item.status) else { return nil }
            return CreationTask(
                id: item.id,
                type: type,
                title: item.title,
                subtitle: item.subtitle,
                stages: item.stages.map { TaskStage(label: $0.label, logs: $0.logs) },
                thresholds: item.thresholds,
                progress: item.progress,
                status: status,
                elapsed: item.elapsed,
                createdAt: Date(timeIntervalSince1970: item.createdAt),
                failReason: item.failReason,
                workId: item.workId,
                sourceId: item.sourceId,
                resultCount: item.resultCount,
                promptId: item.promptId,
                modelId: item.modelId,
                workIds: item.workIds ?? []
            )
        }
        let works: [WorkItem] = dto.works.compactMap { item in
            guard let kind = TaskType(rawValue: item.kind) else { return nil }
            return WorkItem(
                id: item.id,
                title: item.title,
                kind: kind,
                durationSec: item.durationSec,
                createdAt: Date(timeIntervalSince1970: item.createdAt),
                cover: item.cover,
                caption: WorkCaption(title: item.caption.title, desc: item.caption.desc, topics: item.caption.topics),
                detail: item.detail,
                localPath: item.localPath ?? "",
                videoUrl: item.videoUrl ?? ""
            )
        }
        return PersistedState(sources: sources, tasks: tasks, works: works)
    }

    func save(sources: [SourceItem], tasks: [CreationTask], works: [WorkItem]) {
        let dto = DTOState(
            sources: sources.map { item in
                DTOSource(
                    id: item.id,
                    title: item.title,
                    kind: item.kind.rawValue,
                    status: item.status.rawValue,
                    progress: item.progress,
                    duration: item.duration,
                    durationSec: item.durationSec,
                    resolution: item.resolution,
                    createdAt: item.createdAt.timeIntervalSince1970,
                    cover: item.cover,
                    localPath: item.localPath,
                    recordedSec: item.recordedSec
                )
            },
            tasks: tasks.map { item in
                DTOTask(
                    id: item.id,
                    type: item.type.rawValue,
                    title: item.title,
                    subtitle: item.subtitle,
                    stages: item.stages.map { DTOStage(label: $0.label, logs: $0.logs) },
                    thresholds: item.thresholds,
                    progress: item.progress,
                    status: item.status.rawValue,
                    elapsed: item.elapsed,
                    createdAt: item.createdAt.timeIntervalSince1970,
                    failReason: item.failReason,
                    workId: item.workId,
                    sourceId: item.sourceId,
                    resultCount: item.resultCount,
                    promptId: item.promptId,
                    modelId: item.modelId,
                    workIds: item.workIds
                )
            },
            works: works.map { item in
                DTOWork(
                    id: item.id,
                    title: item.title,
                    kind: item.kind.rawValue,
                    durationSec: item.durationSec,
                    createdAt: item.createdAt.timeIntervalSince1970,
                    cover: item.cover,
                    caption: DTOCaption(title: item.caption.title, desc: item.caption.desc, topics: item.caption.topics),
                    detail: item.detail,
                    localPath: item.localPath,
                    videoUrl: item.videoUrl
                )
            }
        )
        guard let data = try? JSONEncoder().encode(dto) else { return }
        let temp = rootDir.appendingPathComponent("state.json.tmp")
        do {
            try data.write(to: temp, options: .atomic)
            if FileManager.default.fileExists(atPath: stateFile.path) {
                _ = try FileManager.default.replaceItemAt(stateFile, withItemAt: temp)
            } else {
                try FileManager.default.moveItem(at: temp, to: stateFile)
            }
        } catch {
            try? data.write(to: stateFile, options: .atomic)
            try? FileManager.default.removeItem(at: temp)
        }
    }
}
