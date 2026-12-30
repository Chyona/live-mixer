import SwiftUI

@main
struct LiveMixApp: App {
    @StateObject private var store = AppStore()

    var body: some Scene {
        WindowGroup {
            AppShellView()
                .environmentObject(store)
        }
    }
}
