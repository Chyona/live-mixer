import SwiftUI

private struct StudioModule: Identifiable {
    let id = UUID()
    let route: Route
    let title: String
    let desc: String
    let steps: [String]
    let icon: LMIcon
    let foreground: Color
    let background: Color
}

private let studioModules: [StudioModule] = [
    StudioModule(
        route: .oral,
        title: "智能口播",
        desc: "上传一段真人口播，选择包装模板与声音，一键成片；相关素材可选。",
        steps: ["上传口播", "模板与声音", "一键包装"],
        icon: .mic,
        foreground: LMColor.primary,
        background: LMColor.primarySoft
    ),
    StudioModule(
        route: .digital,
        title: "数字人口播",
        desc: "正脸视频或预置形象 + AI 口播稿 + 声音，生成会说话的数字人成片。",
        steps: ["形象与声音", "AI 写口播稿", "生成成片"],
        icon: .face,
        foreground: LMColor.success,
        background: LMColor.successSoft
    ),
    StudioModule(
        route: .mixcut,
        title: "智能混剪",
        desc: "多段视频与图片素材，输入文案提示词，自动配音、字幕与镜头匹配。",
        steps: ["添加素材", "生成文案", "一键成片"],
        icon: .scissors,
        foreground: LMColor.ai,
        background: LMColor.aiSoft
    )
]

struct CreateView: View {
    @EnvironmentObject private var store: AppStore

    var body: some View {
        VStack(spacing: 0) {
            LMNavBar(title: "创作中心", onBack: store.pop)

            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    Text("选择一种创作方式，手机也能随时开始；统一输出 9:16 竖屏成片（1080 × 1920），生成完成后成片自动保存并进入作品库。")
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                        .lineSpacing(4)
                        .fixedSize(horizontal: false, vertical: true)
                        .padding(.top, 4)
                        .padding(.bottom, 4)

                    ForEach(studioModules) { module in
                        moduleCard(module)
                    }

                    Text("直播录制与一键成片在首页 · 直播切片")
                        .font(.lm(12))
                        .foregroundStyle(LMColor.ink3)
                        .frame(maxWidth: .infinity)
                        .padding(.top, 4)
                }
                .padding(.horizontal, LMMetrics.pageHorizontal)
                .padding(.bottom, 24)
            }
            .scrollIndicators(.hidden)
        }
        .background(LMColor.window)
    }

    private func moduleCard(_ module: StudioModule) -> some View {
        LMCard {
            VStack(alignment: .leading, spacing: 14) {
                HStack(alignment: .top, spacing: 12) {
                    LMIconView(name: module.icon, size: 22, color: module.foreground)
                        .frame(width: 44, height: 44)
                        .background(
                            module.background,
                            in: RoundedRectangle(cornerRadius: 13, style: .continuous)
                        )
                    VStack(alignment: .leading, spacing: 4) {
                        Text(module.title)
                            .font(.lm(16, .semibold))
                            .foregroundStyle(LMColor.ink1)
                        Text(module.desc)
                            .font(.lm(12.5))
                            .foregroundStyle(LMColor.ink3)
                            .lineSpacing(3)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }

                HStack(spacing: 6) {
                    ForEach(Array(module.steps.enumerated()), id: \.offset) { index, step in
                        HStack(spacing: 6) {
                            Text("\(index + 1) · \(step)")
                                .font(.lm(11.5))
                                .foregroundStyle(LMColor.ink2)
                                .padding(.horizontal, 10)
                                .padding(.vertical, 4)
                                .background(LMColor.surface2, in: Capsule())
                            if index < module.steps.count - 1 {
                                LMIconView(name: .chevronRight, size: 12, color: LMColor.ink3)
                            }
                        }
                    }
                }

                LMButton(title: "开始", size: .md, fullWidth: true) {
                    store.push(module.route)
                }
            }
        }
    }
}
