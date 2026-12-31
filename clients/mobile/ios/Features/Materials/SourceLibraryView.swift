import SwiftUI
import UniformTypeIdentifiers

private enum SourceFilter: Hashable {
    case all
    case ready
    case recording

    var label: String {
        switch self {
        case .all: return "全部"
        case .ready: return "已就绪"
        case .recording: return "录制中"
        }
    }
}

private enum AddSourceTab: Hashable {
    case link
    case file
}

private enum SourceLinkRules {
    private static let platformHosts =
        "(live\\.douyin\\.com|v\\.douyin\\.com|channels\\.weixin\\.qq\\.com|live\\.kuaishou\\.com|v\\.kuaishou\\.com|live\\.bilibili\\.com|b23\\.tv)"

    static func isSupported(_ value: String) -> Bool {
        let text = value.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return false }
        if matches(text, pattern: "^\\d{4,}$") { return true }
        if matches(text, pattern: "^(rtmp|rtsp)://", caseInsensitive: true) { return true }
        guard matches(text, pattern: "^https?://", caseInsensitive: true) else { return false }
        if matches(text, pattern: platformHosts, caseInsensitive: true) { return true }
        return matches(text, pattern: "\\.(m3u8|mp4|flv|ts)(\\?|#|$)", caseInsensitive: true)
    }

    static func title(for value: String) -> String {
        let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
        let stripped = trimmed.replacingOccurrences(
            of: "^https?://",
            with: "",
            options: [.regularExpression, .caseInsensitive]
        )
        return String(stripped.prefix(32))
    }

    private static func matches(_ text: String, pattern: String, caseInsensitive: Bool = false) -> Bool {
        var options: String.CompareOptions = [.regularExpression]
        if caseInsensitive { options.insert(.caseInsensitive) }
        return text.range(of: pattern, options: options) != nil
    }
}

struct SourceLibraryView: View {
    @EnvironmentObject private var store: AppStore

    @State private var filter: SourceFilter = .all
    @State private var showAdd = false
    @State private var startSource: SourceItem?
    @State private var deleteTarget: SourceItem?

    private var readyCount: Int {
        store.sources.filter { $0.status == .ready }.count
    }

