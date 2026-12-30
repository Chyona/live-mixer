import SwiftUI

private struct OralVideo: Equatable {
    let name: String
    let duration: String
}

private enum DenoiseLevel: String, CaseIterable, Hashable {
    case light = "轻度"
    case standard = "标准"
    case strong = "强力"
}

struct OralView: View {
    @EnvironmentObject private var store: AppStore

    @State private var video: OralVideo?
    @State private var templateId = "qingtou"
    @State private var materials: [String] = []
    @State private var bgm = true
    @State private var sfx = true
    @State private var cutBreath = true
    @State private var extraInstruction = ""
    @State private var denoise = false
    @State private var denoiseLevel: DenoiseLevel = .standard

    private var ready: Bool { video != nil }

    private var denoiseOptions: [LMSegmentOption<DenoiseLevel>] {
        DenoiseLevel.allCases.map { LMSegmentOption(label: $0.rawValue, value: $0) }
    }

    var body: some View {
        VStack(spacing: 0) {
            LMNavBar(title: "智能口播", onBack: store.pop)

            ScrollView {
                VStack(alignment: .leading, spacing: 20) {
                    Text("上传口播视频，选择包装模板并调整声音，生成 \(LMAppInfo.outputLabel)成片。")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                        .lineSpacing(4)
                        .fixedSize(horizontal: false, vertical: true)

                    talkVideoSection
                    templateSection
                    materialsSection
                    soundSection
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.top, 4)
                .padding(.bottom, 20)
            }
            .scrollIndicators(.hidden)

            bottomAction
        }
        .background(LMColor.window)
    }

    // MARK: - 1. Talk video

