import SwiftUI

private enum VoiceLanguage: String, CaseIterable, Hashable {
    case all = "全部"
    case chinese = "中文"
    case foreign = "外语"
}

private struct MixcutSkeletonBar: View {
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

struct MixcutView: View {
    @EnvironmentObject private var store: AppStore

    @State private var materials: [MixcutMaterial] = []
    @State private var prompt = ""
    @State private var style: MixcutStyle = .planting
    @State private var copy = ""
    @State private var copyEdited = false
    @State private var generatingCopy = false

    @State private var voiceId = "mc1"
    @State private var showVoiceSheet = false
    @State private var voiceSearch = ""
    @State private var voiceLanguage: VoiceLanguage = .all

    @State private var showOverwriteConfirm = false
    @State private var showClearConfirm = false

    private var voice: MixcutVoice {
        MockData.mixcutVoices.first(where: { $0.id == voiceId }) ?? MockData.mixcutVoices[0]
    }

    private var ready: Bool {
        !materials.isEmpty && !copy.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    private var statusText: String {
        if materials.isEmpty { return "还差一步：添加素材" }
        if copy.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return "还差一步：生成文案" }
        return "准备就绪，可以开始一键成片"
    }

    private var filteredVoices: [MixcutVoice] {
        MockData.mixcutVoices.filter { item in
            if voiceLanguage != .all && item.lang != voiceLanguage.rawValue {
                return false
            }
            let query = voiceSearch.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            if query.isEmpty { return true }
            return item.name.lowercased().contains(query)
                || item.scene.lowercased().contains(query)
                || item.id.lowercased().contains(query)
        }
    }

    private var copyBinding: Binding<String> {
        Binding(
            get: { copy },
            set: { newValue in
                copy = newValue
                copyEdited = true
            }
        )
    }

    var body: some View {
        VStack(spacing: 0) {
            LMNavBar(title: "智能混剪", onBack: store.pop)

            ScrollView {
                VStack(alignment: .leading, spacing: 20) {
                    Text("添加视频或图片素材，输入文案提示词生成口播文案，选择音色后一键生成\(LMAppInfo.outputLabel)成片。")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                        .lineSpacing(4)
                        .fixedSize(horizontal: false, vertical: true)

                    materialsSection
                    copySection
                    voiceSection
                    outputSection
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.top, 4)
                .padding(.bottom, 20)
            }
            .scrollIndicators(.hidden)

            bottomAction
        }
        .background(LMColor.window)
        .sheet(isPresented: $showVoiceSheet) {
            voicePickerSheet
                .presentationDetents([.large])
                .presentationDragIndicator(.visible)
                .presentationCornerRadius(LMMetrics.sheetRadius)
                .presentationBackground(LMColor.surface1)
        }
        .sheet(isPresented: $showOverwriteConfirm) {
            LMConfirmSheet(
                title: "覆盖当前文案？",
                descriptionText: "你手动修改过口播文案，重新生成会覆盖当前内容。",
                confirmLabel: "重新生成",
                onConfirm: runGenerate,
                onClose: { showOverwriteConfirm = false }
            )
            .presentationDetents([.height(236)])
            .presentationDragIndicator(.visible)
            .interactiveDismissDisabled()
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
        .sheet(isPresented: $showClearConfirm) {
            LMConfirmSheet(
                title: "移除全部素材？",
                descriptionText: "移除后已生成的文案也会一并重置。",
                confirmLabel: "移除全部",
                danger: true,
                onConfirm: {
                    materials = []
                    copy = ""
                    copyEdited = false
                    store.showToast("已移除全部素材")
                },
                onClose: { showClearConfirm = false }
            )
            .presentationDetents([.height(250)])
            .presentationDragIndicator(.visible)
            .interactiveDismissDisabled()
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
    }

    // MARK: - Materials

    private var materialsSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("素材") {
                if !materials.isEmpty {
                    Text("\(materials.count) 个 · 最多 24 个")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                }
            }

            if materials.isEmpty {
                VStack(spacing: 0) {
                    LMIconView(name: .image, size: 22, color: LMColor.ink3)
                        .frame(width: 44, height: 44)
                        .background(LMColor.surface2, in: Circle())
                        .padding(.bottom, 8)
                    Text("添加视频或图片素材")
                        .font(.lm(14, .medium))
                        .foregroundStyle(LMColor.ink1)
                    Text("支持一次多选并混合上传 MP4 / MOV / JPG / PNG，至少添加 1 个素材。")
                        .font(.lm(12))
                        .foregroundStyle(LMColor.ink3)
                        .lineSpacing(3)
                        .multilineTextAlignment(.center)
                        .fixedSize(horizontal: false, vertical: true)
                        .padding(.top, 4)
                    HStack(spacing: 8) {
                        LMButton(title: "添加素材", variant: .secondary, size: .md, icon: .plus, action: addMaterial)
                        LMButton(title: "用示例素材试剪", variant: .ghost, size: .md, action: addSampleMaterials)
                    }
                    .padding(.top, 12)
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 24)
                .frame(maxWidth: .infinity)
                .background(
                    RoundedRectangle(cornerRadius: 14, style: .continuous)
                        .strokeBorder(
                            LMColor.lineStrong,
                            style: StrokeStyle(lineWidth: 1, dash: [5, 4])
                        )
                )
            } else {
                LazyVGrid(
                    columns: [
                        GridItem(.flexible(), spacing: 10),
                        GridItem(.flexible(), spacing: 10),
                        GridItem(.flexible(), spacing: 10)
                    ],
                    spacing: 10
                ) {
                    ForEach(materials) { item in
                        materialCell(item)
                    }
                    if materials.count < 24 {
                        Button(action: addMaterial) {
                            VStack(spacing: 4) {
                                LMIconView(name: .plus, size: 20, color: LMColor.ink3)
                                Text("添加素材")
                                    .font(.lm(11))
                                    .foregroundStyle(LMColor.ink3)
                            }
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                            .background(
                                RoundedRectangle(cornerRadius: 10, style: .continuous)
                                    .strokeBorder(
                                        LMColor.lineStrong,
                                        style: StrokeStyle(lineWidth: 1, dash: [4, 3])
                                    )
                            )
                            .aspectRatio(1, contentMode: .fit)
                        }
                        .buttonStyle(.plain)
                    }
                }
            }
        }
    }