    private var filtered: [SourceItem] {
        store.sources.filter { source in
            switch filter {
            case .all: return true
            case .ready: return source.status == .ready
            case .recording: return source.status != .ready
            }
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            LMNavBar(title: "直播切片", onBack: store.pop) {
                Button {
                    showAdd = true
                } label: {
                    HStack(spacing: 4) {
                        LMIconView(name: .plus, size: 17, weight: .semibold, color: LMColor.primary)
                        Text("添加")
                            .font(.lm(15, .medium))
                            .foregroundStyle(LMColor.primary)
                    }
                    .frame(height: 40)
                    .padding(.horizontal, 4)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }

            ScrollView {
                VStack(alignment: .leading, spacing: 0) {
                    Text("源视频 \(store.sources.count) 个 · 已就绪 \(readyCount) 个")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                        .padding(.top, 4)
                        .padding(.bottom, 12)

                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(spacing: 8) {
                            ForEach([SourceFilter.all, .ready, .recording], id: \.self) { item in
                                LMFilterChip(title: item.label, isActive: filter == item) {
                                    filter = item
                                }
                            }
                        }
                        .padding(.horizontal, LMMetrics.pageHorizontal)
                    }
                    .padding(.horizontal, -LMMetrics.pageHorizontal)
                    .padding(.bottom, 16)

                    if filtered.isEmpty {
                        LMEmptyState(
                            icon: .video,
                            title: "还没有源视频",
                            desc: "添加直播链接或导入本地视频，完成后即可一键成片。",
                            actionTitle: "添加直播源",
                            action: { showAdd = true }
                        )
                    } else {
                        LazyVStack(spacing: 12) {
                            ForEach(filtered) { source in
                                sourceCard(source)
                            }
                        }
                    }
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.bottom, 24)
            }
            .scrollIndicators(.hidden)
        }
        .background(LMColor.window)
        .sheet(isPresented: $showAdd) {
            AddSourceSheet(onClose: { showAdd = false })
                .presentationDetents([.height(590)])
                .presentationDragIndicator(.visible)
                .presentationCornerRadius(LMMetrics.sheetRadius)
                .presentationBackground(LMColor.surface1)
        }
        .sheet(item: $startSource) { source in
            StartClipSheet(source: source, onClose: { startSource = nil })
                .presentationDetents([.large])
                .presentationDragIndicator(.visible)
                .presentationCornerRadius(LMMetrics.sheetRadius)
                .presentationBackground(LMColor.surface1)
        }
        .sheet(item: $deleteTarget) { target in
            LMConfirmSheet(
                title: "删除源视频？",
                descriptionText: "仅移除源视频记录，本地文件不受影响。",
                confirmLabel: "删除",
                danger: true,
                onConfirm: { store.deleteSource(target.id) },
                onClose: { deleteTarget = nil }
            )
            .presentationDetents([.height(236)])
            .presentationDragIndicator(.visible)
            .interactiveDismissDisabled()
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
    }

    private func sourceCard(_ source: SourceItem) -> some View {
        let activeTask = store.activeTask(for: source.id)
        let isReady = source.status == .ready

        return LMCard(padding: 0) {
            VStack(alignment: .leading, spacing: 0) {
                sourceCover(source)
                VStack(alignment: .leading, spacing: 12) {
                    HStack(alignment: .top, spacing: 8) {
                        VStack(alignment: .leading, spacing: 4) {
                            Text(source.title)
                                .font(.lm(15, .semibold))
                                .foregroundStyle(LMColor.ink1)
                                .lineLimit(1)
                            Text("\(source.duration ?? "时长解析中") · \(source.resolution ?? "清晰度未知") · \(Formatters.relative(source.createdAt))")
                                .font(.lm(12))
                                .foregroundStyle(LMColor.ink3)
                                .lineLimit(1)
                        }
                        Spacer(minLength: 0)
                        Button {
                            deleteTarget = source
                        } label: {
                            LMIconView(name: .trash, size: 17, color: LMColor.ink3)
                                .frame(width: 36, height: 36)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .accessibilityLabel("删除源视频")
                    }

                    if !isReady {
                        VStack(alignment: .leading, spacing: 8) {
                            if source.progress >= 0 {
                                LMProgressBar(
                                    value: source.progress,
                                    tone: source.status == .recording ? .ai : .primary
                                )
                            }
                            HStack(spacing: 12) {
                                Text(
                                    source.status == .connecting
                                        ? "正在解析直播地址，随后开始录制"
                                        : (source.progress >= 0
                                            ? "正在下载直播源 · \(Int(source.progress.rounded()))%"
                                            : "直播录制中 · 已录制 \(Formatters.hms(source.recordedSec))")
                                )
                                .font(.lm(12))
                                .foregroundStyle(LMColor.ink3)
                                Spacer(minLength: 0)
                                if source.status == .recording {
                                    Button {
                                        store.stopRecording(source.id)
                                    } label: {
                                        Text("停止录制")
                                            .font(.lm(12, .medium))
                                            .foregroundStyle(LMColor.danger)
                                    }
                                    .buttonStyle(.plain)
                                }
                            }
                        }
                    } else if let activeTask {
                        VStack(alignment: .leading, spacing: 8) {
                            HStack {
                                Text(activeTask.status == .queued ? "一键成片 · 排队中" : TaskRules.stageLabel(activeTask))
                                    .font(.lm(12))
                                    .foregroundStyle(LMColor.ink2)
                                Spacer()
                                Text(
                                    activeTask.status == .queued
                                        ? "第 \(store.queuePosition(activeTask.id)) 位"
                                        : "\(Int(activeTask.progress.rounded()))%"
                                )
                                .font(.lmMono(12))
                                .foregroundStyle(LMColor.ink2)
                            }
                            if activeTask.status == .running {
                                LMProgressBar(value: activeTask.progress)
                            }
                            LMButton(
                                title: activeTask.status == .queued ? "查看排队" : "查看进度",
                                variant: .secondary,
                                size: .md,
                                fullWidth: true
                            ) {
                                store.push(.progress(taskId: activeTask.id))
                            }
                        }
                    } else {
                        LMButton(
                            title: "一键成片",
                            variant: .ai,
                            size: .md,
                            icon: .sparkle,
                            fullWidth: true
                        ) {
                            startSource = source
                        }
                    }
                }
                .padding(16)
            }
        }
    }

    private func sourceCover(_ source: SourceItem) -> some View {
        ZStack {
            LMGradient.cover(source.cover)
            Circle()
                .fill(.white.opacity(0.1))
                .frame(width: 144, height: 144)
                .blur(radius: 24)
                .offset(x: 80, y: -46)
            LMIconView(
                name: source.kind == .live ? .video : .film,
                size: 32,
                color: LMColor.ink1.opacity(0.75)
            )
        }
        .frame(height: 128)
        .frame(maxWidth: .infinity)
        .overlay(alignment: .topLeading) {
            HStack(spacing: 6) {
                if source.status == .ready {
                    LMChip("已就绪", tone: .success)
                } else if source.status == .connecting {
                    LMChip("正在连接直播", tone: .primary)
                } else {
                    LMChip(
                        source.progress >= 0
                            ? "直播录制中 · \(Int(source.progress.rounded()))%"
                            : "直播录制中 · 已录制 \(Formatters.hms(source.recordedSec))",
                        tone: .danger
                    )
                }
            }
            .padding(10)
        }
        .overlay(alignment: .topTrailing) {
            LMChip(source.kind.label, foreground: LMColor.ink1, background: .black.opacity(0.35))
                .padding(10)
        }
        .overlay(alignment: .bottomTrailing) {
            if source.status == .ready, let duration = source.duration {
                Text(duration)
                    .font(.lmMono(11))
                    .foregroundStyle(LMColor.ink1)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 2)
                    .background(.black.opacity(0.45), in: RoundedRectangle(cornerRadius: 4))
                    .padding(10)
            }
        }
        .clipped()
    }
}

private struct AddSourceSheet: View {
    @EnvironmentObject private var store: AppStore
    let onClose: () -> Void

