import SwiftUI

// MARK: - Buttons

enum LMButtonVariant {
    case primary
    case ai
    case secondary
    case ghost
    case danger
    case dangerSolid
}

enum LMButtonSize {
    case lg
    case md
    case sm

    var height: CGFloat {
        switch self {
        case .lg: return 48
        case .md: return 40
        case .sm: return 32
        }
    }

    var horizontalPadding: CGFloat {
        switch self {
        case .lg: return 16
        case .md: return 14
        case .sm: return 12
        }
    }

    var radius: CGFloat {
        switch self {
        case .lg: return 12
        case .md: return 11
        case .sm: return 9
        }
    }

    var fontSize: CGFloat {
        switch self {
        case .lg: return 15
        case .md: return 14
        case .sm: return 13
        }
    }

    var iconSize: CGFloat {
        switch self {
        case .lg: return 16
        case .md: return 15
        case .sm: return 13
        }
    }
}

struct LMButton: View {
    let title: String
    var variant: LMButtonVariant = .primary
    var size: LMButtonSize = .lg
    var icon: LMIcon?
    var fullWidth: Bool = false
    var isDisabled: Bool = false
    var isLoading: Bool = false
    let action: () -> Void

    private var backgroundColor: Color {
        switch variant {
        case .primary: return LMColor.primary
        case .ai: return LMColor.ai
        case .secondary: return LMColor.surface2
        case .ghost: return .clear
        case .danger: return LMColor.dangerSoft
        case .dangerSolid: return LMColor.danger
        }
    }

    private var foregroundColor: Color {
        switch variant {
        case .primary: return LMColor.primaryForeground
        case .ai: return Color(hex: 0x1A1204)
        case .secondary, .ghost: return LMColor.ink1
        case .danger: return LMColor.danger
        case .dangerSolid: return .white
        }
    }

    private var borderColor: Color {
        switch variant {
        case .secondary: return LMColor.lineStrong
        case .danger: return LMColor.danger.opacity(0.35)
        default: return .clear
        }
    }

    var body: some View {
        Button(action: action) {
            HStack(spacing: 6) {
                if isLoading {
                    ProgressView()
                        .progressViewStyle(.circular)
                        .tint(foregroundColor)
                        .scaleEffect(0.7)
                        .frame(width: 16, height: 16)
                } else if let icon {
                    LMIconView(name: icon, size: size.iconSize, weight: .semibold, color: foregroundColor)
                }
                Text(title)
                    .font(.lm(size.fontSize, .semibold))
                    .lineLimit(1)
            }
            .foregroundStyle(foregroundColor)
            .padding(.horizontal, size.horizontalPadding)
            .frame(height: size.height)
            .frame(maxWidth: fullWidth ? .infinity : nil)
            .background(backgroundColor, in: RoundedRectangle(cornerRadius: size.radius, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: size.radius, style: .continuous)
                    .stroke(borderColor, lineWidth: 1)
            )
            .contentShape(RoundedRectangle(cornerRadius: size.radius, style: .continuous))
        }
        .buttonStyle(.plain)
        .disabled(isDisabled)
        .opacity(isDisabled ? 0.45 : 1)
    }
}

struct LMIconButton: View {
    let icon: LMIcon
    let label: String
    var iconSize: CGFloat = 20
    var color: Color = LMColor.ink2
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            LMIconView(name: icon, size: iconSize, color: color)
                .frame(width: 44, height: 44)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label)
    }
}

// MARK: - Chips & cards

enum LMChipTone {
    case primary
    case ai
    case success
    case danger
    case neutral

    var background: Color {
        switch self {
        case .primary: return LMColor.primarySoft
        case .ai: return LMColor.aiSoft
        case .success: return LMColor.successSoft
        case .danger: return LMColor.dangerSoft
        case .neutral: return LMColor.surface2
        }
    }

    var foreground: Color {
        switch self {
        case .primary: return LMColor.primary
        case .ai: return LMColor.ai
        case .success: return LMColor.success
        case .danger: return LMColor.danger
        case .neutral: return LMColor.ink2
        }
    }
}

struct LMChip: View {
    let text: String
    var tone: LMChipTone = .neutral
    var foregroundOverride: Color? = nil
    var backgroundOverride: Color? = nil

