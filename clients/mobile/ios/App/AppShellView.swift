import SwiftUI

struct AppShellView: View {
    @EnvironmentObject private var store: AppStore

    var body: some View {
        ZStack(alignment: .bottom) {
            LMColor.window.ignoresSafeArea()

            content
                .frame(maxWidth: .infinity, maxHeight: .infinity)

            if let toast = store.toast {
                LMToastBanner(toast: toast, onAction: store.performToastAction)
                    .padding(.bottom, 84)
                    .transition(.opacity.combined(with: .move(edge: .bottom)))
                    .zIndex(60)
            }
        }
        .animation(.easeOut(duration: 0.18), value: store.toast)
        .animation(.easeOut(duration: 0.22), value: store.stack)
        .animation(.easeInOut(duration: 0.16), value: store.tab)
        .preferredColorScheme(.dark)
        .onAppear {
            store.start()
        }
    }

    @ViewBuilder
    private var content: some View {
        if store.apiKey == nil {
            ApiKeyView()
                .transition(.opacity)
        } else if let route = store.stack.last {
            routeView(route)
                .id(route.screenKey)
                .transition(
                    .asymmetric(
                        insertion: .move(edge: .trailing).combined(with: .opacity),
                        removal: .opacity
                    )
                )
        } else {
            TabRootView()
                .id("tab-\(store.tab.rawValue)")
                .transition(.opacity)
        }
    }

    @ViewBuilder
    private func routeView(_ route: Route) -> some View {
        switch route {
        case .sourceLibrary:
            SourceLibraryView()
        case .create:
            CreateView()
        case .oral:
            OralView()
        case .digital:
            DigitalView()
        case .mixcut:
            MixcutView()
        case .progress(let taskId):
            TaskProgressView(taskId: taskId)
        case .work(let workId):
            WorkDetailView(workId: workId)
        }
    }
}

private struct TabRootView: View {
    @EnvironmentObject private var store: AppStore

    var body: some View {
        VStack(spacing: 0) {
            ZStack(alignment: .bottom) {
                tabContent
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)

                if let active = store.activeTasksSorted.first {
                    MiniStatusPill(task: active, activeCount: store.activeTasksSorted.count)
                        .padding(.bottom, 8)
                        .transition(.opacity)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)

            LMTabBar()
        }
        .background(LMColor.window.ignoresSafeArea())
    }

    @ViewBuilder
    private var tabContent: some View {
        switch store.tab {
        case .home:
            HomeView()
        case .works:
            WorksView()
        case .tasks:
            TasksView()
        case .profile:
            ProfileView()
        }
    }
}

private struct MiniStatusPill: View {
    @EnvironmentObject private var store: AppStore
    let task: CreationTask
    let activeCount: Int

    @State private var pulse = false

    private var label: String {
        if task.status == .queued {
            return "排队中 · 第 1 位"
        }
        let percent = Int(task.progress.rounded())
        return "\(TaskRules.stageLabel(task)) \(percent)% · \(Formatters.clock(task.elapsed))"
    }

    var body: some View {
        Button {
            store.push(.progress(taskId: task.id))
        } label: {
            HStack(spacing: 8) {
                Circle()
                    .fill(LMColor.primary)
                    .frame(width: 6, height: 6)
                    .opacity(pulse ? 0.35 : 1)
                    .animation(
                        .easeInOut(duration: 1.2).repeatForever(autoreverses: true),
                        value: pulse
                    )
                Text(label)
                    .font(.lmMono(12))
                    .foregroundStyle(LMColor.ink1)
                if activeCount > 1 {
                    Text("+\(activeCount - 1)")
                        .font(.lm(12))
                        .foregroundStyle(LMColor.ink3)
                }
            }
            .padding(.horizontal, 14)
            .frame(height: 36)
            .background(LMColor.surface2.opacity(0.96), in: Capsule())
            .overlay(Capsule().stroke(LMColor.primary.opacity(0.3), lineWidth: 1))
            .shadow(color: .black.opacity(0.45), radius: 12, y: 8)
        }
        .buttonStyle(.plain)
        .onAppear { pulse = true }
    }
}
