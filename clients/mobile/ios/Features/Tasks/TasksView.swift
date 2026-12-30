import SwiftUI

private enum TasksFilter: Hashable {
    case active
    case history
}

private func chipTone(for type: TaskType) -> LMChipTone {
    switch type {
    case .clip: return .primary
    case .oral: return .success
    case .digital: return .ai
    case .mixcut: return .primary
    }
}

struct TasksView: View {
    @EnvironmentObject private var store: AppStore

    @State private var filter: TasksFilter = .active
    @State private var cancelTarget: CreationTask?

    private var activeTasks: [CreationTask] {
        store.tasks
            .filter(TaskRules.isActive)
            .sorted { lhs, rhs in
                if lhs.status != rhs.status {
                    return lhs.status == .running
                }
                return lhs.createdAt < rhs.createdAt
            }
    }

    private var historyTasks: [CreationTask] {
        store.tasks
            .filter { $0.status == .done || $0.status == .failed }
            .sorted { $0.createdAt > $1.createdAt }
    }

    var body: some View {
        ScrollView {
            VStack(spacing: 0) {
                LMPageTitle(eyebrow: "运行中与历史任务", title: "任务")

                VStack(alignment: .leading, spacing: 16) {
                    LMSegmented(
                        options: [
                            LMSegmentOption(label: "进行中 (\(activeTasks.count))", value: TasksFilter.active),
                            LMSegmentOption(label: "已完成 (\(historyTasks.count))", value: TasksFilter.history)
                        ],
                        selection: $filter
                    )

                    if filter == .active {
                        activeContent
                    } else {
                        historyContent
                    }
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.bottom, 24)
            }
        }
        .scrollIndicators(.hidden)
        .background(LMColor.window)
        .sheet(item: $cancelTarget) { target in
            LMConfirmSheet(
                title: target.status == .queued ? "取消排队？" : "取消任务？",
                descriptionText: target.status == .queued
                    ? "取消后将移除排队位次，之后可以重新发起任务。"
                    : "已生成的部分将被丢弃，源文件不受影响。",
                confirmLabel: target.status == .queued ? "取消排队" : "取消任务",
                danger: true,
                onConfirm: { store.cancelTask(target.id) },
                onClose: { cancelTarget = nil }
            )
            .presentationDetents([.height(250)])
            .presentationDragIndicator(.visible)
            .interactiveDismissDisabled()
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
    }

    @ViewBuilder
    private var activeContent: some View {
        if activeTasks.isEmpty {
            LMEmptyState(
                icon: .tasks,
                title: "没有进行中的任务",
                desc: "去首页开始一次创作，任务进度会在这里实时显示。",
                actionTitle: "去首页",
                action: { store.switchTab(.home) }
            )
        } else {
            LazyVStack(spacing: 12) {
                ForEach(activeTasks) { task in
                    activeCard(task)
                }
            }
        }
    }

    private func activeCard(_ task: CreationTask) -> some View {
        let running = task.status == .running
        return LMCard {
            VStack(alignment: .leading, spacing: 12) {
                VStack(alignment: .leading, spacing: 0) {
                    HStack(spacing: 8) {
                        LMChip(task.type.label, tone: chipTone(for: task.type))
                        Text(Formatters.relative(task.createdAt))
                            .font(.lm(11))
                            .foregroundStyle(LMColor.ink3)
                    }
                    Text(task.title)
                        .font(.lm(15, .medium))
                        .foregroundStyle(LMColor.ink1)
                        .lineSpacing(3)
                        .fixedSize(horizontal: false, vertical: true)
                        .padding(.top, 6)
                    if let subtitle = task.subtitle {
                        Text(subtitle)
                            .font(.lm(12))
                            .foregroundStyle(LMColor.ink3)
                            .padding(.top, 2)
                    }
                }

                if running {
                    VStack(alignment: .leading, spacing: 8) {
                        HStack {
                            Text(TaskRules.stageLabel(task))
                                .font(.lm(12))
                                .foregroundStyle(LMColor.ink2)
                            Spacer()
                            Text("\(Int(task.progress.rounded()))%")
                                .font(.lmMono(12))
                                .foregroundStyle(LMColor.ink1)
                        }
                        LMProgressBar(value: task.progress)
                        Text("已用 \(Formatters.clock(task.elapsed))")
                            .font(.lmMono(11))
                            .foregroundStyle(LMColor.ink3)
                    }
                } else {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("排队中 · 第 \(store.queuePosition(task.id)) 位")
                            .font(.lm(13, .medium))
                            .foregroundStyle(LMColor.ink1)
                        Text("当前有任务正在运行，空闲后自动开始")
                            .font(.lm(12))
                            .foregroundStyle(LMColor.ink3)
                    }
                    .padding(.horizontal, 12)
                    .padding(.vertical, 10)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(
                        LMColor.surface2.opacity(0.7),
                        in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                    )
                }

                HStack(spacing: 8) {
                    LMButton(
                        title: running ? "查看进度" : "查看排队",
                        size: .md,
                        fullWidth: true
                    ) {
                        store.push(.progress(taskId: task.id))
                    }
                    LMButton(
                        title: running ? "取消" : "取消排队",
                        variant: .danger,
                        size: .md
                    ) {
                        cancelTarget = task
                    }
                }
            }
        }
    }

