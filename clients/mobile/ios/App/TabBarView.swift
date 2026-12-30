import SwiftUI

struct LMTabBar: View {
    @EnvironmentObject private var store: AppStore

    private let items: [(tab: Tab, icon: LMIcon)] = [
        (.home, .home),
        (.works, .works),
        (.tasks, .tasks),
        (.profile, .user)
    ]

    private var activeCount: Int {
        store.tasks.filter(TaskRules.isActive).count
    }

    var body: some View {
        HStack(spacing: 0) {
            ForEach(items, id: \.tab) { item in
                let active = store.tab == item.tab
                Button {
                    PlatformActions.lightImpact()
                    store.switchTab(item.tab)
                } label: {
                    VStack(spacing: 2) {
                        ZStack(alignment: .topTrailing) {
                            LMIconView(
                                name: item.icon,
                                size: 23,
                                weight: active ? .semibold : .regular,
                                color: active ? LMColor.primary : LMColor.ink3
                            )
                            .frame(width: 28, height: 26)
                            if item.tab == .tasks && activeCount > 0 {
                                Text("\(activeCount)")
                                    .font(.lmMono(10, .medium))
                                    .foregroundStyle(.white)
                                    .padding(.horizontal, 4)
                                    .frame(minWidth: 16, minHeight: 16)
                                    .background(LMColor.danger, in: Capsule())
                                    .offset(x: 8, y: -5)
                            }
                        }
                        Text(item.tab.label)
                            .font(.lm(10.5, active ? .medium : .regular))
                            .foregroundStyle(active ? LMColor.primary : LMColor.ink3)
                    }
                    .frame(maxWidth: .infinity)
                    .frame(height: 54)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(item.tab.label)
                .accessibilityAddTraits(active ? .isSelected : [])
            }
        }
        .background(LMColor.window.ignoresSafeArea(edges: .bottom))
        .overlay(alignment: .top) {
            LMDivider()
        }
    }
}
