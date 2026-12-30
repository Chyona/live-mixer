import Combine
import SwiftUI

private struct ShareTarget: Identifiable {
    let id = UUID()
    let icon: LMIcon
    let label: String
}

private let shareTargets: [ShareTarget] = [
    ShareTarget(icon: .share, label: "微信好友"),
    ShareTarget(icon: .share, label: "朋友圈"),
    ShareTarget(icon: .play, label: "抖音"),
    ShareTarget(icon: .image, label: "小红书"),
    ShareTarget(icon: .link, label: "复制链接"),
    ShareTarget(icon: .more, label: "更多")
]

private struct CopyChip: View {
    let value: String
    let toast: String
    let onCopied: (String) -> Void

    @State private var done = false

    var body: some View {
        Button {
            done = true
            onCopied(toast)
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.4) {
                done = false
            }
        } label: {
            LMIconView(
                name: done ? .check : .copy,
                size: 16,
                color: done ? LMColor.success : LMColor.ink3
            )
            .frame(width: 36, height: 36)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(toast)
    }
}

struct WorkDetailView: View {
    @EnvironmentObject private var store: AppStore
    let workId: String

    @State private var playing = false
    @State private var current = 0
    @State private var showShare = false

    private let ticker = Timer.publish(every: 1, on: .main, in: .common).autoconnect()

    private var work: WorkItem? {
        store.work(withId: workId)
    }

    var body: some View {
        Group {
            if let work {
                detailContent(work)
            } else {
                missingContent
            }
        }
        .background(LMColor.window)
        .onReceive(ticker) { _ in
            tick()
        }
        .sheet(isPresented: $showShare) {
            shareSheet
                .presentationDetents([.height(392)])
                .presentationDragIndicator(.visible)
                .presentationCornerRadius(LMMetrics.sheetRadius)
                .presentationBackground(LMColor.surface1)
        }
    }

    private var missingContent: some View {
        VStack(spacing: 0) {
            LMNavBar(title: "成片详情", onBack: store.pop)
            LMEmptyState(
                icon: .works,
                title: "成片不存在",
                desc: "该成片可能已被删除。"
            )
            Spacer(minLength: 0)
        }
    }