    init(_ text: String, tone: LMChipTone = .neutral) {
        self.text = text
        self.tone = tone
    }

    init(_ text: String, foreground: Color, background: Color) {
        self.text = text
        self.tone = .neutral
        self.foregroundOverride = foreground
        self.backgroundOverride = background
    }

    var body: some View {
        Text(text)
            .font(.lm(11, .medium))
            .lineLimit(1)
            .foregroundStyle(foregroundOverride ?? tone.foreground)
            .padding(.horizontal, 8)
            .padding(.vertical, 2)
            .background(backgroundOverride ?? tone.background, in: Capsule())
            .fixedSize(horizontal: true, vertical: false)
    }
}

struct LMCard<Content: View>: View {
    var padding: CGFloat = 16
    let content: Content

    init(padding: CGFloat = 16, @ViewBuilder content: () -> Content) {
        self.padding = padding
        self.content = content()
    }

    var body: some View {
        content
            .padding(padding)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(LMColor.surface1, in: RoundedRectangle(cornerRadius: 16, style: .continuous))
            .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: 16, style: .continuous)
                    .stroke(LMColor.line, lineWidth: 1)
            )
    }
}

struct LMDivider: View {
    var body: some View {
        Rectangle()
            .fill(LMColor.line)
            .frame(height: 1)
    }
}

// MARK: - Page chrome

struct LMSectionHeader<Accessory: View>: View {
    let title: String
    let accessory: Accessory

    init(_ title: String, @ViewBuilder accessory: () -> Accessory) {
        self.title = title
        self.accessory = accessory()
    }

    var body: some View {
        HStack(alignment: .center, spacing: 12) {
            Text(title)
                .font(.lm(15, .semibold))
                .foregroundStyle(LMColor.ink1)
            Spacer(minLength: 0)
            accessory
        }
        .padding(.bottom, 10)
    }
}

extension LMSectionHeader where Accessory == EmptyView {
    init(_ title: String) {
        self.init(title) { EmptyView() }
    }
}

struct LMPageTitle<Right: View>: View {
    let eyebrow: String?
    let title: String
    let right: Right

    init(eyebrow: String? = nil, title: String, @ViewBuilder right: () -> Right) {
        self.eyebrow = eyebrow
        self.title = title
        self.right = right()
    }

    var body: some View {
        HStack(alignment: .bottom, spacing: 12) {
            VStack(alignment: .leading, spacing: 4) {
                if let eyebrow {
                    Text(eyebrow)
                        .font(.lm(13))
                        .foregroundStyle(LMColor.ink3)
                }
                Text(title)
                    .font(.lm(26, .bold))
                    .foregroundStyle(LMColor.ink1)
            }
            Spacer(minLength: 0)
            right
        }
        .padding(.horizontal, LMMetrics.pageHorizontal)
        .padding(.top, 4)
        .padding(.bottom, 12)
    }
}

extension LMPageTitle where Right == EmptyView {
    init(eyebrow: String? = nil, title: String) {
        self.init(eyebrow: eyebrow, title: title) { EmptyView() }
    }
}

struct LMNavBar<Trailing: View>: View {
    let title: String
    let onBack: (() -> Void)?
    let trailing: Trailing

    init(title: String, onBack: (() -> Void)? = nil, @ViewBuilder trailing: () -> Trailing) {
        self.title = title
        self.onBack = onBack
        self.trailing = trailing()
    }

    var body: some View {
        ZStack {
            HStack {
                if let onBack {
                    Button(action: onBack) {
                        LMIconView(name: .chevronLeft, size: 24, weight: .medium, color: LMColor.ink1)
                            .frame(width: 44, height: 44)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel("返回")
                } else {
                    Color.clear.frame(width: 44, height: 44)
                }
                Spacer(minLength: 0)
                trailing
                    .padding(.trailing, 4)
            }
            Text(title)
                .font(.lm(17, .semibold))
                .foregroundStyle(LMColor.ink1)
                .lineLimit(1)
                .padding(.horizontal, 56)
        }
        .frame(height: 48)
        .padding(.horizontal, 4)
    }
}

extension LMNavBar where Trailing == EmptyView {
    init(title: String, onBack: (() -> Void)? = nil) {
        self.init(title: title, onBack: onBack) { EmptyView() }
    }
}

// MARK: - Selection & toggles

struct LMSegmentOption<Value: Hashable> {
    let label: String
    let value: Value
}

struct LMSegmented<Value: Hashable>: View {
    let options: [LMSegmentOption<Value>]
    @Binding var selection: Value

