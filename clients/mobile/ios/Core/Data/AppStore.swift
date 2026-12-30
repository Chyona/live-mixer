import Foundation
import SwiftUI

@MainActor
final class AppStore: ObservableObject {
    @Published var tab: Tab = .home
    @Published var stack: [Route] = []
    @Published var apiKey: String?

    @Published var sources: [SourceItem] = MockData.initialSources
    @Published var works: [WorkItem] = MockData.initialWorks
    @Published var tasks: [CreationTask] = MockData.initialTasks
    @Published var toast: ToastItem?

    private var timer: Timer?
    private var toastDismissWork: DispatchWorkItem?
    private var toastSequence = 0
    private var started = false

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

    func saveApiKey(_ key: String) {
        apiKey = key.trimmingCharacters(in: .whitespacesAndNewlines)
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

    // MARK: - Source actions

    func addLiveSource(_ title: String) {
        let timestamp = Date()
        let trimmed = title.trimmingCharacters(in: .whitespacesAndNewlines)
        let source = SourceItem(
            id: "s-\(Int(timestamp.timeIntervalSince1970 * 1000))",
            title: trimmed.isEmpty ? "新直播源" : trimmed,
            kind: .live,
            status: .connecting,
            progress: 0,
            createdAt: timestamp,
            cover: sources.count % MockData.coversCount
        )
        sources.insert(source, at: 0)
        showToast("已开始录制直播")
    }

    func addLocalSource() {
        let timestamp = Date()
        let index = sources.count + 1
        let source = SourceItem(
            id: "s-\(Int(timestamp.timeIntervalSince1970 * 1000))",
            title: "本地导入 · 相册视频 \(index).mp4",
            kind: .local,
            status: .ready,
            progress: 100,
            duration: "00:58:20",
            durationSec: 3500,
            resolution: "1080p · 30fps",
            createdAt: timestamp,
            cover: sources.count % MockData.coversCount
        )
        sources.insert(source, at: 0)
        showToast("已导入 1 个视频到源视频")
    }

    func stopRecording(_ id: String) {
        sources.removeAll { $0.id == id }
        showToast("已停止录制")
    }

    func deleteSource(_ id: String) {
        sources.removeAll { $0.id == id }
        showToast("已移除源视频")
    }

    // MARK: - Task actions

    @discardableResult
    func startClipTask(sourceId: String, options: StartClipOptions) -> String {
        let timestamp = Date()
        let source = sources.first(where: { $0.id == sourceId })
        let hasActive = tasks.contains(where: TaskRules.isActive)
        let task = CreationTask(
            id: "t-\(Int(timestamp.timeIntervalSince1970 * 1000))",
            type: .clip,
            title: "一键成片 · \(source?.title ?? "源视频")",
            subtitle: "\(options.promptName) · \(options.count) 条成片",
            stages: MockData.stageTemplates[.clip] ?? [],
            thresholds: MockData.stageThresholds[.clip] ?? [],
            progress: 0,
            status: hasActive ? .queued : .running,
            elapsed: 0,
            createdAt: timestamp,
            sourceId: sourceId,
            resultCount: options.count
        )
        tasks.append(task)
        return task.id
    }

    @discardableResult
    func startCreationTask(type: TaskType, title: String, subtitle: String?) -> String {
        let timestamp = Date()
        let hasActive = tasks.contains(where: TaskRules.isActive)
        let task = CreationTask(
            id: "t-\(Int(timestamp.timeIntervalSince1970 * 1000))",
            type: type,
            title: title,
            subtitle: subtitle,
            stages: MockData.stageTemplates[type] ?? [],
            thresholds: MockData.stageThresholds[type] ?? [],
            progress: 0,
            status: hasActive ? .queued : .running,
            elapsed: 0,
            createdAt: timestamp
        )
        tasks.append(task)
        return task.id
    }

    func cancelTask(_ id: String) {
        tasks.removeAll { $0.id == id }
        showToast("已取消任务")
    }

    func retryTask(_ id: String) {
        guard let index = tasks.firstIndex(where: { $0.id == id }), tasks[index].status == .failed else {
            return
        }
        let hasOtherActive = tasks.contains(where: { $0.id != id && TaskRules.isActive($0) })
        let startProgress = TaskRules.retryStartProgress(tasks[index])
        tasks[index].status = hasOtherActive ? .queued : .running
        tasks[index].progress = startProgress
        tasks[index].failReason = nil
        showToast("已重新开始任务")
    }

    func queuePosition(_ taskId: String) -> Int {
        let queued = tasks
            .filter { $0.status == .queued }
            .sorted { $0.createdAt < $1.createdAt }
        guard let index = queued.firstIndex(where: { $0.id == taskId }) else { return 0 }
        return index + 1
    }

    // MARK: - Simulation timer

    private func tick() {
        var nextSources = sources
        var sourcesChanged = false
        var finishedTitles: [String] = []

        for index in nextSources.indices {
            if nextSources[index].status == .connecting {
                sourcesChanged = true
                let progress = min(100, nextSources[index].progress + 22)
                if progress >= 100 {
                    nextSources[index].status = .recording
                    nextSources[index].progress = 0
                } else {
                    nextSources[index].progress = progress
                }
            } else if nextSources[index].status == .recording {
                sourcesChanged = true
                let progress = min(100, nextSources[index].progress + 3.2)
                if progress >= 100 {
                    finishedTitles.append(nextSources[index].title)
                    nextSources[index].status = .ready
                    nextSources[index].progress = 100
                    nextSources[index].duration = "00:42:18"
                    nextSources[index].durationSec = 2538
                    nextSources[index].resolution = "1080p · 30fps"
                } else {
                    nextSources[index].progress = progress
                }
            }
        }
        if sourcesChanged {
            sources = nextSources
        }

        var nextTasks = tasks
        var tasksChanged = false
        var completedId: String?

        if let index = nextTasks.firstIndex(where: { $0.status == .running }) {
            tasksChanged = true
            let duration = nextTasks[index].type.simulatedDuration
            nextTasks[index].elapsed = ((nextTasks[index].elapsed + 0.2) * 10).rounded() / 10
            nextTasks[index].progress = min(
                100,
                nextTasks[index].progress + 100 / (duration * 5)
            )
            if nextTasks[index].progress >= 100 {
                nextTasks[index].progress = 100
                completedId = nextTasks[index].id
            }
        }

        if !nextTasks.contains(where: { $0.status == .running }) {
            let queued = nextTasks.enumerated()
                .filter { $0.element.status == .queued }
                .sorted { $0.element.createdAt < $1.element.createdAt }
                .first
            if let queued {
                nextTasks[queued.offset].status = .running
                tasksChanged = true
            }
        }

        if tasksChanged {
            tasks = nextTasks
        }

        for title in finishedTitles {
            showToast("直播录制完成：\(title)")
        }
        if let completedId {
            finalizeTask(completedId)
        }
    }

    private func finalizeTask(_ taskId: String) {
        guard let index = tasks.firstIndex(where: { $0.id == taskId }), tasks[index].status != .done else {
            return
        }
        let task = tasks[index]
        let work = MockData.generatedWork(for: task, index: works.count)
        tasks[index].status = .done
        tasks[index].progress = 100
        tasks[index].workId = work.id
        works.insert(work, at: 0)
        showToast("「\(work.title)」已生成", actionLabel: "查看", actionRoute: .work(workId: work.id))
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