    @State private var tab: AddSourceTab = .link
    @State private var link = ""
    @State private var showFilePicker = false

    private func submitLink() {
        let value = link.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !value.isEmpty else {
            store.showToast("请输入直播链接")
            return
        }
        guard SourceLinkRules.isSupported(value) else {
            store.showToast("暂不支持该直播地址格式，请检查后重试")
            return
        }
        let title = SourceLinkRules.title(for: value)
        let duplicate = store.sources.contains { source in
            source.title == title && (source.status == .connecting || source.status == .recording)
        }
        if duplicate {
            store.showToast("该直播地址已在录制或下载中，无需重复添加")
            return
        }
        store.addLiveSource(value)
        onClose()
    }

    var body: some View {
        LMSheetFooterScaffold(
            title: "添加直播源",
            onClose: onClose,
            content: {
                VStack(alignment: .leading, spacing: 0) {
                    LMSegmented(
                        options: [
                            LMSegmentOption(label: "直播链接", value: AddSourceTab.link),
                            LMSegmentOption(label: "本地文件", value: AddSourceTab.file)
                        ],
                        selection: $tab
                    )

                    if tab == .link {
                        VStack(alignment: .leading, spacing: 12) {
                            LMInputField(
                                placeholder: "粘贴直播链接，或输入抖音 / 视频号 / 快手 / B 站直播间链接",
                                text: $link
                            )
                            VStack(alignment: .leading, spacing: 6) {
                                Text("支持 m3u8 / mp4 直链与 rtmp / rtsp 直播流。")
                                Text("抖音：live.douyin.com/<房间号>、v.douyin.com 或直接输入房间号")
                                Text("视频号：channels.weixin.qq.com")
                                Text("快手：live.kuaishou.com/u/<账号>、v.kuaishou.com")
                                Text("B 站：live.bilibili.com/<房间号>、b23.tv")
                            }
                            .font(.lm(12))
                            .foregroundStyle(LMColor.ink3)
                            .lineSpacing(3)
                            .fixedSize(horizontal: false, vertical: true)
                        }
                        .padding(.top, 16)
                    } else {
                        VStack(alignment: .leading, spacing: 12) {
                            VStack(spacing: 8) {
                                LMIconView(name: .upload, size: 22, color: LMColor.ink3)
                                    .frame(width: 44, height: 44)
                                    .background(LMColor.surface2, in: Circle())
                                Text("从手机相册或文件选择视频")
                                    .font(.lm(14, .medium))
                                    .foregroundStyle(LMColor.ink1)
                                Text("支持 mp4 / mov / mkv / flv / ts / m3u8，单文件 ≤ 10 GB，可多选")
                                    .font(.lm(12))
                                    .foregroundStyle(LMColor.ink3)
                                    .multilineTextAlignment(.center)
                            }
                            .padding(.horizontal, 16)
                            .padding(.vertical, 28)
                            .frame(maxWidth: .infinity)
                            .background(
                                RoundedRectangle(cornerRadius: 14, style: .continuous)
                                    .strokeBorder(
                                        LMColor.lineStrong,
                                        style: StrokeStyle(lineWidth: 1, dash: [5, 4])
                                    )
                            )
                            Text("本地文件会先上传到云端，完成后即可一键成片。")
                                .font(.lm(12))
                                .foregroundStyle(LMColor.ink3)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                        .padding(.top, 16)
                    }
                }
            },
            footer: {
                if tab == .link {
                    LMButton(title: "开始录制", fullWidth: true, action: submitLink)
                } else {
                    LMButton(title: "选择本地视频", fullWidth: true) {
                        showFilePicker = true
                    }
                }
            }
        )
        .fileImporter(
            isPresented: $showFilePicker,
            allowedContentTypes: {
                var types: [UTType] = [.movie, .video, .audio]
                if let m3u8 = UTType(filenameExtension: "m3u8") { types.append(m3u8) }
                return types
            }(),
            allowsMultipleSelection: true
        ) { result in
            if case .success(let urls) = result, !urls.isEmpty {
                store.addLocalSources(urls)
                onClose()
            } else if case .failure = result {
                store.showToast("无法读取所选文件")
            }
        }
    }
}

private struct StartClipSheet: View {
    @EnvironmentObject private var store: AppStore
    let source: SourceItem
    let onClose: () -> Void