    private func materialCell(_ item: MixcutMaterial) -> some View {
        Color.clear
            .aspectRatio(1, contentMode: .fit)
            .overlay {
                ZStack {
                    LMGradient.cover(item.tone)
                    LMIconView(
                        name: item.type == .video ? .video : .image,
                        size: 20,
                        color: .white.opacity(0.6)
                    )
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .stroke(LMColor.line, lineWidth: 1)
            )
            .overlay(alignment: .bottomLeading) {
                Text(item.type.label)
                    .font(.lm(9.5))
                    .foregroundStyle(.white.opacity(0.85))
                    .padding(.horizontal, 4)
                    .padding(.vertical, 2)
                    .background(.black.opacity(0.45), in: RoundedRectangle(cornerRadius: 4))
                    .padding(4)
            }
            .overlay(alignment: .topTrailing) {
                Button {
                    removeMaterial(item.id)
                } label: {
                    LMIconView(name: .close, size: 11, color: .white)
                        .frame(width: 24, height: 24)
                        .background(.black.opacity(0.55), in: Circle())
                }
                .buttonStyle(.plain)
                .padding(4)
                .accessibilityLabel("移除素材")
            }
    }

    // MARK: - Copy

    private var copySection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("文案")
            LMCard {
                VStack(alignment: .leading, spacing: 12) {
                    VStack(alignment: .leading, spacing: 6) {
                        Text("文案提示词")
                            .font(.lm(12))
                            .foregroundStyle(LMColor.ink3)
                        LMTextArea(
                            placeholder: "输入主题或粘贴原始文案，例如：双十二数码好物推荐",
                            text: $prompt,
                            height: 76
                        )
                    }

                    HStack(spacing: 8) {
                        LMSegmented(
                            options: MixcutStyle.allCases.map { LMSegmentOption(label: $0.rawValue, value: $0) },
                            selection: $style
                        )
                        .frame(maxWidth: .infinity)
                        LMButton(
                            title: generatingCopy ? "生成中" : "生成文案",
                            variant: .ai,
                            size: .md,
                            icon: .sparkle,
                            isDisabled: generatingCopy,
                            action: requestGenerate
                        )
                    }

                    LMDivider()
                        .padding(.top, 0)

                    VStack(alignment: .leading, spacing: 6) {
                        HStack {
                            Text("口播文案\(copyEdited ? " · 已手动修改" : "")")
                                .font(.lm(12))
                                .foregroundStyle(LMColor.ink3)
                            Spacer(minLength: 0)
                            if !copy.isEmpty {
                                Button(action: requestRegenerate) {
                                    Text("换一版")
                                        .font(.lm(12, .medium))
                                        .foregroundStyle(LMColor.primary)
                                }
                                .buttonStyle(.plain)
                            }
                        }

                        if generatingCopy {
                            VStack(alignment: .leading, spacing: 8) {
                                MixcutSkeletonBar(fraction: 1.0)
                                MixcutSkeletonBar(fraction: 0.92)
                                MixcutSkeletonBar(fraction: 0.86)
                                MixcutSkeletonBar(fraction: 0.60)
                            }
                            .padding(.horizontal, 14)
                            .padding(.vertical, 16)
                            .background(
                                LMColor.surface2.opacity(0.6),
                                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                            )
                        } else if !copy.isEmpty {
                            LMTextArea(
                                placeholder: "口播文案",
                                text: copyBinding,
                                height: 132,
                                fontSize: 13.5
                            )
                            Text("点击「一键成片」时再自动生成配音并渲染成片 · \(copy.count) 字")
                                .font(.lm(11))
                                .foregroundStyle(LMColor.ink3)
                                .padding(.top, 2)
                        } else {
                            Text("点击「生成文案」后按提示词与风格撰写口播文案，生成后可继续编辑。")
                                .font(.lm(12.5))
                                .foregroundStyle(LMColor.ink3)
                                .lineSpacing(3)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }
                }
            }
        }
    }

