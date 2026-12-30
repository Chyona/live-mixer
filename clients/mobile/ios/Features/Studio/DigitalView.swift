import SwiftUI

private enum LibraryTab: Hashable {
    case preset
    case mine
}

private struct DigitalDeleteTarget: Identifiable, Equatable {
    enum Kind: String {
        case avatar
        case voice
    }

    let kind: Kind
    let targetId: String
    let name: String

    var id: String { "\(kind.rawValue)-\(targetId)" }
}

private struct SkeletonBar: View {
    let fraction: CGFloat

    var body: some View {
        GeometryReader { proxy in
            Capsule()
                .fill(LMColor.surface2)
                .frame(width: proxy.size.width * fraction, height: 14)
        }
        .frame(height: 14)
    }
}

struct DigitalView: View {
    @EnvironmentObject private var store: AppStore

    @State private var avatarTab: LibraryTab = .preset
    @State private var myAvatars: [AvatarItem] = MockData.digitalMyAvatars
    @State private var avatarId = "a1"

    @State private var voiceTab: LibraryTab = .preset
    @State private var myVoices: [VoiceItem] = MockData.digitalMyVoices
    @State private var voiceId = "v1"

    @State private var speed: Double = 1.0
    @State private var template = "知识付费"
    @State private var script = ""
    @State private var generating = false
    @State private var deleteTarget: DigitalDeleteTarget?

    private var avatarName: String {
        MockData.digitalAvatars.first(where: { $0.id == avatarId })?.name
            ?? myAvatars.first(where: { $0.id == avatarId })?.name
            ?? "知性主播"
    }

    private var voiceName: String {
        MockData.digitalVoices.first(where: { $0.id == voiceId })?.name
            ?? myVoices.first(where: { $0.id == voiceId })?.name
            ?? "温柔知性"
    }

    private var oralSec: Int {
        Int((108.0 / speed).rounded())
    }

    private var totalSec: Int {
        oralSec + 12
    }

    private var ready: Bool {
        !script.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    private var speedText: String {
        String(format: "%.1f", speed)
    }

    private var avatarTabOptions: [LMSegmentOption<LibraryTab>] {
        [
            LMSegmentOption(label: "预置", value: .preset),
            LMSegmentOption(label: "我的", value: .mine)
        ]
    }

    var body: some View {
        VStack(spacing: 0) {
            LMNavBar(title: "数字人口播", onBack: store.pop)

            ScrollView {
                VStack(alignment: .leading, spacing: 20) {
                    Text("选择形象与声音，由 AI 生成口播稿，一键生成会说话的\(LMAppInfo.outputLabel)成片（\(LMAppInfo.outputResolution)）。")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                        .lineSpacing(4)
                        .fixedSize(horizontal: false, vertical: true)

                    avatarSection
                    voiceSection
                    templateSection
                    scriptSection
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.top, 4)
                .padding(.bottom, 20)
            }
            .scrollIndicators(.hidden)

            bottomAction
        }
        .background(LMColor.window)
        .sheet(item: $deleteTarget) { target in
            LMConfirmSheet(
                title: target.kind == .avatar ? "删除这个形象？" : "删除这个声音？",
                descriptionText: "将删除「\(target.name)」。删除后不影响已生成的成片；正在使用时将切回默认选项。",
                confirmLabel: "删除",
                danger: true,
                onConfirm: { confirmDelete(target) },
                onClose: { deleteTarget = nil }
            )
            .presentationDetents([.height(250)])
            .presentationDragIndicator(.visible)
            .interactiveDismissDisabled()
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
    }

    // MARK: - Avatar

    private var avatarSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("形象") {
                LMSegmented(options: avatarTabOptions, selection: $avatarTab)
                    .frame(width: 128)
            }

            ScrollView(.horizontal, showsIndicators: false) {
                HStack(alignment: .top, spacing: 12) {
                    if avatarTab == .preset {
                        ForEach(MockData.digitalAvatars) { avatar in
                            avatarCell(avatar, isMine: false)
                        }
                    } else {
                        ForEach(myAvatars) { avatar in
                            avatarCell(avatar, isMine: true)
                        }
                        Button(action: uploadAvatar) {
                            VStack(spacing: 6) {
                                LMIconView(name: .plus, size: 20, color: LMColor.ink3)
                                    .frame(width: 58, height: 58)
                                    .overlay(
                                        Circle()
                                            .strokeBorder(
                                                LMColor.lineStrong,
                                                style: StrokeStyle(lineWidth: 1, dash: [4, 3])
                                            )
                                    )
                                Text("上传正脸")
                                    .font(.lm(11))
                                    .foregroundStyle(LMColor.ink3)
                            }
                            .frame(width: 70)
                        }
                        .buttonStyle(.plain)
                    }
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
            }
            .padding(.horizontal, -LMMetrics.pageHorizontal)

            Text("上传一段正脸视频，即可生成会说话的数字人；形象保存在「我的」页签。")
                .font(.lm(11.5))
                .foregroundStyle(LMColor.ink3)
                .lineSpacing(3)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.top, 6)
        }
    }

