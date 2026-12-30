import SwiftUI

extension Color {
    init(hex: UInt32, opacity: Double = 1) {
        let red = Double((hex >> 16) & 0xFF) / 255
        let green = Double((hex >> 8) & 0xFF) / 255
        let blue = Double(hex & 0xFF) / 255
        self.init(.sRGB, red: red, green: green, blue: blue, opacity: opacity)
    }
}

enum LMColor {
    static let bg0 = Color(hex: 0x08090D)
    static let window = Color(hex: 0x101218)
    static let surface1 = Color(hex: 0x14171F)
    static let surface2 = Color(hex: 0x1A1E28)
    static let surface3 = Color(hex: 0x222734)
    static let line = Color(hex: 0x242938)
    static let lineStrong = Color(hex: 0x343B4E)
    static let ink1 = Color(hex: 0xE9ECF4)
    static let ink2 = Color(hex: 0x9BA2B5)
    static let ink3 = Color(hex: 0x62697E)
    static let primary = Color(hex: 0x6E8BFF)
    static let primaryHover = Color(hex: 0x849CFF)
    static let primarySoft = Color(hex: 0x6E8BFF, opacity: 0.14)
    static let ai = Color(hex: 0xFFB224)
    static let aiSoft = Color(hex: 0xFFB224, opacity: 0.13)
    static let success = Color(hex: 0x3ECF8E)
    static let successSoft = Color(hex: 0x3ECF8E, opacity: 0.13)
    static let danger = Color(hex: 0xF6465D)
    static let dangerSoft = Color(hex: 0xF6465D, opacity: 0.13)
    static let warn = Color(hex: 0xF5A623)
    static let primaryForeground = Color(hex: 0x0B0C10)
}

enum LMMetrics {
    static let sheetRadius: CGFloat = 22
    static let pageHorizontal: CGFloat = 16
}

enum LMGradient {
    private static let coverPairs: [(UInt32, UInt32, UInt32)] = [
        (0x2A3766, 0x1C2545, 0x0F1324),
        (0x3A2A5E, 0x241B3C, 0x110F1F),
        (0x1E4A44, 0x16302F, 0x0D1A1B),
        (0x4A3322, 0x2C1F17, 0x14100D),
        (0x233A5C, 0x17263C, 0x0E1522),
        (0x3C2A4A, 0x241A2D, 0x120E17)
    ]

    private static let avatarPairs: [(UInt32, UInt32)] = [
        (0x3A4B8F, 0x1A2145),
        (0x2D5A58, 0x142C2C),
        (0x4A3A6B, 0x211A33),
        (0x5A3D3A, 0x2A1B1A),
        (0x31456E, 0x16203A)
    ]

    static func cover(_ index: Int) -> LinearGradient {
        let pair = coverPairs[((index % coverPairs.count) + coverPairs.count) % coverPairs.count]
        return LinearGradient(
            colors: [Color(hex: pair.0), Color(hex: pair.1), Color(hex: pair.2)],
            startPoint: .topLeading,
            endPoint: .bottomTrailing
        )
    }

    static func avatar(_ tone: Int) -> LinearGradient {
        let pair = avatarPairs[((tone % avatarPairs.count) + avatarPairs.count) % avatarPairs.count]
        return LinearGradient(
            colors: [Color(hex: pair.0), Color(hex: pair.1)],
            startPoint: .topLeading,
            endPoint: .bottomTrailing
        )
    }

    static func oral(_ accent: UInt32) -> LinearGradient {
        LinearGradient(
            colors: [Color(hex: accent, opacity: 0.2), Color(hex: 0x12151F)],
            startPoint: .topLeading,
            endPoint: .bottomTrailing
        )
    }
}

extension Font {
    static func lm(_ size: CGFloat, _ weight: Weight = .regular) -> Font {
        .system(size: size, weight: weight)
    }

    static func lmMono(_ size: CGFloat, _ weight: Weight = .regular) -> Font {
        .system(size: size, weight: weight, design: .monospaced)
    }
}
