import SwiftUI

enum LMIcon: String {
    case home
    case works
    case tasks
    case user
    case chevronLeft
    case chevronRight
    case plus
    case minus
    case close
    case play
    case pause
    case copy
    case check
    case sparkle
    case upload
    case image
    case mic
    case face
    case scissors
    case clock
    case alert
    case music
    case volume
    case download
    case share
    case folder
    case bell
    case search
    case trash
    case settings
    case cloud
    case refresh
    case more
    case captions
    case lock
    case film
    case bolt
    case monitor
    case link
    case video

    var systemName: String {
        switch self {
        case .home: return "house"
        case .works: return "play.rectangle"
        case .tasks: return "list.bullet"
        case .user: return "person"
        case .chevronLeft: return "chevron.left"
        case .chevronRight: return "chevron.right"
        case .plus: return "plus"
        case .minus: return "minus"
        case .close: return "xmark"
        case .play: return "play.fill"
        case .pause: return "pause.fill"
        case .copy: return "doc.on.doc"
        case .check: return "checkmark"
        case .sparkle: return "sparkles"
        case .upload: return "arrow.up"
        case .image: return "photo"
        case .mic: return "mic"
        case .face: return "face.smiling"
        case .scissors: return "scissors"
        case .clock: return "clock"
        case .alert: return "exclamationmark.triangle"
        case .music: return "music.note"
        case .volume: return "speaker.wave.2"
        case .download: return "arrow.down.to.line"
        case .share: return "square.and.arrow.up"
        case .folder: return "folder"
        case .bell: return "bell"
        case .search: return "magnifyingglass"
        case .trash: return "trash"
        case .settings: return "gearshape"
        case .cloud: return "cloud"
        case .refresh: return "arrow.clockwise"
        case .more: return "ellipsis"
        case .captions: return "captions.bubble"
        case .lock: return "lock"
        case .film: return "film"
        case .bolt: return "bolt.fill"
        case .monitor: return "display"
        case .link: return "link"
        case .video: return "video"
        }
    }
}

struct LMIconView: View {
    let name: LMIcon
    var size: CGFloat = 20
    var weight: Font.Weight = .medium
    var color: Color = LMColor.ink2

    var body: some View {
        Image(systemName: name.systemName)
            .font(.system(size: size, weight: weight))
            .foregroundStyle(color)
            .frame(width: size + 2, height: size + 2)
            .accessibilityHidden(true)
    }
}
