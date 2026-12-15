import AppKit
import ApplicationServices
import CoreGraphics
import Darwin
import Foundation

final class WindowSnapbackManager: @unchecked Sendable {
    private let workerQueue = DispatchQueue(label: "dev.deskmate.window-snapback", qos: .utility)
    private let store: WindowSnapbackStore
    private let stateLock = NSLock()
    private var pendingRestoreWorkItems: [String: DispatchWorkItem] = [:]
    private var restoreGenerations: [String: UInt64] = [:]

    private typealias AXUIElementGetWindowFn = @convention(c) (AXUIElement, UnsafeMutablePointer<CGWindowID>) -> AXError
    private static let axGetWindowFn: AXUIElementGetWindowFn? = {
        guard let sym = dlsym(dlopen(nil, RTLD_LAZY), "_AXUIElementGetWindow") else { return nil }
        return unsafeBitCast(sym, to: AXUIElementGetWindowFn.self)
    }()

    init(store: WindowSnapbackStore = WindowSnapbackStore()) {
        self.store = store
    }

    // MARK: - Display Geometry

    private static func visibleWorkAreaQuartz(for displayID: CGDirectDisplayID) -> SnapbackRect {
        let displayBounds = SnapbackRect(cgRect: CGDisplayBounds(displayID))
        guard !displayBounds.isEmpty else { return displayBounds }
        let mainHeight = Double(CGDisplayBounds(CGMainDisplayID()).height)
        let readVisibleFrame: () -> SnapbackRect? = {
            for screen in NSScreen.screens {
                guard let num = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber,
                      num.uint32Value == displayID else {
                    continue
                }
                let visible = WindowSnapbackPlanner.appKitToQuartzRect(
                    SnapbackRect(cgRect: screen.visibleFrame),
                    mainDisplayHeight: mainHeight
                )
                if !visible.isEmpty {
                    return visible
                }
            }
            return nil
        }
        let resolved = Thread.isMainThread
            ? readVisibleFrame()
            : DispatchQueue.main.sync(execute: readVisibleFrame)
        return resolved ?? displayBounds
    }

    // MARK: - Sampling

    private func hasPendingRestore(for deviceId: String) -> Bool {
        stateLock.lock()
        defer { stateLock.unlock() }
        return pendingRestoreWorkItems[deviceId] != nil
    }

    func capturePeriodicSnapshot(deviceId: String, displayID: CGDirectDisplayID) {
        let trimmed = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, displayID != kCGNullDirectDisplay else { return }
        guard !hasPendingRestore(for: trimmed) else { return }
        workerQueue.async { [weak self] in
            self?.sampleNowOnWorker(
                deviceId: trimmed,
                displayID: displayID,
                allowEmptyClear: true
            )
        }
    }