    var body: some View {
        HStack(spacing: 0) {
            ForEach(options.indices, id: \.self) { index in
                let option = options[index]
                let active = option.value == selection
                Button {
                    selection = option.value
                } label: {
                    Text(option.label)
                        .font(.lm(13, .medium))
                        .lineLimit(1)
                        .foregroundStyle(active ? LMColor.ink1 : LMColor.ink3)
                        .frame(maxWidth: .infinity)
                        .frame(height: 36)
                        .background(
                            active ? LMColor.surface3 : Color.clear,
                            in: RoundedRectangle(cornerRadius: 9, style: .continuous)
                        )
                }
                .buttonStyle(.plain)
            }
        }
        .padding(4)
        .background(LMColor.surface2, in: RoundedRectangle(cornerRadius: 12, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .stroke(LMColor.line, lineWidth: 1)
        )
        .animation(.easeOut(duration: 0.15), value: selection)
    }
}

struct LMFilterChip: View {
    let title: String
    let isActive: Bool
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Text(title)
                .font(.lm(13, .medium))
                .lineLimit(1)
                .foregroundStyle(isActive ? LMColor.primary : LMColor.ink3)
                .padding(.horizontal, 12)
                .frame(height: 32)
                .background(
                    isActive ? LMColor.primarySoft : LMColor.surface1,
                    in: Capsule()
                )
                .overlay(
                    Capsule().stroke(isActive ? LMColor.primary.opacity(0.4) : LMColor.line, lineWidth: 1)
                )
        }
        .buttonStyle(.plain)
    }
}

struct LMSwitch: View {
    let isOn: Bool

    var body: some View {
        ZStack(alignment: .leading) {
            Capsule()
                .fill(isOn ? LMColor.primary : LMColor.surface3)
                .frame(width: 46, height: 28)
            Circle()
                .fill(.white)
                .frame(width: 22, height: 22)
                .shadow(color: .black.opacity(0.25), radius: 2, y: 1)
                .offset(x: isOn ? 21 : 3, y: 3)
        }
        .frame(width: 46, height: 28)
        .animation(.easeOut(duration: 0.15), value: isOn)
    }
}

struct LMSwitchRow<Content: View>: View {
    let title: String
    let desc: String?
    let isOn: Bool
    let onChange: (Bool) -> Void
    let showsContent: Bool
    let content: Content

    init(
        title: String,
        desc: String? = nil,
        isOn: Bool,
        showsContent: Bool = true,
        onChange: @escaping (Bool) -> Void,
        @ViewBuilder content: () -> Content
    ) {
        self.title = title
        self.desc = desc
        self.isOn = isOn
        self.onChange = onChange
        self.showsContent = showsContent
        self.content = content()
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Button {
                onChange(!isOn)
            } label: {
                HStack(spacing: 12) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(title)
                            .font(.lm(15, .medium))
                            .foregroundStyle(LMColor.ink1)
                        if let desc {
                            Text(desc)
                                .font(.lm(12.5))
                                .foregroundStyle(LMColor.ink3)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }
                    Spacer(minLength: 0)
                    LMSwitch(isOn: isOn)
                }
                .padding(.vertical, 8)
                .frame(minHeight: 56)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityAddTraits(.isButton)

            if showsContent {
                content
                    .padding(.bottom, 8)
            }
        }
    }
}

extension LMSwitchRow where Content == EmptyView {
    init(
        title: String,
        desc: String? = nil,
        isOn: Bool,
        onChange: @escaping (Bool) -> Void
    ) {
        self.init(title: title, desc: desc, isOn: isOn, showsContent: false, onChange: onChange) {
            EmptyView()
        }
    }
}

// MARK: - Inputs

struct LMInputField: View {
    let placeholder: String
    @Binding var text: String
    var secure: Bool = false
    var monospace: Bool = false
    var hasError: Bool = false
    var onSubmit: (() -> Void)?

    @FocusState private var focused: Bool

