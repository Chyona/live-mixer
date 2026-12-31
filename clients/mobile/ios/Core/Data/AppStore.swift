import Foundation
import SwiftUI

@MainActor
final class AppStore: ObservableObject {
    @Published var tab: Tab = .home
    @Published var stack: [Route] = []
    @Published var apiKey: String?

    @Published var sources: [SourceItem] = []
    @Published var works: [WorkItem] = []
    @Published var tasks: [CreationTask] = []
    @Published var toast: ToastItem?

    private let store = StateStore()
    private(set) var prompts: [PromptEntry] = []

    private var timer: Timer?
    private var toastDismissWork: DispatchWorkItem?
    private var toastSequence = 0
    private var started = false

    private var recordTasks: [String: Task<Void, Never>] = [:]
    private var stopRequested: Set<String> = []
    private var taskJobs: [String: Task<Void, Never>] = [:]
    private var lastPersist = Date.distantPast
    private var persistPending = false

    init() {
        prompts = store.loadPrompts()
        let persisted = store.load()
        sources = persisted.sources.filter { item in
            item.status == .ready && !item.localPath.isEmpty && FileManager.default.fileExists(atPath: item.localPath)
        }
        works = persisted.works.filter { item in
            item.localPath.isEmpty || FileManager.default.fileExists(atPath: item.localPath)
        }
        tasks = persisted.tasks.map { task in
            var updated = task
            if task.status == .running || task.status == .queued {
                updated.status = .failed
                updated.failReason = "应用退出导致任务中断，请重试"
            }
            return updated
        }
        apiKey = store.loadKey()
    }

    // MARK: - Lifecycle

    func start() {
        guard !started else { return }
        started = true
        let timer = Timer(timeInterval: 0.2, repeats: true) { [weak self] _ in
            Task { @MainActor [weak self] in
                self?.tick()
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        self.timer = timer
    }

    func stop() {
        timer?.invalidate()
        timer = nil
        started = false
        taskJobs.values.forEach { $0.cancel() }
        recordTasks.values.forEach { $0.cancel() }
    }

    // MARK: - Persistence

    private func persistNow() {
        store.save(sources: sources, tasks: tasks, works: works)
        lastPersist = Date()
        persistPending = false
    }

    private func persistThrottled() {
        if Date().timeIntervalSince(lastPersist) >= 1.0 {
            persistNow()
        } else {
            persistPending = true
        }
    }

    private func updateSource(_ id: String, _ transform: (inout SourceItem) -> Void, persistNow: Bool = false) {
        guard let index = sources.firstIndex(where: { $0.id == id }) else { return }
        transform(&sources[index])
        if persistNow {
            self.persistNow()
        } else {
            persistThrottled()
        }
    }

    private func fileSize(_ url: URL) -> Int64 {
        let attrs = try? FileManager.default.attributesOfItem(atPath: url.path)
        return (attrs?[.size] as? NSNumber)?.int64Value ?? 0
    }

    // MARK: - Navigation

    func switchTab(_ next: Tab) {
        stack = []
        tab = next
    }

    func push(_ route: Route) {
        stack.append(route)
    }

    func pop() {
        if !stack.isEmpty {
            stack.removeLast()
        }
    }

    func replace(_ route: Route) {
        if stack.isEmpty {
            stack = [route]
        } else {
            stack[stack.count - 1] = route
        }
    }

    func resetToTab(_ next: Tab) {
        stack = []
        tab = next
    }

    // MARK: - API key

    func verifyApiKey(_ key: String) async -> String? {
        await GatewayClient.verifyKey(key.trimmingCharacters(in: .whitespacesAndNewlines))
    }

    func saveApiKey(_ key: String) {
        let trimmed = key.trimmingCharacters(in: .whitespacesAndNewlines)
        store.saveKey(trimmed)
        apiKey = trimmed
    }

    // MARK: - Toast

    func showToast(_ message: String, actionLabel: String? = nil, actionRoute: Route? = nil) {
        toastSequence += 1
        let item = ToastItem(
            id: toastSequence,
            message: message,
            actionLabel: actionLabel,
            actionRoute: actionRoute
        )
        toast = item

        toastDismissWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            Task { @MainActor [weak self] in
                if self?.toast?.id == item.id {
                    self?.toast = nil
                }
            }
        }
        toastDismissWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 3.2, execute: work)
    }

