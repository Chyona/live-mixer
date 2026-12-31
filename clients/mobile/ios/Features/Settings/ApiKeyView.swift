import SwiftUI

private struct ShakeEffect: GeometryEffect {
    var travel: CGFloat = 4
    var shakes: CGFloat

    var animatableData: CGFloat {
        get { shakes }
        set { shakes = newValue }
    }

    func effectValue(size: CGSize) -> ProjectionTransform {
        ProjectionTransform(
            CGAffineTransform(translationX: travel * sin(shakes * .pi * 6), y: 0)
        )
    }
}

struct ApiKeyView: View {
    @EnvironmentObject private var store: AppStore

    @State private var key = ""
    @State private var hasError = false
    @State private var nudge = 0
    @State private var saving = false
    @State private var showGetKey = false

    private var inputBorderColor: Color {
        hasError ? LMColor.danger : LMColor.line
    }

    var body: some View {
        ZStack {
            LMColor.window.ignoresSafeArea()

            // Ambient brand glow
            Circle()
                .fill(LMColor.primary.opacity(0.25))
                .frame(width: 320, height: 320)
                .blur(radius: 90)
                .offset(x: 0, y: -260)
                .allowsHitTesting(false)
            Circle()
                .fill(LMColor.ai.opacity(0.10))
                .frame(width: 256, height: 256)
                .blur(radius: 90)
                .offset(x: -170, y: 320)
                .allowsHitTesting(false)

            VStack(spacing: 0) {
                ScrollView {
                    VStack(spacing: 0) {
                        brand
                            .padding(.top, 54)
                        Spacer(minLength: 0)
                    }
                    .frame(maxWidth: .infinity, minHeight: 470)
                }
                .scrollIndicators(.hidden)

                form
                    .padding(.horizontal, 20)
                    .padding(.top, 8)
                    .padding(.bottom, 14)
            }
        }
        .sheet(isPresented: $showGetKey) {
            GetKeySheet(onClose: { showGetKey = false })
                .presentationDetents([.height(458)])
                .presentationDragIndicator(.visible)
                .presentationCornerRadius(LMMetrics.sheetRadius)
                .presentationBackground(LMColor.surface1)
        }
    }

    private var brand: some View {
        VStack(spacing: 0) {
            ZStack {
                RoundedRectangle(cornerRadius: 30, style: .continuous)
                    .fill(LMColor.primary.opacity(0.25))
                    .frame(width: 100, height: 100)
                    .blur(radius: 22)
                Image("Logo")
                    .resizable()
                    .scaledToFill()
                    .frame(width: 76, height: 76)
                    .clipShape(RoundedRectangle(cornerRadius: 22, style: .continuous))
                    .overlay(
                        RoundedRectangle(cornerRadius: 22, style: .continuous)
                            .stroke(.white.opacity(0.1), lineWidth: 1)
                    )
                    .shadow(color: .black.opacity(0.45), radius: 20, y: 14)
            }
            .padding(.bottom, 20)

            Text(LMAppInfo.name)
                .font(.lm(28, .bold))
                .tracking(2.2)
                .foregroundStyle(LMColor.ink1)
            Text("直播切片工作台")
                .font(.lm(14))
                .foregroundStyle(LMColor.ink2)
                .padding(.top, 6)

            VStack(spacing: 8) {
                HStack(spacing: 8) {
                    featurePill(icon: .bolt, title: "直播切片", tone: LMColor.primary)
                    featurePill(icon: .mic, title: "智能口播", tone: LMColor.success)
                }
                HStack(spacing: 8) {
                    featurePill(icon: .face, title: "数字人口播", tone: LMColor.ai)
                    featurePill(icon: .scissors, title: "智能混剪", tone: LMColor.primary)
                }
            }
            .padding(.top, 28)

            Text("无需登录 · 配置 API 密钥即可开始创作\n统一导出 9:16 竖屏成片")
                .font(.lm(12.5))
                .foregroundStyle(LMColor.ink3)
                .multilineTextAlignment(.center)
                .lineSpacing(4)
                .padding(.top, 32)
        }
        .padding(.horizontal, 24)
    }

    private func featurePill(icon: LMIcon, title: String, tone: Color) -> some View {
        HStack(spacing: 6) {
            LMIconView(name: icon, size: 15, color: tone)
            Text(title)
                .font(.lm(12.5))
                .foregroundStyle(LMColor.ink2)
        }
        .padding(.horizontal, 14)
        .frame(height: 36)
        .background(.white.opacity(0.04), in: Capsule())
        .overlay(Capsule().stroke(.white.opacity(0.07), lineWidth: 1))
    }

    private var form: some View {
        VStack(spacing: 0) {
            HStack {
                Text("API 密钥")
                    .font(.lm(12.5, .medium))
                    .foregroundStyle(LMColor.ink2)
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
            .padding(.horizontal, 4)
            .padding(.bottom, 8)

            SecureField("sk-...", text: $key)
                .font(.lmMono(14))
                .foregroundStyle(LMColor.ink1)
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
                .submitLabel(.done)
                .onSubmit(submit)
                .onChange(of: key) { _, _ in
                    if hasError { hasError = false }
                }
                .padding(.horizontal, 14)
                .frame(height: 48)
                .background(
                    LMColor.surface2,
                    in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                        .stroke(inputBorderColor, lineWidth: 1)
                )
                .modifier(ShakeEffect(shakes: CGFloat(nudge)))
                .animation(.linear(duration: 0.36), value: nudge)

            LMButton(
                title: saving ? "验证中…" : "保存并进入",
                fullWidth: true,
                isDisabled: saving,
                isLoading: saving,
                action: submit
            )
            .padding(.top, 12)

            Text("密钥仅保存在本机，用于鉴权调用云端 AI 与 ASR 能力")
                .font(.lm(11.5))
                .foregroundStyle(LMColor.ink3)
                .multilineTextAlignment(.center)
                .padding(.top, 10)
        }
    }

    private func submit() {
        guard !saving else { return }
        let trimmed = key.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else {
            hasError = true
            nudge += 1
            store.showToast("请输入 API 密钥")
            return
        }
        hasError = false
        saving = true
        Task { @MainActor in
            let message = await store.verifyApiKey(trimmed)
            saving = false
            if let message {
                hasError = true
                nudge += 1
                store.showToast(message)
            } else {
                store.saveApiKey(trimmed)
                store.showToast("API 密钥已保存，欢迎使用宜慧剪")
            }
        }
    }
}
