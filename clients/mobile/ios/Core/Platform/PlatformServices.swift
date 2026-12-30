import UIKit

enum PlatformActions {
    static func copyToClipboard(_ text: String) {
        UIPasteboard.general.string = text
    }

    static func lightImpact() {
        UIImpactFeedbackGenerator(style: .light).impactOccurred()
    }

    static func successNotification() {
        UINotificationFeedbackGenerator().notificationOccurred(.success)
    }
}
