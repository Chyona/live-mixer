import SwiftUI

struct GetKeySheet: View {
    let onClose: () -> Void

    private let steps = [
        "在浏览器打开 jcaigc.cn 并登录",
        "进入控制台查看并复制 API 密钥",
        "返回宜慧剪，粘贴密钥后保存"
    ]

    var body: some View {
        LMSheetFooterScaffold(
            title: "获取密钥",
            onClose: onClose,
            content: {
                VStack(alignment: .leading, spacing: 16) {
                    HStack(spacing: 12) {
                        LMIconView(name: .link, size: 19, color: LMColor.primary)
                            .frame(width: 40, height: 40)
                            .background(
                                LMColor.primarySoft,
                                in: RoundedRectangle(cornerRadius: 11, style: .continuous)
                            )
                        VStack(alignment: .leading, spacing: 2) {
                            Text(LMAppInfo.apiKeyURL)
                                .font(.lm(14, .medium))
                                .foregroundStyle(LMColor.ink1)
                            Text("登录后在控制台查看你的 API 密钥")
                                .font(.lm(12))
                                .foregroundStyle(LMColor.ink3)
                        }
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 12)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(
                        LMColor.surface2.opacity(0.6),
                        in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                    )

                    VStack(alignment: .leading, spacing: 10) {
                        ForEach(Array(steps.enumerated()), id: \.offset) { index, step in
                            HStack(alignment: .top, spacing: 10) {
                                Text("\(index + 1)")
                                    .font(.lmMono(11, .semibold))
                                    .foregroundStyle(LMColor.primary)
                                    .frame(width: 20, height: 20)
                                    .background(LMColor.primarySoft, in: Circle())
                                Text(step)
                                    .font(.lm(13))
                                    .foregroundStyle(LMColor.ink2)
                                    .fixedSize(horizontal: false, vertical: true)
                            }
                        }
                    }

                    Text("密钥仅保存在本机，用于鉴权调用官方网关，不会上传到其它服务。")
                        .font(.lm(12))
                        .foregroundStyle(LMColor.ink3)
                        .fixedSize(horizontal: false, vertical: true)
                }
                .padding(.bottom, 8)
            },
            footer: {
                LMButton(title: "我知道了", fullWidth: true, action: onClose)
            }
        )
    }
}
