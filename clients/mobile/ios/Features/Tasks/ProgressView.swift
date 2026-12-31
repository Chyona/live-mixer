import SwiftUI

struct TaskProgressView: View {
    @EnvironmentObject private var store: AppStore
    let taskId: String

    @State private var showCancelConfirm = false

    private var task: CreationTask? {
        store.task(withId: taskId)
    }

    var body: some View {
        Group {
            if let task {
                taskContent(task)
            } else {
                missingContent
            }
        }
        .background(LMColor.window)
        .task(id: transitionKey) {
            guard let task, task.status == .done, let workId = task.workId else { return }
            try? await Task.sleep(nanoseconds: 700_000_000)
            guard !Task.isCancelled else { return }
            store.replace(.work(workId: workId))
        }
        .sheet(isPresented: $showCancelConfirm) {
            if let task {
                LMConfirmSheet(
                    title: "取消任务？",
                    descriptionText: "已生成的部分将被丢弃，源文件不受影响。",
                    confirmLabel: "取消任务",
                    danger: true,
                    onConfirm: {
                        store.cancelTask(task.id)
                        store.pop()
                    },
                    onClose: { showCancelConfirm = false }
                )
                .presentationDetents([.height(236)])
                .presentationDragIndicator(.visible)
                .interactiveDismissDisabled()
                .presentationCornerRadius(LMMetrics.sheetRadius)
                .presentationBackground(LMColor.surface1)
            }
        }
    }

    private var transitionKey: String {
        "\(task?.status.rawValue ?? "none")-\(task?.workId ?? "")"
    }

    private var missingContent: some View {
        VStack(spacing: 0) {
            LMNavBar(title: "任务", onBack: store.pop)
            LMEmptyState(
                icon: .tasks,
                title: "任务不存在",
                desc: "任务可能已被取消或完成，请返回任务中心查看。"
            )
            Spacer(minLength: 0)
        }
    }

    private func taskContent(_ task: CreationTask) -> some View {
        VStack(spacing: 0) {
            LMNavBar(title: task.type.pageTitle, onBack: store.pop) {
                Button {
                    store.resetToTab(.home)
                } label: {
                    Text("后台运行")
                        .font(.lm(15, .medium))
                        .foregroundStyle(LMColor.primary)
                        .frame(height: 40)
                        .padding(.horizontal, 6)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }

            ScrollView {
                VStack(alignment: .leading, spacing: 16) {
                    statusCard(task)
                    LMCard {
                        LMStageList(task: task)
                    }

                    if task.status == .running || task.status == .queued {
                        LMButton(
                            title: "取消任务",
                            variant: .danger,
                            fullWidth: true
                        ) {
                            showCancelConfirm = true
                        }
                    }

                    if task.status == .failed {
                        LMButton(title: "重试", icon: .refresh, fullWidth: true) {
                            store.retryTask(task.id)
                        }
                    }

                    if task.status == .done {
                        LMButton(
                            title: "查看成片",
                            fullWidth: true,
                            isDisabled: task.workId == nil
                        ) {
                            if let workId = task.workId {
                                store.replace(.work(workId: workId))
                            }
                        }
                    }
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.top, 4)
                .padding(.bottom, 24)
            }
            .scrollIndicators(.hidden)
        }
    }

    private func statusCard(_ task: CreationTask) -> some View {
        let running = task.status == .running
        let queued = task.status == .queued
        let failed = task.status == .failed
        let done = task.status == .done

        let remaining: Double = ((running || queued) && task.type != .clip)
            ? max(0, task.type.simulatedDuration * (1 - task.progress / 100))
            : -1

        let progressColor: Color = done
            ? LMColor.success
            : (failed ? LMColor.danger : LMColor.ink1)

        let progressTone: LMProgressTone = done
            ? .success
            : (failed ? .danger : .primary)

        return LMCard {
            VStack(alignment: .leading, spacing: 12) {
                VStack(alignment: .leading, spacing: 0) {
                    HStack(spacing: 8) {
                        LMChip(task.type.label, tone: .primary)
                        Text(queued ? "等待开始" : (done ? "已完成" : (failed ? "失败" : "进行中")))
                            .font(.lm(11))
                            .foregroundStyle(LMColor.ink3)
                    }
                    Text(task.title)
                        .font(.lm(16, .semibold))
                        .foregroundStyle(LMColor.ink1)
                        .lineSpacing(3)
                        .fixedSize(horizontal: false, vertical: true)
                        .padding(.top, 8)
                    if let subtitle = task.subtitle {
                        Text(subtitle)
                            .font(.lm(12.5))
                            .foregroundStyle(LMColor.ink3)
                            .padding(.top, 2)
                    }
                }

                if queued {
                    VStack(alignment: .leading, spacing: 4) {
                        Text("排队中 · 第 \(store.queuePosition(task.id)) 位")
                            .font(.lm(15, .medium))
                            .foregroundStyle(LMColor.ink1)
                        Text("当前有任务正在运行，空闲后自动开始。")
                            .font(.lm(12.5))
                            .foregroundStyle(LMColor.ink3)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 12)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(
                        LMColor.surface2.opacity(0.7),
                        in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                    )
                } else {
                    HStack(alignment: .bottom, spacing: 12) {
                        VStack(alignment: .leading, spacing: 4) {
                            HStack(alignment: .lastTextBaseline, spacing: 2) {
                                Text("\(Int(task.progress.rounded()))")
                                    .font(.lmMono(34, .semibold))
                                    .foregroundStyle(progressColor)
                                Text("%")
                                    .font(.lm(16))
                                    .foregroundStyle(LMColor.ink3)
                            }
                            Text(done ? "任务已完成" : (failed ? "任务失败" : TaskRules.stageLabel(task)))
                                .font(.lm(12.5))
                                .foregroundStyle(LMColor.ink2)
                        }
                        Spacer(minLength: 0)
                        VStack(alignment: .trailing, spacing: 0) {
                            Text("已用 \(Formatters.clock(task.elapsed))")
                            if running && remaining >= 0 {
                                Text("预计剩余约 \(Formatters.clock(remaining))")
                            }
                        }
                        .font(.lmMono(11))
                        .foregroundStyle(LMColor.ink3)
                        .padding(.bottom, 4)
                    }
                    LMProgressBar(value: task.progress, tone: progressTone)
                    if running {
                        Text("进度为估算，实际以服务返回为准；可点击右上角「后台运行」。")
                            .font(.lm(11))
                            .foregroundStyle(LMColor.ink3)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }

                if failed, let reason = task.failReason {
                    HStack(alignment: .top, spacing: 10) {
                        LMIconView(name: .alert, size: 18, color: LMColor.danger)
                            .padding(.top, 1)
                        Text(reason)
                            .font(.lm(12.5))
                            .foregroundStyle(LMColor.ink2)
                            .lineSpacing(3)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 12)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(
                        LMColor.dangerSoft,
                        in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .stroke(LMColor.danger.opacity(0.3), lineWidth: 1)
                    )
                }
            }
        }
    }
}
