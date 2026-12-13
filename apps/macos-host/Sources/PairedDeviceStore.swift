import Foundation

enum ClientPlatformKind: String, Codable, Equatable {
    case unknown
    case harmonyos
    case android
    case macos
    case windows

    init(rawPlatform: String?) {
        switch rawPlatform?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() {
        case "harmonyos":
            self = .harmonyos
        case "android":
            self = .android
        case "macos":
            self = .macos
        case "windows":
            self = .windows
        default:
            self = .unknown
        }
    }

    var displayLabel: String {
        switch self {
        case .harmonyos: return "HarmonyOS"
        case .android: return "Android"
        case .macos: return "macOS"
        case .windows: return "Windows"
        case .unknown: return "USB 设备"
        }
    }

    /// Fallback platform hint used ONLY when handshake has not yet reported a known ClientPlatform
    /// (e.g. client app built prior to ClientPlatform handshake support or pre-handshake USB scan).
    static func fallback(manufacturer: String, deviceName: String) -> ClientPlatformKind {
        let combined = "\(manufacturer) \(deviceName)".lowercased()
        let harmonyKeywords = ["huawei", "harmony", "matepad", "mate ", "pura", "nova", "mrdi", "hdc"]
        if harmonyKeywords.contains(where: { combined.contains($0) }) {
            return .harmonyos
        }
        let trimmedMfr = manufacturer.trimmingCharacters(in: .whitespacesAndNewlines)
        let trimmedName = deviceName.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmedMfr.isEmpty || (!trimmedName.isEmpty && !trimmedName.hasPrefix("DeskMate")) {
            return .android
        }
        return .unknown
    }
}

struct SavedDisplayPlacement: Codable, Equatable {
    /// Stable anchor identifier: "primary" for the main display, or
    /// "cg:<vendor>:<model>:<serial>" / "cg:id:<displayID>" for secondary physical displays.
    var anchorKey: String
    var offsetX: Double
    var offsetY: Double
    var anchorWidth: Double
    var anchorHeight: Double
    var targetWidth: Double
    var targetHeight: Double
    var cardinalFallback: DisplayPosition
}

struct PairedDevice: Identifiable, Codable, Equatable {
    let id: String
    var defaultName: String
    var customName: String?
    var serial: String
    var manufacturer: String
    var allowed: Bool
    var lastConnectedAt: Date
    var firstPairedAt: Date
    var lastResolution: String?
    var preferredPosition: DisplayPosition? = nil
    var preferredPlacement: SavedDisplayPlacement? = nil
    var preferredScalePreset: DisplayScalePreset? = nil
    var mirrorSourceDisplayID: UInt32? = nil
    var manualConnectOnly: Bool? = nil
    var platform: ClientPlatformKind? = nil

    var displayName: String {
        let trimmed = customName?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return trimmed.isEmpty ? defaultName : trimmed
    }

    var resolvedPlatform: ClientPlatformKind {
        if let platform, platform != .unknown {
            return platform
        }
        return ClientPlatformKind.fallback(manufacturer: manufacturer, deviceName: defaultName)
    }
}

struct ScannedUsbDevice: Decodable, Equatable {
    let id: String
    let name: String
    let manufacturer: String
    let serial: String
    let inAccessoryMode: Bool
}

