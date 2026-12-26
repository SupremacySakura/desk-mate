import AppKit
import SwiftUI

enum OinkAppearanceMode: String, CaseIterable, Identifiable, Equatable {
    case system
    case light
    case dark

    var id: String { rawValue }

    var label: String {
        switch self {
        case .system: return "跟随系统"
        case .light: return "浅色"
        case .dark: return "深色"
        }
    }

    var preferredColorScheme: ColorScheme? {
        switch self {
        case .system: return nil
        case .light: return .light
        case .dark: return .dark
        }
    }

    var nsAppearanceName: NSAppearance.Name? {
        switch self {
        case .system: return nil
        case .light: return .aqua
        case .dark: return .darkAqua
        }
    }
}

enum OinkAccentPreset: String, CaseIterable, Identifiable, Equatable {
    case amber
    case pink
    case blue
    case teal
    case violet
    case orange
    case custom

    var id: String { rawValue }

    static var builtInPresets: [OinkAccentPreset] {
        [.amber, .pink, .blue, .teal, .violet, .orange]
    }

    var label: String {
        switch self {
        case .amber: return "琥珀黄"
        case .pink: return "珊瑚粉"
        case .blue: return "极光蓝"
        case .teal: return "鸿蒙青"
        case .violet: return "丁香紫"
        case .orange: return "活力橙"
        case .custom: return "自定义"
        }
    }

    var hexString: String {
        switch self {
        case .amber: return "#F5B82E"
        case .pink: return "#FF6B8E"
        case .blue: return "#2E7BFF"
        case .teal: return "#0D9488"
        case .violet: return "#8B5CF6"
        case .orange: return "#FF7A2F"
        case .custom: return "#F5B82E"
        }
    }

    var deepHexString: String {
        switch self {
        case .amber: return "#A66E06"
        case .pink: return "#D42E62"
        case .blue: return "#1D5FD1"
        case .teal: return "#0F766E"
        case .violet: return "#6D28D9"
        case .orange: return "#C2470A"
        case .custom: return "#A66E06"
        }
    }

    var softAlphaLight: Double {
        switch self {
        case .amber: return 0.22
        case .pink, .violet, .orange: return 0.18
        case .blue, .teal: return 0.16
        case .custom: return 0.18
        }
    }

    var softAlphaDark: Double {
        switch self {
        case .amber: return 0.22
        default: return 0.20
        }
    }
}

enum OinkHexColor {
    static func parse(_ raw: String) -> (r: Double, g: Double, b: Double)? {
        var cleaned = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        if cleaned.hasPrefix("#") {
            cleaned.removeFirst()
        }
        guard cleaned.count == 6 else { return nil }
        for ch in cleaned {
            guard ch.isHexDigit else { return nil }
        }
        guard let value = UInt32(cleaned, radix: 16) else { return nil }
        let r = Double((value >> 16) & 0xFF) / 255.0
        let g = Double((value >> 8) & 0xFF) / 255.0
        let b = Double(value & 0xFF) / 255.0
        return (r, g, b)
    }

    static func normalize(_ raw: String) -> String? {
        guard let rgb = parse(raw) else { return nil }
        return format(r: rgb.r, g: rgb.g, b: rgb.b)
    }

    static func format(r: Double, g: Double, b: Double) -> String {
        let ri = Int(max(0, min(255, (r * 255.0).rounded())))
        let gi = Int(max(0, min(255, (g * 255.0).rounded())))
        let bi = Int(max(0, min(255, (b * 255.0).rounded())))
        return String(format: "#%02X%02X%02X", ri, gi, bi)
    }

    static func relativeLuminance(r: Double, g: Double, b: Double) -> Double {
        func linear(_ c: Double) -> Double {
            c <= 0.03928 ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4)
        }
        return 0.2126 * linear(r) + 0.7152 * linear(g) + 0.0722 * linear(b)
    }

    static func prefersDarkForeground(hex: String) -> Bool {
        guard let rgb = parse(hex) else { return true }
        return relativeLuminance(r: rgb.r, g: rgb.g, b: rgb.b) > 0.44
    }

    static func darkened(r: Double, g: Double, b: Double, factor: Double = 0.72) -> (r: Double, g: Double, b: Double) {
        (max(0, min(1, r * factor)), max(0, min(1, g * factor)), max(0, min(1, b * factor)))
    }

    static func nsColor(hex: String, alpha: CGFloat = 1.0) -> NSColor {
        let rgb = parse(hex) ?? (0.961, 0.722, 0.180)
        return NSColor(srgbRed: rgb.r, green: rgb.g, blue: rgb.b, alpha: alpha)
    }

    static func color(hex: String, opacity: Double = 1.0) -> Color {
        let rgb = parse(hex) ?? (0.961, 0.722, 0.180)
        return Color(.sRGB, red: rgb.r, green: rgb.g, blue: rgb.b, opacity: opacity)
    }
}