    func dismissToast() {
        toastDismissWork?.cancel()
        toast = nil
    }

    func performToastAction() {
        guard let current = toast else { return }
        let route = current.actionRoute
        dismissToast()
        if let route {
            push(route)
        }
    }

    // MARK: - Sources / live recording

    func addLiveSource(_ rawInput: String) {
        let raw = rawInput.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !raw.isEmpty else { return }
        let timestamp = Date()
        let ms = Int(timestamp.timeIntervalSince1970 * 1000)
        let title = LinkResolver.linkTitle(raw)
        let source = SourceItem(
            id: "s-\(ms)",
            title: title.isEmpty ? "新直播源" : title,
            kind: .live,
            status: .connecting,
            progress: 0,
            createdAt: timestamp,
            cover: sources.count % MockData.coversCount
        )
        sources.insert(source, at: 0)
        persistNow()
        showToast("已开始录制直播")
        startRecording(sourceId: source.id, raw: raw)
    }

    private func startRecording(sourceId: String, raw: String) {
        let task = Task { [weak self] in
            guard let self else { return }
            var outFile: URL?
            var kindHint: StreamKind?
            do {
                let resolved = try await LinkResolver.resolve(raw)
                try Task.checkCancellation()
                kindHint = resolved.kind
                if let title = resolved.title, !title.isEmpty {
                    self.updateSource(sourceId) { $0.title = title }
                }
                let file = self.store.sourcesDir.appendingPathComponent("\(sourceId).\(resolved.fileExtension)")
                outFile = file
                switch resolved.kind {
                case .directFile:
                    self.updateSource(sourceId, {
                        $0.status = .recording
                        $0.progress = 0
                        $0.recordedSec = 0
                    }, persistNow: true)
                    _ = try await StreamRecorder.downloadDirect(
                        url: resolved.url,
                        headers: resolved.headers,
                        outFile: file
                    ) { pct in
                        Task { @MainActor [weak self] in
                            self?.updateSource(sourceId) {
                                $0.status = .recording
                                $0.progress = min(100, max(0, pct))
                            }
                        }
                    }
                    try Task.checkCancellation()
                    await self.finishRecording(sourceId: sourceId, file: file, fallbackDurationSec: nil, stopped: false)
                case .hls:
                    self.updateSource(sourceId, {
                        $0.status = .recording
                        $0.progress = -1
                        $0.recordedSec = 0
                    }, persistNow: true)
                    let result = try await StreamRecorder.recordHls(
                        streamUrl: resolved.url,
                        headers: resolved.headers,
                        outFile: file
                    ) { sec in
                        Task { @MainActor [weak self] in
                            self?.updateSource(sourceId) {
                                $0.status = .recording
                                $0.progress = -1
                                $0.recordedSec = sec
                            }
                        }
                    }
                    await self.finishRecording(sourceId: sourceId, file: file, fallbackDurationSec: result.durationSec, stopped: false)
                case .flv:
                    self.updateSource(sourceId, {
                        $0.status = .recording
                        $0.progress = -1
                        $0.recordedSec = 0
                    }, persistNow: true)
                    let result = try await StreamRecorder.recordStream(
                        streamUrl: resolved.url,
                        headers: resolved.headers,
                        outFile: file
                    ) { sec in
                        Task { @MainActor [weak self] in
                            self?.updateSource(sourceId) {
                                $0.status = .recording
                                $0.progress = -1
                                $0.recordedSec = sec
                            }
                        }
                    }
                    await self.finishRecording(sourceId: sourceId, file: file, fallbackDurationSec: result.durationSec, stopped: false)
                }
            } catch is CancellationError {
                let stopped = self.stopRequested.remove(sourceId) != nil
                let file = outFile
                let hasContent = file != nil && FileManager.default.fileExists(atPath: file!.path) && self.fileSize(file!) > 0
                if stopped && hasContent && kindHint != .directFile, let file {
                    await self.finalizeStopped(sourceId: sourceId, file: file)
                } else {
                    if let file { try? FileManager.default.removeItem(at: file) }
                    if self.sources.contains(where: { $0.id == sourceId }) {
                        self.sources.removeAll { $0.id == sourceId }
                        self.persistNow()
                    }
                    if stopped { self.showToast("已停止录制") }
                }
            } catch {
                let stopped = self.stopRequested.remove(sourceId) != nil
                let file = outFile
                let hasContent = file != nil && FileManager.default.fileExists(atPath: file!.path) && self.fileSize(file!) > 0
                if stopped && hasContent && kindHint != .directFile, let file {
                    await self.finalizeStopped(sourceId: sourceId, file: file)
                } else {
                    if let file { try? FileManager.default.removeItem(at: file) }
                    if self.sources.contains(where: { $0.id == sourceId }) {
                        self.sources.removeAll { $0.id == sourceId }
                        self.persistNow()
                        if !self.stopRequested.contains(sourceId) {
                            self.showToast("录制失败：\(error.localizedDescription)")
                        } else if stopped {
                            self.showToast("已停止录制")
                        }
                    } else if stopped {
                        self.showToast("已停止录制")
                    }
                }
            }
            self.recordTasks.removeValue(forKey: sourceId)
            self.stopRequested.remove(sourceId)
        }
        recordTasks[sourceId] = task
    }

