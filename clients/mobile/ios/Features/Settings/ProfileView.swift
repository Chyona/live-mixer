import SwiftUI

struct ProfileView: View {
    @EnvironmentObject private var store: AppStore

    @State private var autoSave = true
    @State private var notify = true
    @State private var wifiOnly = false
    @State private var cache = "86 MB"

    @State private var showClearConfirm = false
    @State private var showAbout = false
    @State private var showFeedback = false
    @State private var showKeyEdit = false

    private var maskedKey: String {
        guard let apiKey = store.apiKey, !apiKey.isEmpty else { return "未配置" }
        return Formatters.maskApiKey(apiKey)
    }

    private var apiHost: String {
        LMAppInfo.apiAddress.replacingOccurrences(of: "https://", with: "")
    }

    var body: some View {
        ScrollView {
            VStack(spacing: 0) {
                LMPageTitle(title: "我的")

                VStack(alignment: .leading, spacing: 16) {
                    serviceSection

                    VStack(alignment: .leading, spacing: 0) {
                        LMSectionHeader("创作与导出")
                        LMCard(padding: 0) {
                            LMSwitchRow(
                                title: "自动保存到相册",
                                desc: "成片生成后自动保存到系统相册",
                                isOn: autoSave,
                                onChange: { autoSave = $0 }
                            )
                            .padding(.horizontal, 16)
                        }
                        Text("移动端只导出 9:16 竖屏视频（\(LMAppInfo.outputResolution)），不提供画幅设置。")
                            .font(.lm(11.5))
                            .foregroundStyle(LMColor.ink3)
                            .lineSpacing(3)
                            .fixedSize(horizontal: false, vertical: true)
                            .padding(.top, 8)
                            .padding(.horizontal, 4)
                    }

                    generalSection

                    Text("宜慧剪 · 移动端")
                        .font(.lm(11.5))
                        .foregroundStyle(LMColor.ink3)
                        .frame(maxWidth: .infinity)
                        .padding(.top, 4)
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.bottom, 24)
            }
        }
        .scrollIndicators(.hidden)
        .background(LMColor.window)
        .sheet(isPresented: $showClearConfirm) {
            LMConfirmSheet(
                title: "清理缓存？",
                descriptionText: "将清理临时缓存文件（\(cache)），不会影响成片与源视频。",
                confirmLabel: "清理",
                onConfirm: {
                    cache = "0 MB"
                    store.showToast("缓存已清理")
                },
                onClose: { showClearConfirm = false }
            )
            .presentationDetents([.height(250)])
            .presentationDragIndicator(.visible)
            .interactiveDismissDisabled()
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
        .sheet(isPresented: $showKeyEdit) {
            ApiKeyEditSheet(
                initialKey: store.apiKey ?? "",
                onClose: { showKeyEdit = false },
                onSave: { newKey in
                    Task { @MainActor in
                        let message = await store.verifyApiKey(newKey)
                        if let message {
                            store.showToast(message)
                        } else {
                            store.saveApiKey(newKey)
                            showKeyEdit = false
                            store.showToast("API 密钥已保存")
                        }
                    }
                }
            )
            .presentationDetents([.height(430)])
            .presentationDragIndicator(.visible)
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
        .sheet(isPresented: $showAbout) {
            AboutSheet(
                onClose: { showAbout = false },
                onFeedback: {
                    showAbout = false
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) {
                        showFeedback = true
                    }
                },
                onCheckUpdate: {
                    store.showToast("当前已是最新版本（v1.0.0）")
                }
            )
            .presentationDetents([.height(604)])
            .presentationDragIndicator(.visible)
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
        .sheet(isPresented: $showFeedback) {
            FeedbackSheet(
                onClose: { showFeedback = false },
                onSubmit: {
                    showFeedback = false
                    store.showToast("问题反馈已提交，感谢反馈")
                }
            )
            .presentationDetents([.height(426)])
            .presentationDragIndicator(.visible)
            .presentationCornerRadius(LMMetrics.sheetRadius)
            .presentationBackground(LMColor.surface1)
        }
    }

    // MARK: - Sections

    private var serviceSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("服务连接")
            LMCard(padding: 0) {
                VStack(spacing: 0) {
                    Button {
                        showKeyEdit = true
                    } label: {
                        HStack(spacing: 12) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("API 密钥")
                                    .font(.lm(15, .medium))
                                    .foregroundStyle(LMColor.ink1)
                                Text("用于鉴权调用云端 AI 与 ASR 能力")
                                    .font(.lm(12.5))
                                    .foregroundStyle(LMColor.ink3)
                            }
                            Spacer(minLength: 0)
                            HStack(spacing: 4) {
                                Text(maskedKey)
                                    .font(.lmMono(12.5))
                                    .foregroundStyle(LMColor.ink3)
                                LMIconView(name: .chevronRight, size: 17, color: LMColor.ink3)
                            }
                        }
                        .padding(.vertical, 8)
                        .frame(minHeight: 56)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)

                    LMDivider()

                    HStack(spacing: 12) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("API 地址")
                                .font(.lm(15, .medium))
                                .foregroundStyle(LMColor.ink1)
                            Text("由官方统一提供，暂不支持修改")
                                .font(.lm(12.5))
                                .foregroundStyle(LMColor.ink3)
                        }
                        Spacer(minLength: 0)
                        Text(apiHost)
                            .font(.lmMono(12))
                            .foregroundStyle(LMColor.ink3)
                    }
                    .padding(.vertical, 8)
                    .frame(minHeight: 56)
                }
                .padding(.horizontal, 16)
            }
        }
    }

    private var generalSection: some View {
        VStack(alignment: .leading, spacing: 0) {
            LMSectionHeader("通用")
            LMCard(padding: 0) {
                VStack(spacing: 0) {
                    LMSwitchRow(
                        title: "任务完成提醒",
                        desc: "任务完成或失败时发送通知与 Toast",
                        isOn: notify,
                        onChange: { notify = $0 }
                    )
                    LMDivider()
                    LMSwitchRow(
                        title: "仅 Wi-Fi 下下载成片",
                        desc: "开启后蜂窝网络只生成不下载",
                        isOn: wifiOnly,
                        onChange: { wifiOnly = $0 }
                    )
                    LMDivider()
                    Button {
                        showClearConfirm = true
                    } label: {
                        HStack(spacing: 12) {
                            Text("清理缓存")
                                .font(.lm(15, .medium))
                                .foregroundStyle(LMColor.ink1)
                            Spacer(minLength: 0)
                            HStack(spacing: 4) {
                                Text(cache)
                                    .font(.lmMono(13))
                                    .foregroundStyle(LMColor.ink3)
                                LMIconView(name: .chevronRight, size: 17, color: LMColor.ink3)
                            }
                        }
                        .padding(.vertical, 8)
                        .frame(minHeight: 56)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    LMDivider()
                    Button {
                        showAbout = true
                    } label: {
                        HStack(spacing: 12) {
                            Text("关于与更新")
                                .font(.lm(15, .medium))
                                .foregroundStyle(LMColor.ink1)
                            Spacer(minLength: 0)
                            HStack(spacing: 4) {
                                Text("v\(LMAppInfo.version)")
                                    .font(.lmMono(13))
                                    .foregroundStyle(LMColor.ink3)
                                LMIconView(name: .chevronRight, size: 17, color: LMColor.ink3)
                            }
                        }
                        .padding(.vertical, 8)
                        .frame(minHeight: 56)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
                .padding(.horizontal, 16)
            }
        }
    }
}

private struct ApiKeyEditSheet: View {
    @EnvironmentObject private var store: AppStore
    let initialKey: String
    let onClose: () -> Void
    let onSave: (String) -> Void

    @State private var draft: String = ""
    @State private var hasError = false
    @State private var showGetKey = false

    var body: some View {
        LMSheetFooterScaffold(
            title: "API 密钥",
            onClose: onClose,
            content: {
                VStack(alignment: .leading, spacing: 12) {
                    HStack {
                        Text("密钥仅保存在本机")
                            .font(.lm(12.5))
                            .foregroundStyle(LMColor.ink3)
                        Spacer()
                        Button {
                            showGetKey = true
                        } label: {
                            HStack(spacing: 4) {
                                LMIconView(name: .link, size: 13, color: LMColor.primary)
                                Text("获取密钥")
                                    .font(.lm(12.5, .medium))
                                    .foregroundStyle(LMColor.primary)
                            }
                            .frame(height: 32)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                    }
                    LMInputField(
                        placeholder: "sk-...",
                        text: $draft,
                        secure: true,
                        monospace: true,
                        hasError: hasError,
                        onSubmit: save
                    )
                    .onChange(of: draft) { _, _ in
                        if hasError { hasError = false }
                    }
                    Text("密钥用于鉴权调用官方网关（已聚合 ASR 语音识别与大模型能力）；未配置时无法使用创作功能。")
                        .font(.lm(12))
                        .foregroundStyle(LMColor.ink3)
                        .lineSpacing(3)
                        .fixedSize(horizontal: false, vertical: true)
                }
                .padding(.bottom, 2)
            },
            footer: {
                LMButton(title: "保存", fullWidth: true, action: save)
            }
        )
        .onAppear {
            draft = initialKey
        }
        .sheet(isPresented: $showGetKey) {
            GetKeySheet(onClose: { showGetKey = false })
                .presentationDetents([.height(458)])
                .presentationDragIndicator(.visible)
                .presentationCornerRadius(LMMetrics.sheetRadius)
                .presentationBackground(LMColor.surface1)
        }
    }

    private func save() {
        let trimmed = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else {
            hasError = true
            store.showToast("请输入 API 密钥")
            return
        }
        onSave(trimmed)
    }
}

private struct AboutSheet: View {
    let onClose: () -> Void
    let onFeedback: () -> Void
    let onCheckUpdate: () -> Void

    var body: some View {
        LMSheetFooterScaffold(
            title: "关于与更新",
            onClose: onClose,
            content: {
                VStack(spacing: 0) {
                    Image("Logo")
                        .resizable()
                        .scaledToFill()
                        .frame(width: 64, height: 64)
                        .clipShape(RoundedRectangle(cornerRadius: 18, style: .continuous))
                        .overlay(
                            RoundedRectangle(cornerRadius: 18, style: .continuous)
                                .stroke(LMColor.line, lineWidth: 1)
                        )
                        .padding(.top, 4)
                    Text("宜慧剪")
                        .font(.lm(17, .semibold))
                        .foregroundStyle(LMColor.ink1)
                        .padding(.top, 12)
                    Text("v\(LMAppInfo.version)")
                        .font(.lmMono(12))
                        .foregroundStyle(LMColor.ink3)
                        .padding(.top, 2)
                    Text("新版本会在后台自动下载，下次启动时安装")
                        .font(.lm(12))
                        .foregroundStyle(LMColor.ink3)
                        .padding(.top, 8)

                    VStack(spacing: 8) {
                        infoRow(label: "公司", value: "深圳市逗赛科技有限公司")
                        infoRow(label: "官网", value: "https://www.gogoshine.com/", isPrimary: true)
                        infoRow(label: "开源协议", value: "Apache-2.0")
                    }
                    .padding(12)
                    .background(
                        LMColor.surface2.opacity(0.6),
                        in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                    )
                    .padding(.top, 16)
                }
                .frame(maxWidth: .infinity)
                .padding(.bottom, 2)
            },
            footer: {
                HStack(spacing: 12) {
                    LMButton(title: "反馈问题", variant: .secondary, fullWidth: true, action: onFeedback)
                    LMButton(title: "检查更新", fullWidth: true, action: onCheckUpdate)
                }
            }
        )
    }

    private func infoRow(label: String, value: String, isPrimary: Bool = false) -> some View {
        HStack(spacing: 12) {
            Text(label)
                .font(.lm(12.5))
                .foregroundStyle(LMColor.ink3)
            Spacer(minLength: 0)
            Text(value)
                .font(.lm(12.5))
                .foregroundStyle(isPrimary ? LMColor.primary : LMColor.ink2)
                .lineLimit(1)
        }
    }
}

private struct FeedbackSheet: View {
    let onClose: () -> Void
    let onSubmit: () -> Void

    @State private var feedback = ""

    private var canSubmit: Bool {
        !feedback.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    var body: some View {
        LMSheetFooterScaffold(
            title: "反馈问题",
            onClose: onClose,
            content: {
                VStack(alignment: .leading, spacing: 10) {
                    Text("请描述遇到的问题（将附带当前版本、系统信息与近期日志）：")
                        .font(.lm(12.5))
                        .foregroundStyle(LMColor.ink3)
                        .lineSpacing(3)
                        .fixedSize(horizontal: false, vertical: true)
                    LMTextArea(
                        placeholder: "请描述遇到的问题…",
                        text: $feedback,
                        height: 150
                    )
                }
                .padding(.bottom, 2)
            },
            footer: {
                LMButton(
                    title: "提交反馈",
                    fullWidth: true,
                    isDisabled: !canSubmit
                ) {
                    onSubmit()
                }
            }
        )
    }
}
