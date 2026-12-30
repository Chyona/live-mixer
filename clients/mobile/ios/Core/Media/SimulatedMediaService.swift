import Foundation

/// The prototype's media operations are local simulations: no video is decoded
/// and no network request is made. These helpers keep those interactions out of
/// the feature views so real AVFoundation integration can replace them later.
enum SimulatedMediaService {
    static func saveToAlbum() -> String {
        "已保存到系统相册"
    }

    static func shareMessage(for target: String) -> String {
        target == "复制链接" ? "链接已复制" : "已分享到「\(target)」"
    }

    static func previewTalkVideo() -> String {
        "正在预览口播原片（原型模拟）"
    }

    static func previewVoice(_ name: String) -> String {
        "正在试听「\(name)」"
    }
}