    @ViewBuilder
    private var historyContent: some View {
        if historyTasks.isEmpty {
            LMEmptyState(
                icon: .clock,
                title: "还没有已完成的任务",
                desc: "完成的任务会保留在这里。"
            )
        } else {
            LazyVStack(spacing: 12) {
                ForEach(historyTasks) { task in
                    historyCard(task)
                }
            }
        }
    }

    private func historyCard(_ task: CreationTask) -> some View {
        let done = task.status == .done
        return LMCard {
            VStack(alignment: .leading, spacing: 12) {
                HStack(alignment: .top, spacing: 12) {
                    LMIconView(
                        name: done ? .check : .alert,
                        size: 14,
                        weight: .semibold,
                        color: done ? LMColor.success : LMColor.danger
                    )
                    .frame(width: 28, height: 28)
                    .background(
                        done ? LMColor.successSoft : LMColor.dangerSoft,
                        in: Circle()
                    )
                    .padding(.top, 1)

                    VStack(alignment: .leading, spacing: 0) {
                        HStack(spacing: 8) {
                            Text("\(done ? "已完成" : "失败") · \(Formatters.relative(task.createdAt))")
                                .font(.lm(11))
                                .foregroundStyle(LMColor.ink3)
                            Spacer(minLength: 0)
                            LMChip(task.type.label, tone: chipTone(for: task.type))
                        }
                        Text(task.title)
                            .font(.lm(15, .medium))
                            .foregroundStyle(LMColor.ink1)
                            .lineSpacing(3)
                            .fixedSize(horizontal: false, vertical: true)
                            .padding(.top, 4)
                        if let subtitle = task.subtitle {
                            Text(subtitle)
                                .font(.lm(12))
                                .foregroundStyle(LMColor.ink3)
                                .padding(.top, 2)
                        }
                        if done {
                            Text(
                                task.type == .clip
                                    ? "已生成 \(task.resultCount ?? 1) 条成片"
                                    : "成片已生成并保存到作品库"
                            )
                            .font(.lm(12))
                            .foregroundStyle(LMColor.success)
                            .padding(.top, 6)
                        } else if let failReason = task.failReason {
                            Text(failReason)
                                .font(.lm(12))
                                .foregroundStyle(LMColor.danger)
                                .lineSpacing(3)
                                .fixedSize(horizontal: false, vertical: true)
                                .padding(.top, 6)
                        }
                    }
                }

                if done, let workId = task.workId {
                    LMButton(
                        title: "查看成片",
                        variant: .secondary,
                        size: .md,
                        fullWidth: true
                    ) {
                        store.push(.work(workId: workId))
                    }
                }

                if !done {
                    LMButton(
                        title: "重试",
                        variant: .secondary,
                        size: .md,
                        icon: .refresh,
                        fullWidth: true
                    ) {
                        store.retryTask(task.id)
                        store.push(.progress(taskId: task.id))
                    }
                }
            }
        }
    }
}