    private func finishRecording(sourceId: String, file: URL, fallbackDurationSec: Int?, stopped: Bool) async {
        let info = await MediaTools.probe(file.path)
        let probed = (info?.durationMs ?? 0) > 0 ? max(1, Int((Double(info?.durationMs ?? 0) / 1000.0).rounded())) : nil
        let durationSec = probed ?? fallbackDurationSec ?? 0
        guard let index = sources.firstIndex(where: { $0.id == sourceId }) else {
            try? FileManager.default.removeItem(at: file)
            return
        }
        if durationSec <= 0 || fileSize(file) <= 0 {
            try? FileManager.default.removeItem(at: file)
            sources.remove(at: index)
            persistNow()
            showToast(stopped ? "已停止录制" : "录制失败：未获取到有效视频")
            return
        }
        let sourceTitle = sources[index].title
        sources[index].status = .ready
        sources[index].progress = 100
        sources[index].duration = Formatters.hms(durationSec)
        sources[index].durationSec = durationSec
        sources[index].resolution = MediaTools.resolutionText(info)
        sources[index].localPath = file.path
        sources[index].recordedSec = durationSec
        persistNow()
        showToast(stopped ? "已停止录制" : "直播录制完成：\(sourceTitle)")
    }

    private func finalizeStopped(sourceId: String, file: URL) async {
        let info = await MediaTools.probe(file.path)
        guard let index = sources.firstIndex(where: { $0.id == sourceId }) else {
            try? FileManager.default.removeItem(at: file)
            return
        }
        let recorded = sources[index].recordedSec
        let probed = (info?.durationMs ?? 0) > 0 ? max(1, Int((Double(info?.durationMs ?? 0) / 1000.0).rounded())) : nil
        let durationSec = probed ?? recorded
        if durationSec <= 0 {
            try? FileManager.default.removeItem(at: file)
            sources.remove(at: index)
            persistNow()
            showToast("已停止录制")
            return
        }
        sources[index].status = .ready
        sources[index].progress = 100
        sources[index].duration = Formatters.hms(durationSec)
        sources[index].durationSec = durationSec
        sources[index].resolution = MediaTools.resolutionText(info)
        sources[index].localPath = file.path
        sources[index].recordedSec = durationSec
        persistNow()
        showToast("已停止录制")
    }