final class PairedDeviceStore {
    private let defaults: UserDefaults
    private let storageKey = "pairedDevicesV1"
    private(set) var devices: [PairedDevice] = []

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        load()
    }

    private static func isTransientDeviceID(_ id: String) -> Bool {
        let lower = id.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        if lower.hasPrefix("usb:port:") || lower.hasPrefix("usb:18d1:") {
            return true
        }
        let parts = lower.split(separator: ":")
        if parts.count == 3 && parts[0] == "usb" &&
            (parts[1].count == 2 || parts[1].count == 4) &&
            (parts[2].count == 2 || parts[2].count == 4) {
            let isHex: (Substring) -> Bool = { s in
                !s.isEmpty && s.allSatisfy { $0.isHexDigit }
            }
            return isHex(parts[1]) && isHex(parts[2])
        }
        return false
    }

    private static func canonicalDeviceID(id: String, serial: String) -> String {
        let cleanID = id.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanSerial = serial.trimmingCharacters(in: .whitespacesAndNewlines)
        if !cleanSerial.isEmpty && Self.isTransientDeviceID(cleanID) {
            return "usb:\(cleanSerial)"
        }
        return cleanID
    }

    private static func matchesSamePhysicalDevice(
        existing: PairedDevice,
        candidateID: String,
        candidateSerial: String,
        candidateName: String,
        candidateManufacturer: String
    ) -> Bool {
        if existing.id == candidateID {
            return true
        }
        let exSerial = existing.serial.trimmingCharacters(in: .whitespacesAndNewlines)
        let candSerial = candidateSerial.trimmingCharacters(in: .whitespacesAndNewlines)
        if !exSerial.isEmpty && !candSerial.isEmpty && exSerial.caseInsensitiveCompare(candSerial) == .orderedSame {
            return true
        }
        let eitherTransient = Self.isTransientDeviceID(existing.id) || Self.isTransientDeviceID(candidateID)
        if eitherTransient &&
            !Self.isGenericName(existing.defaultName) &&
            !Self.isGenericName(candidateName) &&
            existing.defaultName.trimmingCharacters(in: .whitespacesAndNewlines)
                .caseInsensitiveCompare(candidateName.trimmingCharacters(in: .whitespacesAndNewlines)) == .orderedSame {
            let exMfg = existing.manufacturer.trimmingCharacters(in: .whitespacesAndNewlines)
            let candMfg = candidateManufacturer.trimmingCharacters(in: .whitespacesAndNewlines)
            if exMfg.isEmpty || candMfg.isEmpty || exMfg.caseInsensitiveCompare(candMfg) == .orderedSame {
                return true
            }
        }
        return false
    }

    @discardableResult
    func recordSeenDevice(
        id: String,
        name: String,
        manufacturer: String,
        serial: String,
        resolution: String? = nil,
        platform: ClientPlatformKind? = nil,
        markConnected: Bool = true
    ) -> Bool {
        let cleanSerial = serial.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanID = Self.canonicalDeviceID(id: id, serial: cleanSerial)
        guard !cleanID.isEmpty else { return false }

        let cleanMfg = manufacturer.trimmingCharacters(in: .whitespacesAndNewlines)
        let fallbackName = cleanMfg.isEmpty
            ? "DeskMate 设备"
            : "\(cleanMfg) 设备"
        let resolvedName = name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? fallbackName : name
        let knownPlatform = (platform != nil && platform != .unknown) ? platform : nil
        let now = Date()
        var changed = false

        let matchingIndices = devices.indices.filter { idx in
            Self.matchesSamePhysicalDevice(
                existing: devices[idx],
                candidateID: cleanID,
                candidateSerial: cleanSerial,
                candidateName: resolvedName,
                candidateManufacturer: cleanMfg
            )
        }

        if let primaryIndex = matchingIndices.first {
            var updated = devices[primaryIndex]
            let targetID = (!Self.isTransientDeviceID(cleanID) || Self.isTransientDeviceID(updated.id))
                ? cleanID
                : updated.id
            if updated.id != targetID {
                updated = PairedDevice(
                    id: targetID,
                    defaultName: updated.defaultName,
                    customName: updated.customName,
                    serial: updated.serial,
                    manufacturer: updated.manufacturer,
                    allowed: updated.allowed,
                    lastConnectedAt: updated.lastConnectedAt,
                    firstPairedAt: updated.firstPairedAt,
                    lastResolution: updated.lastResolution,
                    preferredPosition: updated.preferredPosition,
                    preferredPlacement: updated.preferredPlacement,
                    preferredScalePreset: updated.preferredScalePreset,
                    mirrorSourceDisplayID: updated.mirrorSourceDisplayID,
                    manualConnectOnly: updated.manualConnectOnly,
                    platform: updated.platform
                )
                changed = true
            }
            if matchingIndices.count > 1 {
                for extraIdx in matchingIndices.dropFirst().reversed() {
                    let dup = devices[extraIdx]
                    if (updated.customName ?? "").isEmpty, let dupCustom = dup.customName, !dupCustom.isEmpty {
                        updated.customName = dupCustom
                    }
                    if updated.preferredPosition == nil, let dupPos = dup.preferredPosition {
                        updated.preferredPosition = dupPos
                    }
                    if updated.preferredPlacement == nil, let dupPlacement = dup.preferredPlacement {
                        updated.preferredPlacement = dupPlacement
                    }
                    if updated.preferredScalePreset == nil, let dupScale = dup.preferredScalePreset {
                        updated.preferredScalePreset = dupScale
                    }
                    if updated.mirrorSourceDisplayID == nil, let dupMirror = dup.mirrorSourceDisplayID {
                        updated.mirrorSourceDisplayID = dupMirror
                    }
                    if updated.manualConnectOnly == nil, let dupManual = dup.manualConnectOnly {
                        updated.manualConnectOnly = dupManual
                    }
                    if updated.serial.isEmpty && !dup.serial.isEmpty {
                        updated.serial = dup.serial
                    }
                    if updated.firstPairedAt > dup.firstPairedAt {
                        updated.firstPairedAt = dup.firstPairedAt
                    }
                    if updated.lastConnectedAt < dup.lastConnectedAt {
                        updated.lastConnectedAt = dup.lastConnectedAt
                    }
                    devices.remove(at: extraIdx)
                    changed = true
                }
            }
            if !Self.isGenericName(resolvedName) && (Self.isGenericName(updated.defaultName) || updated.defaultName != resolvedName) {
                updated.defaultName = resolvedName
                changed = true
            }
            if !cleanSerial.isEmpty && updated.serial != cleanSerial {
                updated.serial = cleanSerial
                changed = true
            }
            if !cleanMfg.isEmpty && updated.manufacturer != cleanMfg {
                updated.manufacturer = cleanMfg
                changed = true
            }
            if let resolution, !resolution.isEmpty, resolution != "NONE", updated.lastResolution != resolution {
                updated.lastResolution = resolution
                changed = true
            }
            if let knownPlatform, updated.platform != knownPlatform {
                updated.platform = knownPlatform
                changed = true
            }
            if markConnected && now.timeIntervalSince(updated.lastConnectedAt) >= 1.0 {
                updated.lastConnectedAt = now
                changed = true
            }
            if changed {
                devices[primaryIndex] = updated
                sortDevices()
                save()
            }
            return changed
        }

        let created = PairedDevice(
            id: cleanID,
            defaultName: resolvedName,
            customName: nil,
            serial: cleanSerial,
            manufacturer: cleanMfg,
            allowed: true,
            lastConnectedAt: now,
            firstPairedAt: now,
            lastResolution: (resolution?.isEmpty == false && resolution != "NONE") ? resolution : nil,
            platform: knownPlatform
        )
        devices.append(created)
        sortDevices()
        save()
        return true
    }

    func setAllowed(id: String, allowed: Bool) {
        guard let index = devices.firstIndex(where: { $0.id == id }) else { return }
        guard devices[index].allowed != allowed else { return }
        devices[index].allowed = allowed
        save()
    }

    func rename(id: String, customName: String) {
        guard let index = devices.firstIndex(where: { $0.id == id }) else { return }
        let trimmed = customName.trimmingCharacters(in: .whitespacesAndNewlines)
        devices[index].customName = trimmed.isEmpty ? nil : trimmed
        save()
    }

    func remove(id: String) {
        let before = devices.count
        devices.removeAll { $0.id == id }
        if devices.count != before {
            save()
        }
    }

    func isAllowed(id: String) -> Bool {
        devices.first(where: { $0.id == id })?.allowed ?? true
    }

    func blockedDeviceIDs() -> [String] {
        devices.filter { !$0.allowed }.map(\.id)
    }

    func isManualConnectOnly(id: String) -> Bool {
        devices.first(where: { $0.id == id })?.manualConnectOnly ?? false
    }

    func setManualConnectOnly(id: String, manualOnly: Bool) {
        guard let index = devices.firstIndex(where: { $0.id == id }) else { return }
        let nextValue: Bool? = manualOnly ? true : nil
        guard devices[index].manualConnectOnly != nextValue else { return }
        devices[index].manualConnectOnly = nextValue
        save()
    }

    func manualConnectDeviceIDs() -> [String] {
        devices.filter { $0.manualConnectOnly == true }.map(\.id)
    }

    private func findDeviceIndex(id: String, serial: String = "") -> Int? {
        let cleanID = id.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanSerial = serial.trimmingCharacters(in: .whitespacesAndNewlines)
        if !cleanID.isEmpty, let exact = devices.firstIndex(where: { $0.id == cleanID }) {
            return exact
        }
        let canonical = Self.canonicalDeviceID(id: cleanID, serial: cleanSerial)
        if !canonical.isEmpty, let matched = devices.firstIndex(where: { $0.id == canonical }) {
            return matched
        }
        if !cleanSerial.isEmpty,
           let bySerial = devices.firstIndex(where: {
               !$0.serial.isEmpty &&
               $0.serial.trimmingCharacters(in: .whitespacesAndNewlines)
                   .caseInsensitiveCompare(cleanSerial) == .orderedSame
           }) {
            return bySerial
        }
        return nil
    }

    func displayName(for id: String, serial: String = "") -> String? {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return nil }
        return devices[index].displayName
    }

    func platform(for id: String, serial: String = "") -> ClientPlatformKind {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return .unknown }
        return devices[index].resolvedPlatform
    }

    func preferredPosition(for id: String, serial: String = "") -> DisplayPosition? {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return nil }
        return devices[index].preferredPosition ?? devices[index].preferredPlacement?.cardinalFallback
    }

    func setPreferredPosition(id: String, serial: String = "", position: DisplayPosition?) {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return }
        guard devices[index].preferredPosition != position else { return }
        devices[index].preferredPosition = position
        save()
    }

    func preferredPlacement(for id: String, serial: String = "") -> SavedDisplayPlacement? {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return nil }
        return devices[index].preferredPlacement
    }

    func setPreferredPlacement(id: String, serial: String = "", placement: SavedDisplayPlacement?) {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return }
        guard devices[index].preferredPlacement != placement else { return }
        devices[index].preferredPlacement = placement
        if let placement {
            devices[index].preferredPosition = placement.cardinalFallback
        }
        save()
    }

    func preferredScalePreset(for id: String, serial: String = "") -> DisplayScalePreset {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return .standard }
        return devices[index].preferredScalePreset ?? .standard
    }

    func setPreferredScalePreset(id: String, serial: String = "", preset: DisplayScalePreset) {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return }
        guard devices[index].preferredScalePreset != preset else { return }
        devices[index].preferredScalePreset = preset
        save()
    }

    func mirrorSourceDisplayID(for id: String, serial: String = "") -> UInt32? {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return nil }
        return devices[index].mirrorSourceDisplayID
    }

    func setMirrorSourceDisplayID(id: String, serial: String = "", displayID: UInt32?) {
        guard let index = findDeviceIndex(id: id, serial: serial) else { return }
        guard devices[index].mirrorSourceDisplayID != displayID else { return }
        devices[index].mirrorSourceDisplayID = displayID
        save()
    }

    static func relativeTimeText(from date: Date, now: Date = Date()) -> String {
        let seconds = max(0, now.timeIntervalSince(date))
        if seconds < 60 {
            return "刚刚"
        }
        let minutes = Int(seconds / 60)
        if minutes < 60 {
            return "\(minutes) 分钟前"
        }
        let hours = Int(seconds / 3600)
        if hours < 24 {
            return "\(hours) 小时前"
        }
        let days = Int(seconds / 86400)
        if days < 30 {
            return "\(days) 天前"
        }
        let formatter = DateFormatter()
        formatter.dateFormat = "yyyy-MM-dd"
        return formatter.string(from: date)
    }

    private static func isGenericName(_ name: String) -> Bool {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ||
            trimmed == "Android" ||
            trimmed == "Accessory" ||
            trimmed == "DeskMate" ||
            trimmed == "DeskMate Extended Display" ||
            trimmed == "DeskMate 平板设备" ||
            trimmed == "DeskMate 设备" ||
            trimmed == "HarmonyOS 平板" ||
            trimmed == "HarmonyOS 设备" ||
            trimmed == "HarmonyOS / Android 设备"
    }

    private func sortDevices() {
        devices.sort { $0.lastConnectedAt > $1.lastConnectedAt }
    }

    private func deduplicateLoadedDevices() -> Bool {
        var merged: [PairedDevice] = []
        var changed = false
        for item in devices {
            let cleanSerial = item.serial.trimmingCharacters(in: .whitespacesAndNewlines)
            let canonicalID = Self.canonicalDeviceID(id: item.id, serial: cleanSerial)
            var normalized = item
            if normalized.id != canonicalID {
                normalized = PairedDevice(
                    id: canonicalID,
                    defaultName: item.defaultName,
                    customName: item.customName,
                    serial: cleanSerial,
                    manufacturer: item.manufacturer,
                    allowed: item.allowed,
                    lastConnectedAt: item.lastConnectedAt,
                    firstPairedAt: item.firstPairedAt,
                    lastResolution: item.lastResolution,
                    preferredPosition: item.preferredPosition,
                    preferredPlacement: item.preferredPlacement,
                    preferredScalePreset: item.preferredScalePreset,
                    mirrorSourceDisplayID: item.mirrorSourceDisplayID,
                    manualConnectOnly: item.manualConnectOnly,
                    platform: item.platform
                )
                changed = true
            }
            if let existingIdx = merged.firstIndex(where: { existing in
                Self.matchesSamePhysicalDevice(
                    existing: existing,
                    candidateID: normalized.id,
                    candidateSerial: normalized.serial,
                    candidateName: normalized.defaultName,
                    candidateManufacturer: normalized.manufacturer
                )
            }) {
                var primary = merged[existingIdx]
                let preferNormalized = normalized.lastConnectedAt > primary.lastConnectedAt
                let winner = preferNormalized ? normalized : primary
                let loser = preferNormalized ? primary : normalized
                let targetID = (!Self.isTransientDeviceID(winner.id) || Self.isTransientDeviceID(loser.id))
                    ? winner.id
                    : loser.id
                let targetName = (!Self.isGenericName(winner.defaultName) || Self.isGenericName(loser.defaultName))
                    ? winner.defaultName
                    : loser.defaultName
                let targetCustom = !(winner.customName ?? "").isEmpty ? winner.customName : loser.customName
                let targetSerial = !winner.serial.isEmpty ? winner.serial : loser.serial
                let targetMfg = !winner.manufacturer.isEmpty ? winner.manufacturer : loser.manufacturer
                let targetRes = !(winner.lastResolution ?? "").isEmpty ? winner.lastResolution : loser.lastResolution
                let targetPos = winner.preferredPosition ?? loser.preferredPosition
                let targetPlacement = winner.preferredPlacement ?? loser.preferredPlacement
                let targetScale = winner.preferredScalePreset ?? loser.preferredScalePreset
                let targetMirror = winner.mirrorSourceDisplayID ?? loser.mirrorSourceDisplayID
                let targetManual = (winner.manualConnectOnly == true || loser.manualConnectOnly == true) ? true : nil
                let targetPlat = (winner.platform != nil && winner.platform != .unknown) ? winner.platform : loser.platform
                primary = PairedDevice(
                    id: targetID,
                    defaultName: targetName,
                    customName: targetCustom,
                    serial: targetSerial,
                    manufacturer: targetMfg,
                    allowed: winner.allowed && loser.allowed,
                    lastConnectedAt: max(winner.lastConnectedAt, loser.lastConnectedAt),
                    firstPairedAt: min(winner.firstPairedAt, loser.firstPairedAt),
                    lastResolution: targetRes,
                    preferredPosition: targetPos,
                    preferredPlacement: targetPlacement,
                    preferredScalePreset: targetScale,
                    mirrorSourceDisplayID: targetMirror,
                    manualConnectOnly: targetManual,
                    platform: targetPlat
                )
                merged[existingIdx] = primary
                changed = true
            } else {
                merged.append(normalized)
            }
        }
        if changed {
            devices = merged
        }
        return changed
    }

    private func load() {
        guard let data = defaults.data(forKey: storageKey),
              let decoded = try? JSONDecoder().decode([PairedDevice].self, from: data) else {
            devices = []
            return
        }
        devices = decoded
        let changed = deduplicateLoadedDevices()
        sortDevices()
        if changed {
            save()
        }
    }

    private func save() {
        guard let data = try? JSONEncoder().encode(devices) else { return }
        defaults.set(data, forKey: storageKey)
    }
}