enum OinkSettingsSection: String, CaseIterable, Identifiable, Equatable {
    case general = "通用"
    case appearance = "外观"
    case network = "连接"
    case layout = "布局"
    case display = "显示"
    case touch = "触控"
    case clipboard = "剪贴板"
    case audio = "音频"
    case diagnostics = "诊断"
    case system = "系统"

    var id: String { rawValue }

    var symbolName: String {
        switch self {
        case .general: return "gearshape"
        case .appearance: return "paintpalette"
        case .network: return "wifi"
        case .layout: return "rectangle.3.group"
        case .display: return "display"
        case .touch: return "hand.tap"
        case .clipboard: return "doc.on.clipboard"
        case .audio: return "speaker.wave.2"
        case .diagnostics: return "waveform.path.ecg"
        case .system: return "info.circle"
        }
    }

    var searchKeywords: String {
        switch self {
        case .general:
            return "通用 登录 启动 自动运行 服务 自启"
        case .appearance:
            return "外观 主题 主题色 浅色 深色 跟随系统 颜色 自定义 减弱动态 动效"
        case .network:
            return "连接 USB 插线 局域网 无线 有线优先 端口 19820 配对 二维码 本地网络 Bonjour RNDIS USB网络共享 feth 仅副屏直连 共享手机上网"
        case .layout:
            return "布局 虚拟屏 方位 左侧 右侧 顶部 底部 窗口归位 Snapback 排列"
        case .display:
            return "显示 画面 推流 帧率 不活跃 刷新率 10-bit HDR 编码 显示源"
        case .touch:
            return "触控 输入 模式 三指 四指 手势 调度中心 指针 速度 增益"
        case .clipboard:
            return "剪贴板 同步 纯文本 双向 64KB"
        case .audio:
            return "音频 扬声器 输出 静音 麦克风 虚拟麦克风 默认麦克风 自动切换 Vibe 插件"
        case .diagnostics:
            return "诊断 稳定性 性能窗 监测 延迟 帧率 丢包 复制 日志"
        case .system:
            return "系统 权限 录屏 辅助功能 本地网络 更新 版本 检查更新"
        }
    }

    func matches(_ query: String) -> Bool {
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return true }
        let lowered = trimmed.lowercased()
        return rawValue.lowercased().contains(lowered) || searchKeywords.lowercased().contains(lowered)
    }

    static func filtered(by query: String) -> [OinkSettingsSection] {
        allCases.filter { $0.matches(query) }
    }
}

final class OinkThemeStore: ObservableObject {
    static let shared = OinkThemeStore()

    static let appearanceModeKey = "oink.appearanceMode"
    static let accentPresetKey = "oink.accentPreset"
    static let customAccentHexKey = "oink.customAccentHex"
    static let reduceMotionKey = "oink.reduceMotion"
    static let sidebarCollapsedKey = "oink.sidebarCollapsed"

    private let defaults: UserDefaults

    @Published var appearanceMode: OinkAppearanceMode {
        didSet {
            defaults.set(appearanceMode.rawValue, forKey: Self.appearanceModeKey)
            applyAppAppearance()
        }
    }

    @Published var accentPreset: OinkAccentPreset {
        didSet {
            defaults.set(accentPreset.rawValue, forKey: Self.accentPresetKey)
        }
    }

    @Published var customAccentHex: String {
        didSet {
            defaults.set(customAccentHex, forKey: Self.customAccentHexKey)
        }
    }

    @Published var reduceMotion: Bool {
        didSet {
            defaults.set(reduceMotion, forKey: Self.reduceMotionKey)
        }
    }

    @Published var sidebarCollapsed: Bool {
        didSet {
            defaults.set(sidebarCollapsed, forKey: Self.sidebarCollapsedKey)
        }
    }

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        if let rawAppearance = defaults.string(forKey: Self.appearanceModeKey),
           let parsedAppearance = OinkAppearanceMode(rawValue: rawAppearance) {
            self.appearanceMode = parsedAppearance
        } else {
            self.appearanceMode = .system
        }