    func captureFinalSnapshotAsync(deviceId: String, displayID: CGDirectDisplayID) async {
        let trimmed = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, displayID != kCGNullDirectDisplay else { return }
        cancelPendingRestore(for: trimmed)
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            workerQueue.async { [weak self] in
                self?.sampleNowOnWorker(
                    deviceId: trimmed,
                    displayID: displayID,
                    allowEmptyClear: false
                )
                continuation.resume()
            }
        }
    }

    /// Synchronous best-effort capture used only during process termination where async tasks cannot run.
    func captureFinalSnapshotSync(deviceId: String, displayID: CGDirectDisplayID) {
        let trimmed = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, displayID != kCGNullDirectDisplay else { return }
        cancelPendingRestore(for: trimmed)
        sampleNowOnWorker(deviceId: trimmed, displayID: displayID, allowEmptyClear: false)
    }

    private func sampleNowOnWorker(
        deviceId: String,
        displayID: CGDirectDisplayID,
        allowEmptyClear: Bool
    ) {
        if allowEmptyClear && hasPendingRestore(for: deviceId) {
            return
        }
        guard CGDisplayIsActive(displayID) != 0 else { return }
        let displayBounds = SnapbackRect(cgRect: CGDisplayBounds(displayID))
        guard !displayBounds.isEmpty else { return }
        let workArea = Self.visibleWorkAreaQuartz(for: displayID)
        guard !workArea.isEmpty else { return }

        guard let infoList = CGWindowListCopyWindowInfo(
            [.optionOnScreenOnly, .excludeDesktopElements],
            kCGNullWindowID
        ) as? [[String: Any]] else {
            return
        }

        let selfPID = ProcessInfo.processInfo.processIdentifier
        let selfBundle = Bundle.main.bundleIdentifier
        var bundleCache: [pid_t: String] = [:]
        var sampled: [SavedDisplayWindow] = []

        for info in infoList {
            guard let layer = info[kCGWindowLayer as String] as? Int, layer == 0 else { continue }
            guard let pidNum = info[kCGWindowOwnerPID as String] as? NSNumber else { continue }
            let pid = pid_t(pidNum.int32Value)
            guard pid != selfPID else { continue }

            if let alpha = info[kCGWindowAlpha as String] as? Double, alpha <= 0.01 {
                continue
            }

            guard let boundsDict = info[kCGWindowBounds as String] as? NSDictionary,
                  let cgBounds = CGRect(dictionaryRepresentation: boundsDict) else {
                continue
            }
            let frame = SnapbackRect(cgRect: cgBounds)
            guard frame.width >= 50.0, frame.height >= 50.0 else { continue }
            guard displayBounds.containsCenter(of: frame) else { continue }

            let bundleId: String
            if let cached = bundleCache[pid] {
                bundleId = cached
            } else {
                let resolved = NSRunningApplication(processIdentifier: pid)?.bundleIdentifier ?? ""
                bundleCache[pid] = resolved
                bundleId = resolved
            }
            guard !WindowSnapbackPlanner.isIgnoredSystemApp(bundleId: bundleId, selfBundleId: selfBundle) else {
                continue
            }

            // Skip likely macOS native full-screen Space windows that occupy the exact full display
            // including the menu bar region when a menu bar exists.
            let menuBarInset = abs(workArea.y - displayBounds.y)
            if menuBarInset >= 10.0 &&
                abs(frame.x - displayBounds.x) <= 2.0 &&
                abs(frame.y - displayBounds.y) <= 2.0 &&
                abs(frame.width - displayBounds.width) <= 2.0 &&
                abs(frame.height - displayBounds.height) <= 2.0 {
                continue
            }

            let windowNum = (info[kCGWindowNumber as String] as? NSNumber)?.int64Value ?? 0
            let title = (info[kCGWindowName as String] as? String) ?? ""

            if let saved = WindowSnapbackPlanner.normalizeWindow(
                frame: frame,
                workArea: workArea,
                appId: bundleId,
                title: title,
                windowNumber: windowNum
            ) {
                sampled.append(saved)
                if sampled.count >= WindowSnapbackPlanner.maxWindowsPerDevice {
                    break
                }
            }
        }

        store.recordSample(
            deviceId: deviceId,
            windows: sampled,
            displayOnlineAndActive: true,
            allowEmptyClear: allowEmptyClear
        )
    }

    // MARK: - Restore

    func cancelPendingRestore(for deviceId: String) {
        let key = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !key.isEmpty else { return }
        stateLock.lock()
        restoreGenerations[key, default: 0] &+= 1
        pendingRestoreWorkItems.removeValue(forKey: key)?.cancel()
        stateLock.unlock()
    }

    func cancelAllPendingRestores() {
        stateLock.lock()
        for key in restoreGenerations.keys {
            restoreGenerations[key, default: 0] &+= 1
        }
        for item in pendingRestoreWorkItems.values {
            item.cancel()
        }
        pendingRestoreWorkItems.removeAll()
        stateLock.unlock()
    }

    func scheduleRestore(
        deviceId: String,
        displayID: CGDirectDisplayID,
        delaySeconds: TimeInterval = 0.60,
        shouldProceed: @escaping () -> Bool
    ) {
        let key = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !key.isEmpty, displayID != kCGNullDirectDisplay else { return }
        // Silently skip if Accessibility permission is not granted (never prompt).
        guard AXIsProcessTrusted() else { return }

        store.resetEmptyConfirmation(for: key)

        stateLock.lock()
        let nextGen = (restoreGenerations[key] ?? 0) &+ 1
        restoreGenerations[key] = nextGen
        pendingRestoreWorkItems.removeValue(forKey: key)?.cancel()

        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.performRestoreOnWorker(
                deviceId: key,
                displayID: displayID,
                generation: nextGen,
                shouldProceed: shouldProceed
            )
        }
        pendingRestoreWorkItems[key] = work
        stateLock.unlock()

        workerQueue.asyncAfter(deadline: .now() + delaySeconds, execute: work)
    }

    private func isGenerationCurrent(deviceId: String, generation: UInt64) -> Bool {
        stateLock.lock()
        defer { stateLock.unlock() }
        return restoreGenerations[deviceId] == generation
    }

    private func performRestoreOnWorker(
        deviceId: String,
        displayID: CGDirectDisplayID,
        generation: UInt64,
        shouldProceed: () -> Bool
    ) {
        defer {
            stateLock.lock()
            if restoreGenerations[deviceId] == generation {
                pendingRestoreWorkItems.removeValue(forKey: deviceId)
            }
            stateLock.unlock()
        }
        guard isGenerationCurrent(deviceId: deviceId, generation: generation),
              shouldProceed(),
              AXIsProcessTrusted(),
              CGDisplayIsActive(displayID) != 0 else {
            return
        }

        guard let snapshot = store.snapshot(for: deviceId), !snapshot.windows.isEmpty else {
            return
        }

        let targetBounds = SnapbackRect(cgRect: CGDisplayBounds(displayID))
        let targetWorkArea = Self.visibleWorkAreaQuartz(for: displayID)
        guard !targetBounds.isEmpty, !targetWorkArea.isEmpty else { return }

        let neededApps = Set(snapshot.windows.map { WindowSnapbackPlanner.normalizeAppId($0.appId) })
        let selfPID = ProcessInfo.processInfo.processIdentifier
        let runningApps = NSWorkspace.shared.runningApplications

        var candidates: [LiveWindowCandidate] = []
        var axElementsByCandidateId: [Int: AXUIElement] = [:]
        var nextCandidateId = 1

        for app in runningApps {
            guard isGenerationCurrent(deviceId: deviceId, generation: generation) else { return }
            guard app.processIdentifier != selfPID, !app.isTerminated, !app.isHidden else { continue }
            guard let rawBundle = app.bundleIdentifier else { continue }
            let normApp = WindowSnapbackPlanner.normalizeAppId(rawBundle)
            guard neededApps.contains(normApp) else { continue }

            let appEl = AXUIElementCreateApplication(app.processIdentifier)
            AXUIElementSetMessagingTimeout(appEl, 0.25)

            var windowsValue: CFTypeRef?
            let err = AXUIElementCopyAttributeValue(appEl, kAXWindowsAttribute as CFString, &windowsValue)
            guard err == .success, let axWindows = windowsValue as? [AXUIElement] else { continue }

            for axWin in axWindows {
                guard isGenerationCurrent(deviceId: deviceId, generation: generation) else { return }
                AXUIElementSetMessagingTimeout(axWin, 0.25)

                guard Self.isRestorableStandardWindow(axWin) else { continue }
                guard let frame = Self.readWindowFrame(axWin), !frame.isEmpty else { continue }

                let title = Self.readStringAttribute(axWin, attribute: kAXTitleAttribute as CFString) ?? ""
                let winNumber = Self.readWindowNumber(axWin)
                let onTarget = targetBounds.containsCenter(of: frame)

                let cid = nextCandidateId
                nextCandidateId += 1
                candidates.append(
                    LiveWindowCandidate(
                        candidateId: cid,
                        appId: normApp,
                        title: title,
                        windowNumber: winNumber,
                        frame: frame,
                        onTargetDisplay: onTarget
                    )
                )
                axElementsByCandidateId[cid] = axWin
            }
        }

        let moves = WindowSnapbackPlanner.planRestore(
            savedWindows: snapshot.windows,
            candidates: candidates,
            targetWorkArea: targetWorkArea
        )
        guard !moves.isEmpty else { return }

        var movedCount = 0
        for move in moves {
            guard isGenerationCurrent(deviceId: deviceId, generation: generation),
                  shouldProceed(),
                  CGDisplayIsActive(displayID) != 0 else {
                return
            }
            guard let axWin = axElementsByCandidateId[move.candidateId] else { continue }
            if Self.applyWindowFrame(axWin, targetFrame: move.targetFrame) {
                movedCount += 1
            }
        }

        if movedCount > 0 {
            NSLog("DeskMate: [snapback] restored %d/%d windows to display %u for device %@",
                  movedCount, moves.count, displayID, deviceId)
        }
    }

    // MARK: - AXUIElement Helpers

    private static func isRestorableStandardWindow(_ window: AXUIElement) -> Bool {
        if let subrole = readStringAttribute(window, attribute: kAXSubroleAttribute as CFString),
           subrole != (kAXStandardWindowSubrole as String) {
            return false
        }
        if readBoolAttribute(window, attribute: kAXMinimizedAttribute as CFString) == true {
            return false
        }
        if readBoolAttribute(window, attribute: "AXFullScreen" as CFString) == true {
            return false
        }
        return true
    }

    private static func readStringAttribute(_ element: AXUIElement, attribute: CFString) -> String? {
        var value: CFTypeRef?
        guard AXUIElementCopyAttributeValue(element, attribute, &value) == .success else { return nil }
        return value as? String
    }

    private static func readBoolAttribute(_ element: AXUIElement, attribute: CFString) -> Bool? {
        var value: CFTypeRef?
        guard AXUIElementCopyAttributeValue(element, attribute, &value) == .success else { return nil }
        return (value as? NSNumber)?.boolValue
    }

    private static func readWindowNumber(_ element: AXUIElement) -> Int64 {
        guard let fn = axGetWindowFn else { return 0 }
        var windowID: CGWindowID = 0
        if fn(element, &windowID) == .success, windowID != 0 {
            return Int64(windowID)
        }
        return 0
    }

    private static func readWindowFrame(_ element: AXUIElement) -> SnapbackRect? {
        var posRef: CFTypeRef?
        var sizeRef: CFTypeRef?
        guard AXUIElementCopyAttributeValue(element, kAXPositionAttribute as CFString, &posRef) == .success,
              AXUIElementCopyAttributeValue(element, kAXSizeAttribute as CFString, &sizeRef) == .success,
              let posVal = posRef, let sizeVal = sizeRef,
              CFGetTypeID(posVal) == AXValueGetTypeID(),
              CFGetTypeID(sizeVal) == AXValueGetTypeID() else {
            return nil
        }
        var point = CGPoint.zero
        var size = CGSize.zero
        guard AXValueGetValue(posVal as! AXValue, .cgPoint, &point),
              AXValueGetValue(sizeVal as! AXValue, .cgSize, &size) else {
            return nil
        }
        return SnapbackRect(x: Double(point.x), y: Double(point.y), width: Double(size.width), height: Double(size.height))
    }

    private static func applyWindowFrame(_ element: AXUIElement, targetFrame: SnapbackRect) -> Bool {
        var pos = CGPoint(x: targetFrame.x, y: targetFrame.y)
        var size = CGSize(width: targetFrame.width, height: targetFrame.height)
        guard let posValue1 = AXValueCreate(.cgPoint, &pos),
              let sizeValue = AXValueCreate(.cgSize, &size),
              let posValue2 = AXValueCreate(.cgPoint, &pos) else {
            return false
        }
        // Reliable macOS cross-display move sequence: position -> size -> position.
        let r1 = AXUIElementSetAttributeValue(element, kAXPositionAttribute as CFString, posValue1)
        let r2 = AXUIElementSetAttributeValue(element, kAXSizeAttribute as CFString, sizeValue)
        let r3 = AXUIElementSetAttributeValue(element, kAXPositionAttribute as CFString, posValue2)
        return r1 == .success || r2 == .success || r3 == .success
    }
}