    var body: some View {
        Group {
            if secure {
                SecureField(placeholder, text: $text)
            } else {
                TextField(placeholder, text: $text)
            }
        }
        .font(monospace ? .lmMono(14) : .lm(14))
        .foregroundStyle(LMColor.ink1)
        .textInputAutocapitalization(.never)
        .autocorrectionDisabled()
        .submitLabel(.done)
        .onSubmit { onSubmit?() }
        .focused($focused)
        .padding(.horizontal, 14)
        .frame(height: 48)
        .background(LMColor.surface2, in: RoundedRectangle(cornerRadius: 12, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .stroke(hasError ? LMColor.danger : (focused ? LMColor.primary : LMColor.line), lineWidth: 1)
        )
    }
}

struct LMTextArea: View {
    let placeholder: String
    @Binding var text: String
    var height: CGFloat = 76
    var fontSize: CGFloat = 14

    @FocusState private var focused: Bool

    var body: some View {
        ZStack(alignment: .topLeading) {
            TextEditor(text: $text)
                .font(.lm(fontSize))
                .foregroundStyle(LMColor.ink1)
                .scrollContentBackground(.hidden)
                .scrollDisabled(true)
                .padding(.horizontal, 11)
                .padding(.vertical, 5)
                .focused($focused)
                .frame(height: height)
            if text.isEmpty {
                Text(placeholder)
                    .font(.lm(fontSize))
                    .foregroundStyle(LMColor.ink3)
                    .lineSpacing(3)
                    .padding(.top, 10)
                    .padding(.leading, 16)
                    .padding(.trailing, 14)
                    .allowsHitTesting(false)
            }
        }
        .background(LMColor.surface2, in: RoundedRectangle(cornerRadius: 12, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .stroke(focused ? LMColor.primary : LMColor.line, lineWidth: 1)
        )
    }
}

// MARK: - Progress

enum LMProgressTone {
    case primary
    case ai
    case success
    case danger

    var color: Color {
        switch self {
        case .primary: return LMColor.primary
        case .ai: return LMColor.ai
        case .success: return LMColor.success
        case .danger: return LMColor.danger
        }
    }
}

struct LMProgressBar: View {
    let value: Double
    var tone: LMProgressTone = .primary
    var height: CGFloat = 6

    var body: some View {
        GeometryReader { proxy in
            ZStack(alignment: .leading) {
                Capsule().fill(LMColor.surface3)
                Capsule()
                    .fill(tone.color)
                    .frame(width: proxy.size.width * min(1, max(0, value / 100)))
            }
        }
        .frame(height: height)
        .animation(.easeOut(duration: 0.2), value: value)
    }
}

// MARK: - Empty state

struct LMEmptyState: View {
    let icon: LMIcon
    let title: String
    let desc: String?
    let actionTitle: String?
    let action: (() -> Void)?

    init(
        icon: LMIcon,
        title: String,
        desc: String? = nil,
        actionTitle: String? = nil,
        action: (() -> Void)? = nil
    ) {
        self.icon = icon
        self.title = title
        self.desc = desc
        self.actionTitle = actionTitle
        self.action = action
    }

    var body: some View {
        VStack(spacing: 0) {
            LMIconView(name: icon, size: 26, color: LMColor.ink3)
                .frame(width: 56, height: 56)
                .background(LMColor.surface2, in: Circle())
                .padding(.bottom, 12)
            Text(title)
                .font(.lm(15, .semibold))
                .foregroundStyle(LMColor.ink1)
            if let desc {
                Text(desc)
                    .font(.lm(13))
                    .foregroundStyle(LMColor.ink3)
                    .multilineTextAlignment(.center)
                    .padding(.top, 4)
            }
            if let actionTitle, let action {
                LMButton(title: actionTitle, size: .md, action: action)
                    .padding(.top, 16)
            }
        }
        .padding(.horizontal, 24)
        .padding(.vertical, 40)
        .frame(maxWidth: .infinity)
    }
}

// MARK: - Task timeline

struct LMStageList: View {
    let task: CreationTask

    private var isQueued: Bool { task.status == .queued }