    func stopRecording(_ id: String) {
        if let task = recordTasks[id] {
            stopRequested.insert(id)
            task.cancel()
        } else if sources.contains(where: { $0.id == id }) {
            sources.removeAll { $0.id == id }
            persistNow()
            showToast("已停止录制")
        }
    }

    func deleteSource(_ id: String) {
        if let task = recordTasks.removeValue(forKey: id) {
            task.cancel()
        }
        if let source = sources.first(where: { $0.id == id }), !source.localPath.isEmpty {
            try? FileManager.default.removeItem(atPath: source.localPath)
        }
        let dir = store.sourcesDir
        if let files = try? FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil) {
            for file in files where file.lastPathComponent == id || file.lastPathComponent.hasPrefix("\(id).") || file.lastPathComponent.hasPrefix("\(id)_") {
                try? FileManager.default.removeItem(at: file)
            }
        }
        sources.removeAll { $0.id == id }
        persistNow()
        showToast("已移除源视频")
    }

    func addLocalSources(_ urls: [URL]) {
        guard !urls.isEmpty else { return }
        Task { [weak self] in
            guard let self else { return }
            var success = 0
            var failed = 0
            let allowedExts: Set<String> = ["mp4", "mov", "m4v", "mkv", "flv", "ts", "m2ts", "avi", "webm", "mpeg", "mpg", "wmv", "3gp"]
            for (index, url) in urls.enumerated() {
                let accessing = url.startAccessingSecurityScopedResource()
                defer { if accessing { url.stopAccessingSecurityScopedResource() } }
                do {
                    let displayName = url.lastPathComponent
                    let rawExt = url.pathExtension.lowercased()
                    let ext = allowedExts.contains(rawExt) ? rawExt : "mp4"
                    let target = self.store.sourcesDir.appendingPathComponent("import_\(Int(Date().timeIntervalSince1970 * 1000))_\(index).\(ext)")
                    if FileManager.default.fileExists(atPath: target.path) {
                        try FileManager.default.removeItem(at: target)
                    }
                    try FileManager.default.copyItem(at: url, to: target)
                    if self.fileSize(target) <= 0 { throw LMError("文件为空") }
                    let info = await MediaTools.probe(target.path)
                    if let info, info.hasVideo, info.durationMs > 0 {
                        let durationSec = max(1, Int((Double(info.durationMs) / 1000.0).rounded()))
                        let now = Date()
                        let source = SourceItem(
                            id: "s-\(Int(now.timeIntervalSince1970 * 1000))-\(index)-\(success)",
                            title: displayName,
                            kind: .local,
                            status: .ready,
                            progress: 100,
                            duration: Formatters.hms(durationSec),
                            durationSec: durationSec,
                            resolution: MediaTools.resolutionText(info),
                            createdAt: now,
                            cover: (self.sources.count + success) % MockData.coversCount,
                            localPath: target.path,
                            recordedSec: durationSec
                        )
                        self.sources.insert(source, at: 0)
                        self.persistNow()
                        success += 1
                    } else {
                        try? FileManager.default.removeItem(at: target)
                        throw LMError("不支持的文件或没有视频轨道")
                    }
                } catch {
                    failed += 1
                }
            }
            if success > 0 {
                self.showToast(failed == 0 ? "已导入 \(success) 个视频" : "已导入 \(success) 个视频，\(failed) 个失败")
            } else {
                self.showToast("导入失败：文件不可用或没有视频轨道")
            }
        }
    }

    // MARK: - Task actions

    @discardableResult
    func startClipTask(sourceId: String, options: StartClipOptions) -> String {
        let timestamp = Date()
        let source = sources.first(where: { $0.id == sourceId })
        let template = MockData.stageTemplates[.clip] ?? []
        let task = CreationTask(
            id: "t-\(Int(timestamp.timeIntervalSince1970 * 1000))-\(Int.random(in: 0..<1000))",
            type: .clip,
            title: "一键成片 · \(source?.title ?? "源视频")",
            subtitle: "\(options.promptName) · \(options.count) 条成片",
            stages: template.map { TaskStage(label: $0.label, logs: []) },
            thresholds: MockData.stageThresholds[.clip] ?? [],
            progress: 0,
            status: .queued,
            elapsed: 0,
            createdAt: timestamp,
            sourceId: sourceId,
            resultCount: options.count,
            promptId: options.promptId,
            modelId: options.modelId
        )
        tasks.append(task)
        persistNow()
        pumpQueue()
        return task.id
    }

    @discardableResult
    func startCreationTask(type: TaskType, title: String, subtitle: String?) -> String {
        let timestamp = Date()
        let task = CreationTask(
            id: "t-\(Int(timestamp.timeIntervalSince1970 * 1000))-\(Int.random(in: 0..<1000))",
            type: type,
            title: title,
            subtitle: subtitle,
            stages: MockData.stageTemplates[type] ?? [],
            thresholds: MockData.stageThresholds[type] ?? [],
            progress: 0,
            status: .queued,
            elapsed: 0,
            createdAt: timestamp
        )
        tasks.append(task)
        persistNow()
        pumpQueue()
        return task.id
    }

    private func pumpQueue() {
        if tasks.contains(where: { $0.status == .running }) { return }
        let queued = tasks.enumerated()
            .filter { $0.element.status == .queued }
            .sorted { $0.element.createdAt < $1.element.createdAt }
        guard let next = queued.first else { return }
        tasks[next.offset].status = .running
        persistNow()
        if next.element.type == .clip {
            launchClip(taskId: next.element.id)
        }
    }

    private func launchClip(taskId: String) {
        if taskJobs[taskId] != nil { return }
        guard let task = tasks.first(where: { $0.id == taskId }) else { return }
        guard let source = sources.first(where: { $0.id == task.sourceId }),
              !source.localPath.isEmpty,
              FileManager.default.fileExists(atPath: source.localPath) else {
            failClipTask(taskId, message: "源视频不可用，请重新录制或导入。")
            return
        }
        guard let apiKey, !apiKey.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            failClipTask(taskId, message: "尚未配置 API 密钥。")
            return
        }
        let prompt = prompts.first(where: { $0.id == task.promptId || $0.name == task.promptId }) ?? prompts.first
        guard let prompt, !prompt.content.isEmpty else {
            failClipTask(taskId, message: "未找到选片提示词。")
            return
        }
        let modelOptionName = ModelCatalog.models.first(where: { $0.id == task.modelId })?.name ?? (task.modelId ?? "自动")
        let modelId = ModelCatalog.modelId(task.modelId)
        let workDir = store.tempDir.appendingPathComponent("task_\(taskId)", isDirectory: true)
        try? FileManager.default.createDirectory(at: workDir, withIntermediateDirectories: true)
        let job = Task { [weak self] in
            guard let self else { return }
            do {
                let pipeline = ClipPipeline(
                    request: ClipJobRequest(
                        taskId: taskId,
                        sourceTitle: source.title,
                        sourcePath: source.localPath,
                        sourceDurationSec: source.durationSec ?? 0,
                        promptName: prompt.name,
                        promptText: prompt.content,
                        modelId: modelId,
                        targetCount: task.resultCount ?? 1,
                        apiKey: apiKey,
                        workDir: workDir,
                        worksDir: self.store.worksDir
                    ),
                    emit: { progress, log in
                        self.applyTaskProgress(taskId: taskId, progress: progress, log: log)
                    }
                )
                let clips = try await pipeline.run()
                self.onClipDone(taskId: taskId, clips: clips, promptName: prompt.name, modelName: modelOptionName, sourceTitle: source.title)
            } catch is CancellationError {
                // cancelTask 已移除任务
            } catch {
                self.failClipTask(taskId, message: (error as? LMError)?.message ?? error.localizedDescription)
            }
            self.taskJobs.removeValue(forKey: taskId)
            try? FileManager.default.removeItem(at: workDir)
        }
        taskJobs[taskId] = job
    }

    private func stageIndex(progress: Double, task: CreationTask) -> Int {
        if task.stages.isEmpty { return 0 }
        if progress >= 100 { return task.stages.count - 1 }
        let index = task.thresholds.firstIndex(where: { progress < $0 })
        return min(max(0, index ?? (task.stages.count - 1)), task.stages.count - 1)
    }

    private func applyTaskProgress(taskId: String, progress: Double, log: String) {
        guard let index = tasks.firstIndex(where: { $0.id == taskId }) else { return }
        if tasks[index].status != .running { return }
        let clamped = min(100, max(0, progress))
        let stage = stageIndex(progress: clamped, task: tasks[index])
        tasks[index].progress = clamped
        if stage >= 0 && stage < tasks[index].stages.count {
            var logs = tasks[index].stages[stage].logs
            logs.append(log)
            if logs.count > 30 { logs = Array(logs.suffix(30)) }
            tasks[index].stages[stage].logs = logs
        }
        persistThrottled()
    }

    private func onClipDone(taskId: String, clips: [GeneratedClip], promptName: String, modelName: String, sourceTitle: String) {
        if clips.isEmpty {
            failClipTask(taskId, message: "未生成任何成片")
            return
        }
        let now = Date()
        let baseCount = works.count
        let newWorks: [WorkItem] = clips.enumerated().map { index, clip in
            var detail = [
                "来源：\(sourceTitle)",
                "提示词：\(promptName) · 模型：\(modelName)",
                "批次：\(clip.batchTotal) 条成片中的第 \(clip.batchIndex) 条",
                "画幅：9:16 竖屏（1080 × 1920）",
                "输出：9:16 竖屏 MP4 成片（云端渲染）"
            ]
            if detail.count > 1 { detail = detail.reduce(into: [String]()) { acc, line in if !acc.contains(line) { acc.append(line) } } }
            return WorkItem(
                id: "w-\(Int(now.timeIntervalSince1970 * 1000))-\(index)-\(Int.random(in: 0..<1000))",
                title: clip.title,
                kind: .clip,
                durationSec: clip.durationSec,
                createdAt: now.addingTimeInterval(Double(index)),
                cover: (baseCount + index) % MockData.coversCount,
                caption: WorkCaption(
                    title: clip.title,
                    desc: clip.description,
                    topics: clip.topics.isEmpty ? ["直播切片"] : clip.topics
                ),
                detail: detail,
                localPath: clip.filePath,
                videoUrl: clip.videoUrl
            )
        }
        if let index = tasks.firstIndex(where: { $0.id == taskId }) {
            tasks[index].status = .done
            tasks[index].progress = 100
            tasks[index].workId = newWorks.first?.id
            tasks[index].workIds = newWorks.map { $0.id }
        }
        works.insert(contentsOf: newWorks, at: 0)
        persistNow()
        if let first = newWorks.first {
            showToast("「\(first.title)」已生成", actionLabel: "查看", actionRoute: .work(workId: first.id))
        }
        pumpQueue()
    }

    private func failClipTask(_ taskId: String, message: String) {
        guard let index = tasks.firstIndex(where: { $0.id == taskId }) else { return }
        if tasks[index].status != .running { return }
        let stage = stageIndex(progress: tasks[index].progress, task: tasks[index])
        if stage >= 0 && stage < tasks[index].stages.count {
            var logs = tasks[index].stages[stage].logs
            logs.append(message)
            if logs.count > 30 { logs = Array(logs.suffix(30)) }
            tasks[index].stages[stage].logs = logs
        }
        tasks[index].status = .failed
        tasks[index].failReason = message
        persistNow()
        showToast("任务失败：\(message)")
        pumpQueue()
    }

    func cancelTask(_ id: String) {
        guard tasks.contains(where: { $0.id == id }) else { return }
        taskJobs[id]?.cancel()
        taskJobs.removeValue(forKey: id)
        tasks.removeAll { $0.id == id }
        persistNow()
        showToast("已取消任务")
        pumpQueue()
    }

    func retryTask(_ id: String) {
        guard let index = tasks.firstIndex(where: { $0.id == id }), tasks[index].status == .failed else {
            return
        }
        if tasks[index].type == .clip {
            let template = MockData.stageTemplates[.clip] ?? []
            tasks[index].status = .queued
            tasks[index].progress = 0
            tasks[index].failReason = nil
            tasks[index].workIds = []
            tasks[index].elapsed = 0
            tasks[index].stages = template.map { TaskStage(label: $0.label, logs: []) }
            persistNow()
            showToast("已重新开始任务")
            pumpQueue()
            return
        }
        let hasOtherActive = tasks.contains(where: { $0.id != id && TaskRules.isActive($0) })
        let startProgress = TaskRules.retryStartProgress(tasks[index])
        tasks[index].status = hasOtherActive ? .queued : .running
        tasks[index].progress = startProgress
        tasks[index].failReason = nil
        persistNow()
        showToast("已重新开始任务")
        pumpQueue()
    }

    func queuePosition(_ taskId: String) -> Int {
        let queued = tasks
            .filter { $0.status == .queued }
            .sorted { $0.createdAt < $1.createdAt }
        guard let index = queued.firstIndex(where: { $0.id == taskId }) else { return 0 }
        return index + 1
    }

    // MARK: - Simulation timer (elapsed + 非直播切片任务)

    private func tick() {
        var changed = false
        for index in tasks.indices where tasks[index].status == .running {
            changed = true
            tasks[index].elapsed = ((tasks[index].elapsed + 0.2) * 10).rounded() / 10
            if tasks[index].type != .clip {
                let duration = tasks[index].type.simulatedDuration
                tasks[index].progress = min(100, tasks[index].progress + 100 / (duration * 5))
                if tasks[index].progress >= 100 {
                    finalizeSimulatedTask(tasks[index].id)
                }
            }
        }
        if changed { persistPending = true }
        if !tasks.contains(where: { $0.status == .running }) {
            pumpQueue()
        }
        if persistPending && Date().timeIntervalSince(lastPersist) >= 1.0 {
            persistNow()
        }
    }

    private func finalizeSimulatedTask(_ taskId: String) {
        guard let index = tasks.firstIndex(where: { $0.id == taskId }), tasks[index].status != .done else {
            return
        }
        let task = tasks[index]
        let work = MockData.generatedWork(for: task, index: works.count)
        tasks[index].status = .done
        tasks[index].progress = 100
        tasks[index].workId = work.id
        works.insert(work, at: 0)
        persistNow()
        showToast("「\(work.title)」已生成", actionLabel: "查看", actionRoute: .work(workId: work.id))
        pumpQueue()
    }
}

extension AppStore {
    var activeTasksSorted: [CreationTask] {
        tasks
            .filter(TaskRules.isActive)
            .sorted { lhs, rhs in
                if lhs.status != rhs.status {
                    return lhs.status == .running
                }
                return lhs.createdAt < rhs.createdAt
            }
    }

    func activeTask(for sourceId: String) -> CreationTask? {
        tasks.first { $0.sourceId == sourceId && TaskRules.isActive($0) }
    }

    func work(withId id: String) -> WorkItem? {
        works.first { $0.id == id }
    }

    func task(withId id: String) -> CreationTask? {
        tasks.first { $0.id == id }
    }
}
