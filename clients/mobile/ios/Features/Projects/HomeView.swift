import SwiftUI

private struct QuickAction: Identifiable {
    let id = UUID()
    let label: String
    let desc: String
    let icon: LMIcon
    let foreground: Color
    let background: Color
    let route: Route
}

private let quickActions: [QuickAction] = [
    QuickAction(
        label: "直播切片",
        desc: "录制直播 · 一键成片",
        icon: .video,
        foreground: LMColor.primary,
        background: LMColor.primarySoft,
        route: .sourceLibrary
    ),
    QuickAction(
        label: "智能口播",
        desc: "真人口播一键包装",
        icon: .mic,
        foreground: LMColor.success,
        background: LMColor.successSoft,
        route: .oral
    ),
    QuickAction(
        label: "数字人口播",
        desc: "正脸视频生成口播",
        icon: .face,
        foreground: LMColor.ai,
        background: LMColor.aiSoft,
        route: .digital
    ),
    QuickAction(
        label: "智能混剪",
        desc: "多素材自动混剪",
        icon: .scissors,
        foreground: LMColor.primary,
        background: LMColor.primarySoft,
        route: .mixcut
    )
]

struct HomeView: View {
    @EnvironmentObject private var store: AppStore

    private var running: CreationTask? {
        store.activeTasksSorted.first
    }

    private var queuedCount: Int {
        store.tasks.filter { $0.status == .queued }.count
    }

    private var todayWorks: [WorkItem] {
        let cutoff = Date().addingTimeInterval(-24 * 60 * 60)
        return store.works.filter { $0.createdAt > cutoff }
    }

    private var recentWorks: [WorkItem] {
        Array(store.works.prefix(4))
    }

    private var runningStage: String {
        guard let running else { return "排队中" }
        return running.status == .running ? TaskRules.stageLabel(running) : "排队中"
    }

    var body: some View {
        ScrollView {
            VStack(spacing: 0) {
                LMPageTitle(
                    eyebrow: Formatters.dateLabel(),
                    title: Formatters.greeting()
                ) {
                    ZStack(alignment: .topTrailing) {
                        LMIconButton(
                            icon: .bell,
                            label: "通知",
                            iconSize: 21,
                            color: LMColor.ink2
                        ) {
                            store.showToast("暂无新通知")
                        }
                        Circle()
                            .fill(LMColor.danger)
                            .frame(width: 6, height: 6)
                            .offset(x: -7, y: 9)
                            .allowsHitTesting(false)
                    }
                }

                VStack(spacing: 20) {
                    workspaceCard
                    runningSection
                    quickActionsSection
                    if !recentWorks.isEmpty {
                        recentWorksSection
                    }
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.bottom, 24)
            }
        }
        .scrollIndicators(.hidden)
        .background(LMColor.window)
    }

