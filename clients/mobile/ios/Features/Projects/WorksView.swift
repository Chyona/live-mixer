import SwiftUI

struct WorksView: View {
    @EnvironmentObject private var store: AppStore

    private let columns = [
        GridItem(.flexible(), spacing: 12),
        GridItem(.flexible(), spacing: 12)
    ]

    var body: some View {
        ScrollView {
            VStack(spacing: 0) {
                LMPageTitle(
                    eyebrow: "\(store.works.count) 个成片 · 自动保存",
                    title: "成片"
                )

                if store.works.isEmpty {
                    LMEmptyState(
                        icon: .works,
                        title: "还没有成片",
                        desc: "完成一次创作后，成片会自动出现在这里。",
                        actionTitle: "去创作",
                        action: { store.push(.create) }
                    )
                } else {
                    LazyVGrid(columns: columns, alignment: .leading, spacing: 12) {
                        ForEach(store.works) { work in
                            Button {
                                store.push(.work(workId: work.id))
                            } label: {
                                VStack(alignment: .leading, spacing: 0) {
                                    WorkCoverView(
                                        work: work,
                                        showsBadge: true,
                                        playDiameter: 40,
                                        playIconSize: 18
                                    )
                                    Text(work.title)
                                        .font(.lm(13, .medium))
                                        .foregroundStyle(LMColor.ink1)
                                        .lineLimit(2)
                                        .multilineTextAlignment(.leading)
                                        .fixedSize(horizontal: false, vertical: true)
                                        .padding(.top, 8)
                                    Text("\(work.kind.label) · \(Formatters.relative(work.createdAt))")
                                        .font(.lm(11))
                                        .foregroundStyle(LMColor.ink3)
                                        .padding(.top, 4)
                                }
                                .frame(maxWidth: .infinity, alignment: .leading)
                            }
                            .buttonStyle(.plain)
                        }
                    }
                    .padding(.horizontal, LMMetrics.pageHorizontal)
                    .padding(.bottom, 24)
                }
            }
        }
        .scrollIndicators(.hidden)
        .background(LMColor.window)
    }
}