        if let rawPreset = defaults.string(forKey: Self.accentPresetKey),
           let parsedPreset = OinkAccentPreset(rawValue: rawPreset) {
            self.accentPreset = parsedPreset
        } else {
            self.accentPreset = .amber
        }

        if let savedHex = defaults.string(forKey: Self.customAccentHexKey),
           let normalized = OinkHexColor.normalize(savedHex) {
            self.customAccentHex = normalized
        } else {
            self.customAccentHex = OinkAccentPreset.amber.hexString
        }

        self.reduceMotion = defaults.bool(forKey: Self.reduceMotionKey)
        self.sidebarCollapsed = defaults.bool(forKey: Self.sidebarCollapsedKey)
    }

    var activeAccentHex: String {
        if accentPreset == .custom {
            return OinkHexColor.normalize(customAccentHex) ?? OinkAccentPreset.amber.hexString
        }
        return accentPreset.hexString
    }

    var activeAccentRGB: (r: Double, g: Double, b: Double) {
        OinkHexColor.parse(activeAccentHex) ?? (0.961, 0.722, 0.180)
    }

    var activeAccentDeepRGB: (r: Double, g: Double, b: Double) {
        if accentPreset == .custom {
            let rgb = activeAccentRGB
            return OinkHexColor.darkened(r: rgb.r, g: rgb.g, b: rgb.b, factor: 0.72)
        }
        return OinkHexColor.parse(accentPreset.deepHexString) ?? (0.651, 0.431, 0.024)
    }

    var accentColor: Color {
        let rgb = activeAccentRGB
        return Color(.sRGB, red: rgb.r, green: rgb.g, blue: rgb.b, opacity: 1.0)
    }

    var accentPressedColor: Color {
        let rgb = activeAccentRGB
        let dark = OinkHexColor.darkened(r: rgb.r, g: rgb.g, b: rgb.b, factor: 0.86)
        return Color(.sRGB, red: dark.r, green: dark.g, blue: dark.b, opacity: 1.0)
    }

    var accentDeepColor: Color {
        let lightRGB = activeAccentDeepRGB
        let darkRGB = activeAccentRGB
        return Color(nsColor: NSColor(name: nil) { appearance in
            let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            let c = isDark ? darkRGB : lightRGB
            return NSColor(srgbRed: c.r, green: c.g, blue: c.b, alpha: 1.0)
        })
    }

    var accentSoftColor: Color {
        let rgb = activeAccentRGB
        let lightAlpha = accentPreset.softAlphaLight
        let darkAlpha = accentPreset.softAlphaDark
        return Color(nsColor: NSColor(name: nil) { appearance in
            let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            return NSColor(srgbRed: rgb.r, green: rgb.g, blue: rgb.b, alpha: isDark ? darkAlpha : lightAlpha)
        })
    }

    var accentBorderColor: Color {
        let rgb = activeAccentRGB
        return Color(nsColor: NSColor(name: nil) { appearance in
            let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            return NSColor(srgbRed: rgb.r, green: rgb.g, blue: rgb.b, alpha: isDark ? 0.42 : 0.36)
        })
    }

    var onAccentColor: Color {
        OinkHexColor.prefersDarkForeground(hex: activeAccentHex)
            ? Color(.sRGB, red: 0.106, green: 0.110, blue: 0.133, opacity: 1.0) // #1B1C22
            : Color.white
    }

    @discardableResult
    func setCustomAccentHex(_ raw: String) -> Bool {
        guard let normalized = OinkHexColor.normalize(raw) else { return false }
        customAccentHex = normalized
        accentPreset = .custom
        return true
    }

    func setCustomAccentColor(_ color: Color) {
        let ns = NSColor(color).usingColorSpace(.sRGB) ?? NSColor(color)
        let hex = OinkHexColor.format(
            r: Double(ns.redComponent),
            g: Double(ns.greenComponent),
            b: Double(ns.blueComponent)
        )
        customAccentHex = hex
        accentPreset = .custom
    }

    func applyAppAppearance() {
        guard let app = NSApp else { return }
        if let name = appearanceMode.nsAppearanceName {
            app.appearance = NSAppearance(named: name)
        } else {
            app.appearance = nil
        }
    }
}