    private var talkVideoSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("口播视频")
            if let video {
                LMCard(padding: 12) {
                    HStack(alignment: .top, spacing: 12) {
                        Button {
                            store.showToast(SimulatedMediaService.previewTalkVideo())
                        } label: {
                            ZStack {
                                LMGradient.cover(0)
                                LMIconView(name: .play, size: 13, color: .white)
                                    .frame(width: 28, height: 28)
                                    .background(.black.opacity(0.4), in: Circle())
                            }
                            .aspectRatio(9.0 / 16.0, contentMode: .fit)
                            .frame(width: 66)
                            .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                        }
                        .buttonStyle(.plain)
                        .accessibilityLabel("预览口播原片")

                        VStack(alignment: .leading, spacing: 0) {
                            Text(video.name)
                                .font(.lm(14, .medium))
                                .foregroundStyle(LMColor.ink1)
                                .lineLimit(1)
                            Text(video.duration)
                                .font(.lmMono(12))
                                .foregroundStyle(LMColor.ink3)
                                .padding(.top, 4)
                            Text("成片固定 \(LMAppInfo.outputLabel)（\(LMAppInfo.outputResolution)），不提供画幅选择")
                                .font(.lm(11.5))
                                .foregroundStyle(LMColor.ink3)
                                .lineSpacing(3)
                                .fixedSize(horizontal: false, vertical: true)
                                .padding(.top, 4)
                            HStack(spacing: 8) {
                                LMButton(title: "替换", variant: .secondary, size: .sm, action: uploadVideo)
                                LMButton(title: "移除", variant: .ghost, size: .sm) {
                                    self.video = nil
                                }
                            }
                            .padding(.top, 10)
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                    }
                }
            } else {
                Button(action: uploadVideo) {
                    VStack(spacing: 8) {
                        LMIconView(name: .upload, size: 22, color: LMColor.ink2)
                            .frame(width: 44, height: 44)
                            .background(LMColor.surface2, in: Circle())
                        Text("上传口播视频")
                            .font(.lm(15, .medium))
                            .foregroundStyle(LMColor.ink1)
                        Text("一段真人口播即可开始；相关素材可按需添加")
                            .font(.lm(12))
                            .foregroundStyle(LMColor.ink3)
                            .multilineTextAlignment(.center)
                    }
                    .padding(.horizontal, 16)
                    .padding(.vertical, 28)
                    .frame(maxWidth: .infinity)
                    .background(
                        RoundedRectangle(cornerRadius: 16, style: .continuous)
                            .strokeBorder(
                                LMColor.lineStrong,
                                style: StrokeStyle(lineWidth: 1, dash: [5, 4])
                            )
                    )
                }
                .buttonStyle(.plain)
            }
        }
    }

    // MARK: - 2. Templates

    private var templateSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("包装模板") {
                Text("仅开放 2 套")
                    .font(.lm(13))
                    .foregroundStyle(LMColor.ink3)
            }
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(alignment: .top, spacing: 12) {
                    ForEach(MockData.oralTemplates) { template in
                        templateCard(template)
                    }
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
            }
            .padding(.horizontal, -LMMetrics.pageHorizontal)
        }
    }

    private func templateCard(_ template: OralTemplate) -> some View {
        let selected = template.id == templateId
        return Button {
            selectTemplate(template)
        } label: {
            VStack(alignment: .leading, spacing: 0) {
                HStack {
                    if template.available {
                        Text("模板")
                            .font(.lm(9.5))
                            .foregroundStyle(.white.opacity(0.85))
                            .padding(.horizontal, 6)
                            .padding(.vertical, 2)
                            .background(.black.opacity(0.3), in: Capsule())
                    } else {
                        HStack(spacing: 3) {
                            LMIconView(name: .lock, size: 9, color: .white.opacity(0.75))
                            Text("即将上线")
                                .font(.lm(9.5))
                                .foregroundStyle(.white.opacity(0.75))
                        }
                        .padding(.horizontal, 6)
                        .padding(.vertical, 2)
                        .background(.black.opacity(0.35), in: Capsule())
                    }
                    Spacer(minLength: 0)
                    if selected {
                        LMIconView(name: .check, size: 11, weight: .bold, color: LMColor.primaryForeground)
                            .frame(width: 20, height: 20)
                            .background(LMColor.primary, in: Circle())
                    }
                }
                Spacer(minLength: 0)
                VStack(alignment: .leading, spacing: 2) {
                    Text(template.name)
                        .font(.lm(13, .semibold))
                        .foregroundStyle(.white.opacity(0.95))
                        .lineLimit(1)
                    Text(template.desc)
                        .font(.lm(10.5))
                        .foregroundStyle(.white.opacity(0.6))
                        .lineLimit(1)
                }
            }
            .padding(10)
            .frame(width: 118, height: 118 * 16 / 9, alignment: .topLeading)
            .background(LMGradient.oral(template.accent))
            .overlay {
                Text(String(template.name.prefix(2)))
                    .font(.lm(26, .bold))
                    .foregroundStyle(.white.opacity(0.1))
            }
            .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .stroke(selected ? LMColor.primary : LMColor.line, lineWidth: 2)
            )
            .opacity(template.available ? 1 : 0.6)
        }
        .buttonStyle(.plain)
        .accessibilityLabel(template.name)
    }

    // MARK: - 3. Related materials

    private var materialsSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("相关素材（可选）") {
                Text("\(materials.count) / 24")
                    .font(.lm(13))
                    .foregroundStyle(LMColor.ink3)
            }

            if materials.isEmpty {
                Button {
                    addMaterial()
                } label: {
                    VStack(spacing: 8) {
                        LMIconView(name: .image, size: 22, color: LMColor.ink3)
                            .frame(width: 44, height: 44)
                            .background(LMColor.surface2, in: Circle())
                        Text("添加素材")
                            .font(.lm(14, .medium))
                            .foregroundStyle(LMColor.ink1)
                        Text("可选：上传产品、场景或细节画面，AI 会按口播语义自动插入 B-Roll；不添加也能直接按纯口播成片。")
                            .font(.lm(12))
                            .foregroundStyle(LMColor.ink3)
                            .lineSpacing(3)
                            .multilineTextAlignment(.center)
                            .fixedSize(horizontal: false, vertical: true)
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
                }
                .buttonStyle(.plain)
            } else {
                LazyVGrid(
                    columns: [
                        GridItem(.flexible(), spacing: 10),
                        GridItem(.flexible(), spacing: 10),
                        GridItem(.flexible(), spacing: 10)
                    ],
                    spacing: 10
                ) {
                    ForEach(Array(materials.enumerated()), id: \.element) { index, id in
                        materialCell(id: id, index: index)
                    }
                    if materials.count < 24 {
                        Button {
                            addMaterial()
                        } label: {
                            VStack(spacing: 4) {
                                LMIconView(name: .image, size: 20, color: LMColor.ink3)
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

    private func materialCell(id: String, index: Int) -> some View {
        Color.clear
            .aspectRatio(1, contentMode: .fit)
            .overlay {
                ZStack {
                    LMGradient.cover(index)
                    LMIconView(name: .image, size: 20, color: .white.opacity(0.6))
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .stroke(LMColor.line, lineWidth: 1)
            )
            .overlay(alignment: .topTrailing) {
                Button {
                    materials.removeAll { $0 == id }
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

    // MARK: - 4. Sound

    private var soundSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("声音包装")
            LMCard(padding: 0) {
                VStack(spacing: 0) {
                    LMSwitchRow(
                        title: "BGM",
                        desc: "自动匹配口播节奏的背景音乐",
                        isOn: bgm,
                        onChange: { bgm = $0 }
                    )
                    LMDivider()
                    LMSwitchRow(
                        title: "音效",
                        desc: "转场与关键词提示音效",
                        isOn: sfx,
                        onChange: { sfx = $0 }
                    )
                    LMDivider()
                    LMSwitchRow(
                        title: "剪气口",
                        desc: "删除呼吸声与长停顿，保留 0.4 秒自然换气",
                        isOn: cutBreath,
                        onChange: { cutBreath = $0 }
                    ) {
                        LMTextArea(
                            placeholder: "额外删除指令（选填）：例如删除语气词、重复的句子或 00:12–00:18",
                            text: $extraInstruction,
                            height: 72,
                            fontSize: 13
                        )
                    }
                    LMDivider()
                    LMSwitchRow(
                        title: "降噪",
                        desc: "抑制环境噪声，人声更清晰",
                        isOn: denoise,
                        onChange: { denoise = $0 }
                    ) {
                        LMSegmented(options: denoiseOptions, selection: $denoiseLevel)
                            .frame(width: 210)
                    }
                }
                .padding(.horizontal, 16)
            }
            Text("配置阶段不预测删除数量、片段位置或成片时长，所有处理在点击「一键包装」后执行。")
                .font(.lm(11.5))
                .foregroundStyle(LMColor.ink3)
                .lineSpacing(3)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.top, 8)
        }
    }

    // MARK: - Sticky action

    private var bottomAction: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(ready ? "准备就绪，可以开始一键包装" : "还差一步：上传口播视频")
                .font(.lm(12.5, ready ? .medium : .regular))
                .foregroundStyle(ready ? LMColor.success : LMColor.ink3)
            LMButton(
                title: "一键包装",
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

    private func uploadVideo() {
        video = OralVideo(name: "口播原片_1228.mp4", duration: "01:48")
        store.showToast("已上传口播视频")
    }

    private func selectTemplate(_ template: OralTemplate) {
        guard template.available else {
            store.showToast("当前版本仅开放『清透讲解』『升学规划』模板，其它模板即将上线")
            return
        }
        templateId = template.id
    }

    private func addMaterial() {
        guard materials.count < 24 else { return }
        materials.append("m-\(UUID().uuidString)")
    }

    private func start() {
        guard ready else { return }
        let template = MockData.oralTemplates.first(where: { $0.id == templateId })
        let taskId = store.startCreationTask(
            type: .oral,
            title: "智能口播 · 真人口播包装",
            subtitle: "\(template?.name ?? "清透讲解") · \(materials.count) 个相关素材"
        )
        store.push(.progress(taskId: taskId))
    }
}