    private func avatarCell(_ avatar: AvatarItem, isMine: Bool) -> some View {
        let selected = avatar.id == avatarId
        return ZStack(alignment: .topTrailing) {
            VStack(spacing: 6) {
                Button {
                    avatarId = avatar.id
                } label: {
                    Text(avatar.initial)
                        .font(.lm(19, .semibold))
                        .foregroundStyle(.white.opacity(0.9))
                        .frame(width: 58, height: 58)
                        .background(LMGradient.avatar(avatar.tone), in: Circle())
                        .overlay {
                            if selected {
                                Circle()
                                    .stroke(LMColor.primary, lineWidth: 2)
                                    .padding(-4)
                            }
                        }
                }
                .buttonStyle(.plain)
                .accessibilityLabel(avatar.name)

                Text(avatar.name)
                    .font(.lm(11))
                    .foregroundStyle(LMColor.ink2)
                    .lineLimit(1)
                    .frame(width: 70)
            }
            .frame(width: 70)

            if isMine {
                Button {
                    deleteTarget = DigitalDeleteTarget(kind: .avatar, targetId: avatar.id, name: avatar.name)
                } label: {
                    LMIconView(name: .close, size: 10, weight: .semibold, color: LMColor.ink2)
                        .frame(width: 20, height: 20)
                        .background(LMColor.surface3, in: Circle())
                }
                .buttonStyle(.plain)
                .offset(x: 2, y: -2)
                .accessibilityLabel("删除\(avatar.name)")
            }
        }
    }

    // MARK: - Voice & speed

    private var voiceSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("声音与语速") {
                LMSegmented(options: avatarTabOptions, selection: $voiceTab)
                    .frame(width: 128)
            }

            VStack(spacing: 8) {
                let voices = voiceTab == .preset ? MockData.digitalVoices : myVoices
                ForEach(voices) { voice in
                    voiceRow(voice, isMine: voiceTab == .mine)
                }
            }

            speedCard
                .padding(.top, 12)

