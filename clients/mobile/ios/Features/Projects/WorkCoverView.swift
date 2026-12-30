import SwiftUI

struct WorkCoverView: View {
    let work: WorkItem
    var showsBadge: Bool = false
    var playDiameter: CGFloat = 40
    var playIconSize: CGFloat = 18
    var cornerRadius: CGFloat = 12

    var body: some View {
        GeometryReader { proxy in
            ZStack {
                LMGradient.cover(work.cover)

                Circle()
                    .fill(.white.opacity(0.05))
                    .frame(width: 128, height: 128)
                    .blur(radius: 24)
                    .offset(x: -50, y: proxy.size.height * 0.28)

                if showsBadge {
                    LMChip("成片", foreground: LMColor.ink1, background: .black.opacity(0.4))
                        .padding(8)
                        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
                }

                LMIconView(name: .play, size: playIconSize, color: .white)
                    .frame(width: playDiameter, height: playDiameter)
                    .background(.black.opacity(0.35), in: Circle())

                Text(Formatters.clock(work.durationSec))
                    .font(.lmMono(10.5))
                    .foregroundStyle(LMColor.ink1)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 2)
                    .background(.black.opacity(0.5), in: RoundedRectangle(cornerRadius: 4))
                    .padding(8)
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomTrailing)
            }
            .frame(width: proxy.size.width, height: proxy.size.height)
        }
        .aspectRatio(9.0 / 16.0, contentMode: .fit)
        .clipShape(RoundedRectangle(cornerRadius: cornerRadius, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                .stroke(LMColor.line, lineWidth: 1)
        )
    }
}