    @State private var promptId: String = ""
    @State private var modelId = ModelCatalog.models[0].id
    @State private var count: Int

    private let minCount: Int
    private let maxCount: Int

    init(source: SourceItem, onClose: @escaping () -> Void) {
        self.source = source
        self.onClose = onClose

        let totalMinutes = Double(source.durationSec ?? 0) / 60
        let minCount = max(1, Int(ceil(totalMinutes / 60)))
        let maxCount = max(minCount, Int(floor(totalMinutes / 5)))
        let initial = min(maxCount, max(minCount, Int(round(totalMinutes / 30))))
        self.minCount = minCount
        self.maxCount = maxCount
        _count = State(initialValue: initial)
    }

    private var resolvedPromptId: String {
        if !promptId.isEmpty { return promptId }
        return (store.prompts.first(where: { $0.name == "默认提示词" }) ?? store.prompts.first)?.id ?? ""
    }

    private var model: PipelineModel {
        ModelCatalog.models.first(where: { $0.id == modelId }) ?? ModelCatalog.models[0]
    }

    private func step(_ delta: Int) {
        count = min(maxCount, max(minCount, count + delta))
    }

    private func start() {
        guard let prompt = store.prompts.first(where: { $0.id == resolvedPromptId }) ?? store.prompts.first else {
            store.showToast("未找到选片提示词")
            return
        }
        let taskId = store.startClipTask(
            sourceId: source.id,
            options: StartClipOptions(
                promptId: prompt.id,
                promptName: prompt.name,
                modelId: model.id,
                modelName: model.name,
                count: count
            )
        )
        onClose()
        store.push(.progress(taskId: taskId))
    }

    var body: some View {
        LMSheetFooterScaffold(
            title: "一键成片",
            onClose: onClose,
            content: {
                VStack(alignment: .leading, spacing: 20) {
                    sourceSummary

                    VStack(alignment: .leading, spacing: 8) {
                        Text("使用提示词")
                            .font(.lm(13, .medium))
                            .foregroundStyle(LMColor.ink2)
                        ForEach(store.prompts) { prompt in
                            selectionRow(
                                title: prompt.name,
                                desc: prompt.desc,
                                active: prompt.id == resolvedPromptId
                            ) {
                                promptId = prompt.id
                            }
                        }
                    }

                    VStack(alignment: .leading, spacing: 8) {
                        Text("AI 模型")
                            .font(.lm(13, .medium))
                            .foregroundStyle(LMColor.ink2)
                        ForEach(ModelCatalog.models) { item in
                            selectionRow(
                                title: item.name,
                                desc: item.desc,
                                active: item.id == modelId
                            ) {
                                modelId = item.id
                            }
                        }
                    }

                    VStack(alignment: .leading, spacing: 8) {
                        Text("成片数量")
                            .font(.lm(13, .medium))
                            .foregroundStyle(LMColor.ink2)
                        countBox
                    }

                    Text("完整流程：ASR 转写 → AI 选片 → 生成 9:16 竖屏成片。若有任务正在运行，新任务会自动排队并在有空位时开始。")
                        .font(.lm(12))
                        .foregroundStyle(LMColor.ink3)
                        .lineSpacing(3)
                        .fixedSize(horizontal: false, vertical: true)
                }
                .padding(.bottom, 4)
            },
            footer: {
                LMButton(title: "开始生成", variant: .ai, icon: .sparkle, fullWidth: true, action: start)
            }
        )
    }