    private var workspaceCard: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 8) {
                Circle()
                    .fill(LMColor.success)
                    .frame(width: 8, height: 8)
                Text("服务已连接 · API 密钥已配置")
                    .font(.lm(13))
                    .foregroundStyle(LMColor.ink2)
                    .lineLimit(1)
                Spacer(minLength: 0)
            }
            HStack(spacing: 12) {
                metric(value: store.activeTasksSorted.count, label: "运行中任务")
                metric(value: todayWorks.count, label: "今日成片")
            }
            .padding(.top, 14)
        }
        .padding(16)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            LinearGradient(
                colors: [Color(hex: 0x1D2748), Color(hex: 0x121826)],
                startPoint: .topLeading,
                endPoint: .bottomTrailing
            ),
            in: RoundedRectangle(cornerRadius: 16, style: .continuous)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .stroke(LMColor.line, lineWidth: 1)
        )
    }

    private func metric(value: Int, label: String) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text("\(value)")
                .font(.lmMono(24, .semibold))
                .foregroundStyle(LMColor.ink1)
            Text(label)
                .font(.lm(12))
                .foregroundStyle(LMColor.ink3)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    @ViewBuilder
    private var runningSection: some View {
        if let running {
            Button {
                store.push(.progress(taskId: running.id))
            } label: {
                LMCard {
                    VStack(alignment: .leading, spacing: 12) {
                        HStack(spacing: 8) {
                            HStack(spacing: 8) {
                                LMChip(running.type.label, tone: .primary)
                                Text(running.title)
                                    .font(.lm(15, .semibold))
                                    .foregroundStyle(LMColor.ink1)
                                    .lineLimit(1)
                            }
                            Spacer(minLength: 0)
                            LMIconView(name: .chevronRight, size: 18, color: LMColor.ink3)
                        }

                        if running.status == .running {
                            HStack {
                                Text(runningStage)
                                    .font(.lm(12))
                                    .foregroundStyle(LMColor.ink2)
                                Spacer()
                                Text("\(Int(running.progress.rounded()))%")
                                    .font(.lmMono(12))
                                    .foregroundStyle(LMColor.ink1)
                            }
                            LMProgressBar(value: running.progress)
                            HStack {
                                Text("已用 \(Formatters.clock(running.elapsed))")
                                    .font(.lmMono(11))
                                    .foregroundStyle(LMColor.ink3)
                                Spacer()
                                Text(queuedCount > 0 ? "另有 \(queuedCount) 个任务排队" : "点击查看详细进度")
                                    .font(.lm(11))
                                    .foregroundStyle(LMColor.ink3)
                            }
                        } else {
                            Text("排队中 · 第 1 位 · 当前有任务正在运行，空闲后自动开始")
                                .font(.lm(13))
                                .foregroundStyle(LMColor.ink2)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }
                }
            }
            .buttonStyle(.plain)
        } else {
            LMCard {
                VStack(alignment: .leading, spacing: 4) {
                    Text("当前没有运行中的任务")
                        .font(.lm(15, .medium))
                        .foregroundStyle(LMColor.ink1)
                    Text("上传直播回放或口播视频，开始一次创作；任务进度会在这里实时同步。")
                        .font(.lm(12.5))
                        .foregroundStyle(LMColor.ink3)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
        }
    }

    private var quickActionsSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("快捷开始") {
                Button {
                    store.push(.create)
                } label: {
                    Text("全部创作 ›")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                }
                .buttonStyle(.plain)
            }

            LazyVGrid(
                columns: [
                    GridItem(.flexible(), spacing: 12),
                    GridItem(.flexible(), spacing: 12)
                ],
                spacing: 12
            ) {
                ForEach(quickActions) { action in
                    Button {
                        store.push(action.route)
                    } label: {
                        VStack(alignment: .leading, spacing: 0) {
                            LMIconView(
                                name: action.icon,
                                size: 20,
                                color: action.foreground
                            )
                            .frame(width: 40, height: 40)
                            .background(
                                action.background,
                                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                            )
                            .padding(.bottom, 10)
                            Text(action.label)
                                .font(.lm(15, .semibold))
                                .foregroundStyle(LMColor.ink1)
                            Text(action.desc)
                                .font(.lm(12))
                                .foregroundStyle(LMColor.ink3)
                                .padding(.top, 2)
                        }
                        .padding(14)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(
                            LMColor.surface1,
                            in: RoundedRectangle(cornerRadius: 16, style: .continuous)
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 16, style: .continuous)
                                .stroke(LMColor.line, lineWidth: 1)
                        )
                    }
                    .buttonStyle(.plain)
                }
            }
        }
    }

    private var recentWorksSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("最近成片") {
                Button {
                    store.switchTab(.works)
                } label: {
                    Text("全部 ›")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                }
                .buttonStyle(.plain)
            }

            ScrollView(.horizontal, showsIndicators: false) {
                HStack(alignment: .top, spacing: 12) {
                    ForEach(recentWorks) { work in
                        Button {
                            store.push(.work(workId: work.id))
                        } label: {
                            VStack(alignment: .leading, spacing: 0) {
                                WorkCoverView(work: work, playDiameter: 36, playIconSize: 16)
                                Text(work.title)
                                    .font(.lm(13, .medium))
                                    .foregroundStyle(LMColor.ink1)
                                    .lineLimit(1)
                                    .padding(.top, 6)
                                Text("\(work.kind.label) · \(Formatters.relative(work.createdAt))")
                                    .font(.lm(11))
                                    .foregroundStyle(LMColor.ink3)
                                    .padding(.top, 2)
                            }
                            .frame(width: 112, alignment: .leading)
                        }
                        .buttonStyle(.plain)
                    }
                }
                .padding(.horizontal, 16)
            }
            .padding(.horizontal, -16)
        }
    }
}