    var body: some View {
        let currentIndex = TaskRules.displayStageIndex(task)
        VStack(alignment: .leading, spacing: 0) {
            ForEach(Array(task.stages.enumerated()), id: \.element.id) { index, stage in
                let isDone = task.status == .done || index < currentIndex
                let isFailed = task.status == .failed && index == currentIndex
                let isRunning = task.status == .running && index == currentIndex
                let isCurrent = isFailed || isRunning
                let isLast = index == task.stages.count - 1

                HStack(alignment: .top, spacing: 12) {
                    stageCircle(index: index, isDone: isDone, isRunning: isRunning, isFailed: isFailed)
                    VStack(alignment: .leading, spacing: 8) {
                        HStack(spacing: 8) {
                            Text(stage.label)
                                .font(.lm(15, .medium))
                                .foregroundStyle(
                                    isCurrent ? LMColor.ink1 : (isDone ? LMColor.ink2 : LMColor.ink3)
                                )
                            Spacer(minLength: 0)
                            Text(statusText(isDone: isDone, isFailed: isFailed, isRunning: isRunning))
                                .font(.lmMono(12))
                                .foregroundStyle(LMColor.ink3)
                        }
                        .frame(height: 24)

                        if isCurrent && !stage.logs.isEmpty {
                            VStack(alignment: .leading, spacing: 6) {
                                ForEach(stage.logs, id: \.self) { line in
                                    HStack(alignment: .top, spacing: 8) {
                                        Circle()
                                            .fill(LMColor.primary.opacity(0.7))
                                            .frame(width: 4, height: 4)
                                            .padding(.top, 7)
                                        Text(line)
                                            .font(.lm(12))
                                            .foregroundStyle(LMColor.ink3)
                                            .fixedSize(horizontal: false, vertical: true)
                                    }
                                }
                                if isFailed, let reason = task.failReason {
                                    Text(reason)
                                        .font(.lm(12))
                                        .foregroundStyle(LMColor.danger)
                                        .fixedSize(horizontal: false, vertical: true)
                                        .padding(.top, 4)
                                }
                            }
                            .padding(.horizontal, 12)
                            .padding(.vertical, 10)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .background(
                                LMColor.surface2.opacity(0.7),
                                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                            )
                        }
                    }
                    .padding(.bottom, isLast ? 4 : 20)
                }
                .background(alignment: .topLeading) {
                    GeometryReader { proxy in
                        if !isLast {
                            Rectangle()
                                .fill(isDone ? LMColor.success.opacity(0.4) : LMColor.line)
                                .frame(width: 1, height: max(0, proxy.size.height - 32))
                                .offset(x: 11.5, y: 28)
                        }
                    }
                }
            }
        }
    }

    @ViewBuilder
    private func stageCircle(index: Int, isDone: Bool, isRunning: Bool, isFailed: Bool) -> some View {
        if isDone {
            LMIconView(name: .check, size: 13, weight: .bold, color: LMColor.success)
                .frame(width: 24, height: 24)
                .background(LMColor.successSoft, in: Circle())
        } else if isFailed {
            LMIconView(name: .alert, size: 12, weight: .semibold, color: LMColor.danger)
                .frame(width: 24, height: 24)
                .background(LMColor.dangerSoft, in: Circle())
        } else if isRunning {
            ZStack {
                Circle().stroke(LMColor.primary, lineWidth: 2)
                Circle().fill(LMColor.primary).frame(width: 8, height: 8)
            }
            .frame(width: 24, height: 24)
        } else {
            Text("\(index + 1)")
                .font(.lm(12, .semibold))
                .foregroundStyle(LMColor.ink3)
                .frame(width: 24, height: 24)
                .overlay(Circle().stroke(LMColor.lineStrong, lineWidth: 1))
        }
    }

    private func statusText(isDone: Bool, isFailed: Bool, isRunning: Bool) -> String {
        if isDone { return "已完成" }
        if isFailed { return "失败" }
        if isRunning { return "\(Int(task.progress.rounded()))%" }
        if isQueued { return "排队中" }
        return "未开始"
    }
}

// MARK: - Sheets

struct LMConfirmSheet: View {
    let title: String
    let descriptionText: String
    var confirmLabel: String = "确认"
    var danger: Bool = false
    let onConfirm: () -> Void
    let onClose: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title)
                .font(.lm(17, .semibold))
                .foregroundStyle(LMColor.ink1)
            Text(descriptionText)
                .font(.lm(14))
                .foregroundStyle(LMColor.ink2)
                .lineSpacing(4)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.top, 12)
            Spacer(minLength: 20)
            HStack(spacing: 12) {
                LMButton(title: "取消", variant: .secondary, fullWidth: true, action: onClose)
                LMButton(
                    title: confirmLabel,
                    variant: danger ? .dangerSolid : .primary,
                    fullWidth: true
                ) {
                    onConfirm()
                    onClose()
                }
            }
        }
        .padding(.horizontal, 20)
        .padding(.top, 22)
        .padding(.bottom, 16)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(LMColor.surface1)
    }
}