    // MARK: - Voice

    private var voiceSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("音色")
            LMCard(padding: 0) {
                Button {
                    showVoiceSheet = true
                } label: {
                    HStack(spacing: 12) {
                        LMIconView(name: .volume, size: 19, color: LMColor.ink2)
                            .frame(width: 40, height: 40)
                            .background(LMColor.surface2, in: Circle())
                        VStack(alignment: .leading, spacing: 2) {
                            Text(voice.name)
                                .font(.lm(14, .medium))
                                .foregroundStyle(LMColor.ink1)
                            Text(voice.summary)
                                .font(.lm(11.5))
                                .foregroundStyle(LMColor.ink3)
                        }
                        Spacer(minLength: 0)
                        Text("更换")
                            .font(.lm(13, .medium))
                            .foregroundStyle(LMColor.primary)
                    }
                    .padding(16)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
        }
    }

    // MARK: - Output

    private var outputSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("成片输出")
            LMCard {
                VStack(alignment: .leading, spacing: 10) {
                    outputLine("成片画幅：\(LMAppInfo.outputLabel)（\(LMAppInfo.outputResolution)），素材自动裁切与构图")
                    outputLine("导出格式：MP4 成片（保存到相册 / 分享）")
                    outputLine("智能字幕 · 关键词高亮")
                    outputLine("卡点音效 · 情绪 BGM（人声闪避）")
                    outputLine("按文案语义自动挑选素材镜头")
                }
            }
        }
    }

    private func outputLine(_ text: String) -> some View {
        HStack(alignment: .top, spacing: 8) {
            LMIconView(name: .check, size: 13, weight: .bold, color: LMColor.success)
                .padding(.top, 2)
            Text(text)
                .font(.lm(13))
                .foregroundStyle(LMColor.ink2)
                .lineSpacing(2)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    // MARK: - Sticky action

    private var bottomAction: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(statusText)
                .font(.lm(12.5, ready ? .medium : .regular))
                .foregroundStyle(ready ? LMColor.success : LMColor.ink3)
            LMButton(
                title: "一键成片",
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

    // MARK: - Voice picker sheet

    private var voicePickerSheet: some View {
        LMSheetScaffold(title: "音色库", onClose: { showVoiceSheet = false }) {
            VStack(alignment: .leading, spacing: 12) {
                HStack(spacing: 8) {
                    LMIconView(name: .search, size: 17, color: LMColor.ink3)
                    TextField("按名称 / 场景 / 音色 ID 搜索", text: $voiceSearch)
                        .font(.lm(14))
                        .foregroundStyle(LMColor.ink1)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                }
                .padding(.horizontal, 14)
                .frame(height: 48)
                .background(LMColor.surface2, in: RoundedRectangle(cornerRadius: 12, style: .continuous))
                .overlay(
                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                        .stroke(LMColor.line, lineWidth: 1)
                )

                HStack(spacing: 8) {
                    ForEach(VoiceLanguage.allCases, id: \.self) { language in
                        LMFilterChip(title: language.rawValue, isActive: voiceLanguage == language) {
                            voiceLanguage = language
                        }
                    }
                }

                if filteredVoices.isEmpty {
                    Text("没有匹配的音色")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 24)
                } else {
                    VStack(spacing: 8) {
                        ForEach(filteredVoices) { item in
                            voicePickerRow(item)
                        }
                    }
                }
            }
        }
    }

    private func voicePickerRow(_ item: MixcutVoice) -> some View {
        let selected = item.id == voiceId
        return HStack(spacing: 10) {
            Button {
                voiceId = item.id
                showVoiceSheet = false
                store.showToast("已选择「\(item.name)」")
            } label: {
                HStack(spacing: 12) {
                    LMIconView(name: .volume, size: 17, color: LMColor.ink2)
                        .frame(width: 36, height: 36)
                        .background(LMColor.surface2, in: Circle())
                    VStack(alignment: .leading, spacing: 2) {
                        HStack(spacing: 6) {
                            Text(item.name)
                                .font(.lm(14, .medium))
                                .foregroundStyle(LMColor.ink1)
                                .lineLimit(1)
                            if selected {
                                LMIconView(name: .check, size: 13, weight: .semibold, color: LMColor.primary)
                            }
                        }
                        Text(item.summary)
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
                store.showToast(SimulatedMediaService.previewVoice(item.name))
            } label: {
                LMIconView(name: .play, size: 12, color: LMColor.ink2)
                    .frame(width: 32, height: 32)
                    .overlay(Circle().stroke(LMColor.line, lineWidth: 1))
            }
            .buttonStyle(.plain)
            .accessibilityLabel("试听\(item.name)")
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 10)
        .background(
            selected ? LMColor.primary.opacity(0.1) : LMColor.surface1,
            in: RoundedRectangle(cornerRadius: 13, style: .continuous)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 13, style: .continuous)
                .stroke(selected ? LMColor.primary.opacity(0.45) : LMColor.line, lineWidth: 1)
        )
    }

    // MARK: - Actions

    private func addMaterial() {
        guard materials.count < 24 else { return }
        let index = materials.count
        materials.append(
            MixcutMaterial(
                id: "mm-\(UUID().uuidString)",
                type: index % 2 == 0 ? .video : .image,
                tone: index % MockData.coversCount
            )
        )
    }

    private func addSampleMaterials() {
        let stamp = Int(Date().timeIntervalSince1970 * 1000)
        materials = (0..<13).map { index in
            MixcutMaterial(
                id: "sample-\(index)-\(stamp)",
                type: index < 4 ? .video : .image,
                tone: index % MockData.coversCount
            )
        }
        store.showToast("已添加 13 个示例素材（4 视频 + 9 图片）")
    }

    private func removeMaterial(_ id: String) {
        if materials.count <= 1 {
            showClearConfirm = true
            return
        }
        materials.removeAll { $0.id == id }
    }

    private func runGenerate() {
        guard !generatingCopy else { return }
        let selectedStyle = style
        generatingCopy = true
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.1) {
            copy = selectedStyle.copy
            copyEdited = false
            generatingCopy = false
            store.showToast("文案已生成")
        }
    }

    private func requestGenerate() {
        guard !prompt.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            store.showToast("请先输入文案提示词")
            return
        }
        if !copy.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && copyEdited {
            showOverwriteConfirm = true
            return
        }
        runGenerate()
    }

    private func requestRegenerate() {
        if copyEdited {
            showOverwriteConfirm = true
            return
        }
        runGenerate()
    }

    private func start() {
        guard ready else { return }
        let taskId = store.startCreationTask(
            type: .mixcut,
            title: "智能混剪 · 口播文案",
            subtitle: "\(materials.count) 个素材 · \(voice.name)"
        )
        store.push(.progress(taskId: taskId))
    }
}