    private func detailContent(_ work: WorkItem) -> some View {
        let caption = work.caption
        let allCopy = "\(caption.title)\n\(caption.desc)\n\(caption.topics.joined(separator: " "))"

        return VStack(spacing: 0) {
            LMNavBar(title: "成片详情", onBack: store.pop) {
                Button {
                    showShare = true
                } label: {
                    LMIconView(name: .share, size: 20, color: LMColor.ink1)
                        .frame(width: 44, height: 44)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("分享")
            }

            ScrollView {
                VStack(alignment: .leading, spacing: 20) {
                    previewPlayer(work)

                    VStack(alignment: .leading, spacing: 0) {
                        Text(work.title)
                            .font(.lm(20, .semibold))
                            .foregroundStyle(LMColor.ink1)
                            .lineSpacing(4)
                            .fixedSize(horizontal: false, vertical: true)
                        HStack(spacing: 6) {
                            LMChip(work.kind.label)
                            LMChip(LMAppInfo.outputLabel)
                            LMChip(Formatters.clock(work.durationSec))
                            LMChip("成片 · 已生成", tone: .success)
                        }
                        .padding(.top, 8)
                        Text("生成于 \(Formatters.relative(work.createdAt)) · \(Formatters.dateTime(work.createdAt))")
                            .font(.lm(12))
                            .foregroundStyle(LMColor.ink3)
                            .padding(.top, 8)
                    }

                    actionRow(caption: caption, allCopy: allCopy)

                    publishCopySection(work: work, caption: caption, allCopy: allCopy)
                    detailSection(work)
                    recreateButton(work)
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.bottom, 24)
            }
            .scrollIndicators(.hidden)
        }
    }

    // MARK: - Player

    private var duration: Int {
        work?.durationSec ?? 0
    }

    private var ended: Bool {
        current >= duration && !playing
    }

    private func previewPlayer(_ work: WorkItem) -> some View {
        let previewHeight = 196.0 * 16.0 / 9.0
        return ZStack {
            LMGradient.cover(work.cover)

            Circle()
                .fill(.white.opacity(0.1))
                .frame(width: 160, height: 160)
                .blur(radius: 28)
                .offset(x: 70, y: -90)
            Circle()
                .fill(LMColor.primary.opacity(0.2))
                .frame(width: 176, height: 176)
                .blur(radius: 28)
                .offset(x: -80, y: 110)

            Text(work.caption.title)
                .font(.lm(15, .semibold))
                .foregroundStyle(.white.opacity(0.9))
                .multilineTextAlignment(.center)
                .lineSpacing(3)
                .padding(.horizontal, 16)
                .frame(maxWidth: .infinity)
                .padding(.top, previewHeight * 0.18)
                .frame(maxHeight: .infinity, alignment: .top)

            if ended {
                Text("点击重播")
                    .font(.lm(12))
                    .foregroundStyle(.white.opacity(0.85))
                    .frame(maxHeight: .infinity, alignment: .bottom)
                    .padding(.bottom, 52)
            }

            Button {
                togglePlay()
            } label: {
                LMIconView(name: playing ? .pause : .play, size: 20, color: .white)
                    .frame(width: 48, height: 48)
                    .background(.black.opacity(0.4), in: Circle())
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(playing ? "暂停" : "播放")

            VStack(spacing: 6) {
                GeometryReader { proxy in
                    ZStack(alignment: .leading) {
                        Capsule().fill(.white.opacity(0.2))
                        Capsule()
                            .fill(.white)
                            .frame(
                                width: proxy.size.width * (
                                    duration > 0 ? min(1, Double(current) / Double(duration)) : 0
                                )
                            )
                    }
                }
                .frame(height: 4)
                HStack {
                    Text(Formatters.clock(current))
                    Spacer()
                    Text(Formatters.clock(duration))
                }
                .font(.lmMono(10.5))
                .foregroundStyle(.white.opacity(0.85))
            }
            .padding(.horizontal, 10)
            .padding(.top, 32)
            .padding(.bottom, 10)
            .background(
                LinearGradient(
                    colors: [.black.opacity(0), .black.opacity(0.75)],
                    startPoint: .top,
                    endPoint: .bottom
                )
            )
            .frame(maxHeight: .infinity, alignment: .bottom)
        }
        .frame(width: 196, height: previewHeight)
        .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .stroke(LMColor.line, lineWidth: 1)
        )
        .frame(maxWidth: .infinity)
        .padding(.vertical, 8)
    }

    // MARK: - Actions

    private func actionRow(caption: WorkCaption, allCopy: String) -> some View {
        HStack(spacing: 8) {
            actionButton(icon: .download, label: "保存到相册") {
                store.showToast(SimulatedMediaService.saveToAlbum())
            }
            actionButton(icon: .share, label: "分享") {
                showShare = true
            }
            actionButton(icon: .copy, label: "复制发布文案") {
                PlatformActions.copyToClipboard(allCopy)
                store.showToast("发布文案已复制")
            }
        }
    }

    private func actionButton(icon: LMIcon, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 6) {
                LMIconView(name: icon, size: 19, color: LMColor.ink1)
                Text(label)
                    .font(.lm(11.5, .medium))
                    .foregroundStyle(LMColor.ink2)
                    .lineLimit(1)
            }
            .padding(.horizontal, 4)
            .padding(.vertical, 12)
            .frame(maxWidth: .infinity)
            .background(LMColor.surface1, in: RoundedRectangle(cornerRadius: 14, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: 14, style: .continuous)
                    .stroke(LMColor.line, lineWidth: 1)
            )
        }
        .buttonStyle(.plain)
    }

    // MARK: - Publish copy

    private func publishCopySection(work: WorkItem, caption: WorkCaption, allCopy: String) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("发布文案")
            LMCard {
                VStack(alignment: .leading, spacing: 0) {
                    copyRow(label: "标题", value: caption.title, toast: "已复制标题", isStrong: true)
                    LMDivider()
                    copyRow(label: "描述", value: caption.desc, toast: "已复制描述", isStrong: false)
                    LMDivider()
                    copyRow(
                        label: "话题",
                        value: caption.topics.joined(separator: "  "),
                        toast: "已复制话题",
                        isStrong: false,
                        isPrimary: true
                    )
                }
            }
            LMButton(
                title: "一键复制发布文案",
                variant: .secondary,
                size: .md,
                icon: .copy,
                fullWidth: true
            ) {
                PlatformActions.copyToClipboard(allCopy)
                store.showToast("发布文案已复制")
            }
            .padding(.top, 10)
        }
    }

    private func copyRow(
        label: String,
        value: String,
        toast: String,
        isStrong: Bool,
        isPrimary: Bool = false
    ) -> some View {
        HStack(alignment: .top, spacing: 8) {
            VStack(alignment: .leading, spacing: 4) {
                Text(label)
                    .font(.lm(11))
                    .foregroundStyle(LMColor.ink3)
                Text(value)
                    .font(.lm(isStrong ? 14 : 13.5, isStrong ? .medium : .regular))
                    .foregroundStyle(isPrimary ? LMColor.primary : (isStrong ? LMColor.ink1 : LMColor.ink2))
                    .lineSpacing(3)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            CopyChip(value: value, toast: toast) { message in
                PlatformActions.copyToClipboard(value)
                store.showToast(message)
            }
        }
        .padding(.vertical, 10)
    }

    // MARK: - Detail & recreate

    private func detailSection(_ work: WorkItem) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("生成明细")
            LMCard {
                VStack(alignment: .leading, spacing: 10) {
                    ForEach(work.detail, id: \.self) { line in
                        HStack(alignment: .top, spacing: 8) {
                            LMIconView(name: .check, size: 13, weight: .bold, color: LMColor.success)
                                .padding(.top, 2)
                            Text(line)
                                .font(.lm(13))
                                .foregroundStyle(LMColor.ink2)
                                .lineSpacing(2)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }
                }
            }
        }
    }

    private func recreateTitle(_ kind: TaskType) -> String {
        switch kind {
        case .oral: return "重新包装"
        case .digital: return "再次生成"
        case .mixcut: return "重新混剪"
        case .clip: return "返回直播切片"
        }
    }

    private func recreateRoute(_ kind: TaskType) -> Route {
        switch kind {
        case .oral: return .oral
        case .digital: return .digital
        case .mixcut: return .mixcut
        case .clip: return .sourceLibrary
        }
    }

    private func recreateButton(_ work: WorkItem) -> some View {
        LMButton(
            title: recreateTitle(work.kind),
            variant: .secondary,
            fullWidth: true
        ) {
            store.push(recreateRoute(work.kind))
        }
    }

    // MARK: - Share sheet

    private var shareSheet: some View {
        LMSheetScaffold(title: "分享到", onClose: { showShare = false }) {
            VStack(spacing: 12) {
                LazyVGrid(
                    columns: [
                        GridItem(.flexible(), spacing: 12),
                        GridItem(.flexible(), spacing: 12),
                        GridItem(.flexible(), spacing: 12)
                    ],
                    spacing: 12
                ) {
                    ForEach(shareTargets) { target in
                        Button {
                            showShare = false
                            store.showToast(SimulatedMediaService.shareMessage(for: target.label))
                        } label: {
                            VStack(spacing: 8) {
                                LMIconView(name: target.icon, size: 22, color: LMColor.ink1)
                                    .frame(width: 48, height: 48)
                                    .background(LMColor.surface2, in: Circle())
                                Text(target.label)
                                    .font(.lm(12))
                                    .foregroundStyle(LMColor.ink2)
                            }
                            .padding(.vertical, 12)
                            .frame(maxWidth: .infinity)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                    }
                }
                LMButton(
                    title: "取消",
                    variant: .secondary,
                    size: .md,
                    fullWidth: true
                ) {
                    showShare = false
                }
                .padding(.top, 2)
            }
            .padding(.bottom, 2)
        }
    }

    // MARK: - Playback

    private func tick() {
        guard playing, duration > 0 else { return }
        current = min(duration, current + 1)
        if current >= duration {
            playing = false
        }
    }

    private func togglePlay() {
        if ended {
            current = 0
            playing = true
            return
        }
        playing.toggle()
    }
}