            Text("克隆音色由云端同步到「我的」；移动端可切换、试听与删除。")
                .font(.lm(11.5))
                .foregroundStyle(LMColor.ink3)
                .lineSpacing(3)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.top, 8)
        }
    }

    private func voiceRow(_ voice: VoiceItem, isMine: Bool) -> some View {
        let selected = voice.id == voiceId
        return HStack(spacing: 10) {
            Button {
                voiceId = voice.id
            } label: {
                HStack(spacing: 12) {
                    LMIconView(name: .volume, size: 17, color: LMColor.ink2)
                        .frame(width: 36, height: 36)
                        .background(LMColor.surface2, in: Circle())
                    VStack(alignment: .leading, spacing: 2) {
                        HStack(spacing: 6) {
                            Text(voice.name)
                                .font(.lm(14, .medium))
                                .foregroundStyle(LMColor.ink1)
                                .lineLimit(1)
                            if selected {
                                LMIconView(name: .check, size: 13, weight: .semibold, color: LMColor.primary)
                            }
                        }
                        Text(voice.tag)
                            .font(.lm(11.5))
                            .foregroundStyle(LMColor.ink3)
                            .lineLimit(1)
                    }
                    Spacer(minLength: 0)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)

            Button {
                store.showToast(SimulatedMediaService.previewVoice(voice.name))
            } label: {
                LMIconView(name: .play, size: 12, color: LMColor.ink2)
                    .frame(width: 32, height: 32)
                    .overlay(Circle().stroke(LMColor.line, lineWidth: 1))
            }
            .buttonStyle(.plain)
            .accessibilityLabel("试听\(voice.name)")

            if isMine {
                Button {
                    deleteTarget = DigitalDeleteTarget(kind: .voice, targetId: voice.id, name: voice.name)
                } label: {
                    LMIconView(name: .trash, size: 15, color: LMColor.ink3)
                        .frame(width: 32, height: 32)
                }
                .buttonStyle(.plain)
                .accessibilityLabel("删除\(voice.name)")
            }
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 10)
        .frame(minHeight: 58)
        .background(
            selected ? LMColor.primary.opacity(0.1) : LMColor.surface1,
            in: RoundedRectangle(cornerRadius: 13, style: .continuous)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 13, style: .continuous)
                .stroke(selected ? LMColor.primary.opacity(0.45) : LMColor.line, lineWidth: 1)
        )
    }

    private var speedCard: some View {
        LMCard {
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 12) {
                    Text("配音语速")
                        .font(.lm(14, .medium))
                        .foregroundStyle(LMColor.ink1)
                    Spacer(minLength: 0)
                    HStack(spacing: 12) {
                        Text("\(speedText)×")
                            .font(.lmMono(15, .semibold))
                            .foregroundStyle(LMColor.ink1)
                        Button {
                            speed = 1.0
                        } label: {
                            Text("恢复默认 1.0×")
                                .font(.lm(12, .medium))
                                .foregroundStyle(LMColor.primary)
                        }
                        .buttonStyle(.plain)
                    }
                }
                Slider(value: $speed, in: 0.5...2.0, step: 0.1)
                    .tint(LMColor.primary)
                    .frame(height: 44)
                    .onChange(of: speed) { _, newValue in
                        speed = (newValue * 10).rounded() / 10
                    }
                (
                    Text("预计口播时长 ")
                    + Text(Formatters.clock(oralSec)).font(.lmMono(12)).foregroundColor(LMColor.ink2)
                    + Text(" · 成片约 ")
                    + Text(Formatters.clock(totalSec)).font(.lmMono(12)).foregroundColor(LMColor.ink2)
                    + Text("（语速随项目保存）")
                )
                .font(.lm(12))
                .foregroundStyle(LMColor.ink3)
                .fixedSize(horizontal: false, vertical: true)
            }
        }
    }

    // MARK: - Template

    private var templateSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("包装模板")
            HStack(spacing: 8) {
                ForEach(MockData.digitalTemplates, id: \.self) { item in
                    let selected = template == item
                    Button {
                        template = item
                    } label: {
                        Text(item)
                            .font(.lm(13, .medium))
                            .foregroundStyle(selected ? LMColor.primary : LMColor.ink3)
                            .frame(maxWidth: .infinity)
                            .frame(height: 40)
                            .background(
                                selected ? LMColor.primarySoft : LMColor.surface1,
                                in: Capsule()
                            )
                            .overlay(
                                Capsule().stroke(selected ? LMColor.primary.opacity(0.45) : LMColor.line, lineWidth: 1)
                            )
                    }
                    .buttonStyle(.plain)
                }
            }
            Text("成片固定 \(LMAppInfo.outputLabel)（\(LMAppInfo.outputResolution)），不提供画幅选择。")
                .font(.lm(11.5))
                .foregroundStyle(LMColor.ink3)
                .lineSpacing(3)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.top, 6)
        }
    }

    // MARK: - Script

    private var scriptSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("口播稿") {
                Text("deepseek-flash")
                    .font(.lmMono(11))
                    .foregroundStyle(LMColor.ink3)
            }
            LMCard {
                VStack(alignment: .leading, spacing: 12) {
                    if generating {
                        VStack(alignment: .leading, spacing: 8) {
                            SkeletonBar(fraction: 0.92)
                            SkeletonBar(fraction: 1.0)
                            SkeletonBar(fraction: 0.86)
                            SkeletonBar(fraction: 0.60)
                            HStack(spacing: 6) {
                                LMIconView(name: .sparkle, size: 12, color: LMColor.ai)
                                Text("AI 正在撰写口播稿…")
                                    .font(.lm(12))
                                    .foregroundStyle(LMColor.ai)
                            }
                            .padding(.top, 4)
                        }
                        .padding(.vertical, 4)
                    } else if !script.isEmpty {
                        LMTextArea(
                            placeholder: "口播稿",
                            text: $script,
                            height: 148,
                            fontSize: 13.5
                        )
                    } else {
                        Text("点击下方按钮，由 AI 根据所选模板生成口播稿；生成后可手动微调。")
                            .font(.lm(13))
                            .foregroundStyle(LMColor.ink3)
                            .lineSpacing(4)
                            .fixedSize(horizontal: false, vertical: true)
                            .padding(.horizontal, 14)
                            .padding(.vertical, 16)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .background(
                                LMColor.surface2.opacity(0.6),
                                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                            )
                    }

                    if !script.isEmpty {
                        HStack(spacing: 12) {
                            Text("仅支持 AI 生成 · 可手动微调")
                                .font(.lm(11.5))
                                .foregroundStyle(LMColor.ink3)
                            Spacer(minLength: 0)
                            LMButton(
                                title: "换一版",
                                variant: .secondary,
                                size: .sm,
                                icon: .refresh,
                                isDisabled: generating
                            ) {
                                generateScript(regenerate: true)
                            }
                        }
                    } else {
                        LMButton(
                            title: generating ? "生成中…" : "AI 生成口播稿",
                            variant: .ai,
                            size: .md,
                            icon: .sparkle,
                            fullWidth: true,
                            isDisabled: generating
                        ) {
                            generateScript(regenerate: false)
                        }
                    }
                }
            }
        }
    }

    // MARK: - Sticky action

    private var bottomAction: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(ready ? "准备就绪，可以开始生成" : "还差一步：生成口播稿")
                .font(.lm(12.5, ready ? .medium : .regular))
                .foregroundStyle(ready ? LMColor.success : LMColor.ink3)
            LMButton(
                title: "生成数字人口播",
                variant: .ai,
                icon: .sparkle,
                fullWidth: true,
                isDisabled: !ready,
                action: start
            )
        }
        .padding(.horizontal, LMMetrics.pageHorizontal)
        .padding(.top, 12)
        .padding(.bottom, 12)
        .background(LMColor.window)
        .overlay(alignment: .top) { LMDivider() }
    }

    // MARK: - Actions

    private func uploadAvatar() {
        let index = myAvatars.count + 1
        let avatar = AvatarItem(
            id: "ma-\(UUID().uuidString)",
            name: "我的形象 · 正脸 0\(index)",
            initial: "我",
            tone: 4
        )
        myAvatars.append(avatar)
        avatarTab = .mine
        avatarId = avatar.id
        store.showToast("已上传正脸视频并保存到「我的形象」")
    }

    private func generateScript(regenerate: Bool) {
        guard !generating else { return }
        generating = true
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.2) {
            script = MockData.generatedScript
            generating = false
            store.showToast(regenerate ? "已换一版口播稿" : "口播稿已生成")
        }
    }

    private func confirmDelete(_ target: DigitalDeleteTarget) {
        if target.kind == .avatar {
            myAvatars.removeAll { $0.id == target.targetId }
            if avatarId == target.targetId {
                avatarId = "a1"
                avatarTab = .preset
            }
            store.showToast("已删除形象")
        } else {
            myVoices.removeAll { $0.id == target.targetId }
            if voiceId == target.targetId {
                voiceId = "v1"
                voiceTab = .preset
            }
            store.showToast("已删除声音")
        }
    }

    private func start() {
        guard ready else { return }
        let taskId = store.startCreationTask(
            type: .digital,
            title: "数字人口播 · \(template)",
            subtitle: "\(avatarName) · \(voiceName) · \(speedText)×"
        )
        store.push(.progress(taskId: taskId))
    }
}