    private var sourceSummary: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("源视频")
                        .font(.lm(11))
                        .foregroundStyle(LMColor.ink3)
                    Text(source.title)
                        .font(.lm(14, .medium))
                        .foregroundStyle(LMColor.ink1)
                        .lineLimit(1)
                }
                Spacer(minLength: 0)
                Text(source.duration ?? "")
                    .font(.lmMono(12))
                    .foregroundStyle(LMColor.ink2)
            }
            LMDivider()
                .padding(.vertical, 10)
            HStack {
                Text("输出画幅")
                    .font(.lm(11))
                    .foregroundStyle(LMColor.ink3)
                Spacer()
                Text("\(LMAppInfo.outputLabel) · \(LMAppInfo.outputResolution)")
                    .font(.lmMono(12))
                    .foregroundStyle(LMColor.ink2)
            }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 12)
        .background(
            LMColor.surface2.opacity(0.6),
            in: RoundedRectangle(cornerRadius: 12, style: .continuous)
        )
    }

    private func selectionRow(
        title: String,
        desc: String,
        active: Bool,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(title)
                        .font(.lm(14, .medium))
                        .foregroundStyle(LMColor.ink1)
                    Text(desc)
                        .font(.lm(11.5))
                        .foregroundStyle(LMColor.ink3)
                        .multilineTextAlignment(.leading)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 0)
                if active {
                    LMIconView(name: .check, size: 16, weight: .semibold, color: LMColor.primary)
                }
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 10)
            .background(
                active ? LMColor.primary.opacity(0.1) : LMColor.surface2.opacity(0.3),
                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .stroke(active ? LMColor.primary.opacity(0.45) : LMColor.line, lineWidth: 1)
            )
        }
        .buttonStyle(.plain)
    }

    private var countBox: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 20) {
                Button { step(-1) } label: {
                    LMIconView(name: .minus, size: 18, color: LMColor.ink1)
                        .frame(width: 44, height: 44)
                        .background(LMColor.surface2, in: Circle())
                        .overlay(Circle().stroke(LMColor.lineStrong, lineWidth: 1))
                }
                .buttonStyle(.plain)
                .disabled(count <= minCount)
                .opacity(count <= minCount ? 0.35 : 1)
                .accessibilityLabel("减少成片数量")

                HStack(alignment: .lastTextBaseline, spacing: 4) {
                    Text("\(count)")
                        .font(.lmMono(26, .semibold))
                        .foregroundStyle(LMColor.ink1)
                    Text("条")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                }
                .frame(minWidth: 70)

                Button { step(1) } label: {
                    LMIconView(name: .plus, size: 18, color: LMColor.ink1)
                        .frame(width: 44, height: 44)
                        .background(LMColor.surface2, in: Circle())
                        .overlay(Circle().stroke(LMColor.lineStrong, lineWidth: 1))
                }
                .buttonStyle(.plain)
                .disabled(count >= maxCount)
                .opacity(count >= maxCount ? 0.35 : 1)
                .accessibilityLabel("增加成片数量")
            }
            .frame(maxWidth: .infinity)

            Text("默认每 30 分钟素材生成 1 条成片（当前为 \(count) 条）。")
                .font(.lm(12))
                .foregroundStyle(LMColor.ink3)
                .fixedSize(horizontal: false, vertical: true)
            Text("本场 \(source.duration ?? "") 可生成 \(minCount)–\(maxCount) 条：每 5 分钟素材最多生成 1 条，每条最多使用 60 分钟素材。")
                .font(.lm(12))
                .foregroundStyle(LMColor.ink3)
                .fixedSize(horizontal: false, vertical: true)
            if count >= maxCount {
                Text("已达上限：数量过多会导致切片重复、可能被平台判违规。")
                    .font(.lm(12))
                    .foregroundStyle(LMColor.warn)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if count <= minCount {
                Text("已达下限：再少会浪费素材。")
                    .font(.lm(12))
                    .foregroundStyle(LMColor.warn)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(14)
        .background(
            LMColor.surface2.opacity(0.3),
            in: RoundedRectangle(cornerRadius: 12, style: .continuous)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .stroke(LMColor.line, lineWidth: 1)
        )
    }
}