struct LMSheetHeader: View {
    let title: String
    let onClose: (() -> Void)?

    var body: some View {
        HStack(spacing: 8) {
            Text(title)
                .font(.lm(17, .semibold))
                .foregroundStyle(LMColor.ink1)
            Spacer(minLength: 0)
            if let onClose {
                Button(action: onClose) {
                    LMIconView(name: .close, size: 20, color: LMColor.ink3)
                        .frame(width: 44, height: 44)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("关闭")
            }
        }
        .padding(.leading, 20)
        .padding(.trailing, 8)
        .padding(.top, 14)
        .padding(.bottom, 2)
    }
}

struct LMSheetScaffold<Content: View>: View {
    @EnvironmentObject private var store: AppStore
    let title: String
    let onClose: () -> Void
    let content: Content

    init(title: String, onClose: @escaping () -> Void, @ViewBuilder content: () -> Content) {
        self.title = title
        self.onClose = onClose
        self.content = content()
    }

    var body: some View {
        ZStack(alignment: .bottom) {
            VStack(spacing: 0) {
                LMSheetHeader(title: title, onClose: onClose)
                ScrollView {
                    content
                        .padding(.horizontal, 20)
                        .padding(.top, 4)
                        .padding(.bottom, 20)
                }
                .scrollIndicators(.hidden)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .background(LMColor.surface1)

            if let toast = store.toast {
                LMToastBanner(toast: toast, onAction: store.performToastAction)
                    .padding(.bottom, 16)
                    .transition(.opacity.combined(with: .move(edge: .bottom)))
                    .zIndex(10)
            }
        }
        .animation(.easeOut(duration: 0.18), value: store.toast)
    }
}

struct LMSheetFooterScaffold<Content: View, Footer: View>: View {
    @EnvironmentObject private var store: AppStore
    let title: String
    let onClose: () -> Void
    let content: Content
    let footer: Footer

    init(
        title: String,
        onClose: @escaping () -> Void,
        @ViewBuilder content: () -> Content,
        @ViewBuilder footer: () -> Footer
    ) {
        self.title = title
        self.onClose = onClose
        self.content = content()
        self.footer = footer()
    }

    var body: some View {
        ZStack(alignment: .bottom) {
            VStack(spacing: 0) {
                LMSheetHeader(title: title, onClose: onClose)
                ScrollView {
                    content
                        .padding(.horizontal, 20)
                        .padding(.top, 4)
                        .padding(.bottom, 20)
                }
                .scrollIndicators(.hidden)
                LMDivider()
                footer
                    .padding(.horizontal, 20)
                    .padding(.top, 12)
                    .padding(.bottom, 12)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .background(LMColor.surface1)

            if let toast = store.toast {
                LMToastBanner(toast: toast, onAction: store.performToastAction)
                    .padding(.bottom, 78)
                    .transition(.opacity.combined(with: .move(edge: .bottom)))
                    .zIndex(10)
            }
        }
        .animation(.easeOut(duration: 0.18), value: store.toast)
    }
}

// MARK: - Toast

struct LMToastBanner: View {
    let toast: ToastItem
    let onAction: () -> Void

    var body: some View {
        HStack(spacing: 12) {
            Text(toast.message)
                .font(.lm(13))
                .foregroundStyle(LMColor.ink1)
                .lineLimit(2)
                .fixedSize(horizontal: false, vertical: true)
            if let actionLabel = toast.actionLabel {
                Button(action: onAction) {
                    Text(actionLabel)
                        .font(.lm(13, .semibold))
                        .foregroundStyle(LMColor.primary)
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 12)
        .background(LMColor.surface2.opacity(0.96), in: RoundedRectangle(cornerRadius: 14, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 14, style: .continuous)
                .stroke(LMColor.lineStrong, lineWidth: 1)
        )
        .shadow(color: .black.opacity(0.45), radius: 13, y: 8)
        .padding(.horizontal, 16)
    }
}
