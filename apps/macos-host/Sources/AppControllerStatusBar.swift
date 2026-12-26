import AppKit
import Foundation
import SwiftUI
import UserNotifications

final class SystemUpdateNotifier: NSObject, UNUserNotificationCenterDelegate {
    private static let categoryID = "dev.deskmate.host.update"
    var onOpenUpdate: (() -> Void)?
    private var configured = false

    static var canUseUserNotifications: Bool {
        Bundle.main.bundleURL.pathExtension == "app" &&
            Bundle.main.bundleIdentifier != nil
    }

    func configureIfAvailable() {
        guard Self.canUseUserNotifications, !configured else { return }
        configured = true
        let center = UNUserNotificationCenter.current()
        center.delegate = self
    }

    func postNewVersionNotification(version: String, notes: String) {
        guard Self.canUseUserNotifications else { return }
        configureIfAvailable()
        let center = UNUserNotificationCenter.current()
        center.getNotificationSettings { [weak self] settings in
            guard let self else { return }
            let send = {
                let content = UNMutableNotificationContent()
                content.title = "桌伴副屏有新版本 v\(version)"
                let trimmedNotes = notes.trimmingCharacters(in: .whitespacesAndNewlines)
                content.body = trimmedNotes.isEmpty
                    ? "点击查看更新内容并一键升级。"
                    : String(trimmedNotes.prefix(120))
                content.categoryIdentifier = Self.categoryID
                content.sound = .default
                let request = UNNotificationRequest(
                    identifier: "deskmate-update-\(version)",
                    content: content,
                    trigger: nil
                )
                center.add(request) { error in
                    if let error {
                        NSLog("DeskMate: failed to post update notification: %@", error.localizedDescription)
                    }
                }
            }
            switch settings.authorizationStatus {
            case .authorized, .provisional, .ephemeral:
                send()
            case .notDetermined:
                center.requestAuthorization(options: [.alert, .sound]) { granted, _ in
                    if granted {
                        send()
                    }
                }
            case .denied:
                break
            @unknown default:
                break
            }
            _ = self
        }
    }

    func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        willPresent notification: UNNotification,
        withCompletionHandler completionHandler: @escaping (UNNotificationPresentationOptions) -> Void
    ) {
        completionHandler([.banner, .sound])
    }

    func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        didReceive response: UNNotificationResponse,
        withCompletionHandler completionHandler: @escaping () -> Void
    ) {
        if response.notification.request.content.categoryIdentifier == Self.categoryID {
            DispatchQueue.main.async { [weak self] in
                self?.onOpenUpdate?()
            }
        }
        completionHandler()
    }
}

extension DockActivationPolicy {
    var nsActivationPolicy: NSApplication.ActivationPolicy {
        switch self {
        case .regular:
            return .regular
        case .accessory:
            return .accessory
        }
    }
}

extension AppController {
    func installStatusItem() {
        guard statusItem == nil else { return }
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        if let button = item.button {
            button.image = Self.makeStatusBarIcon()
            button.toolTip = "桌伴副屏"
        }

        let menu = NSMenu()
        menu.autoenablesItems = false

        let updateActionItem = NSMenuItem(
            title: "发现新版本 · 立即更新",
            action: #selector(showUpdateSection(_:)),
            keyEquivalent: ""
        )
        updateActionItem.target = self
        updateActionItem.isEnabled = true
        updateActionItem.isHidden = true
        menu.addItem(updateActionItem)

        let summaryItem = NSMenuItem(title: "服务运行中 · 等待 USB 连接", action: nil, keyEquivalent: "")
        summaryItem.isEnabled = false
        menu.addItem(summaryItem)

        let openItem = NSMenuItem(title: "打开主界面", action: #selector(showWindow), keyEquivalent: "")
        openItem.target = self
        openItem.isEnabled = true
        menu.addItem(openItem)

        let perfMonitorItem = NSMenuItem(
            title: "独立性能监测窗",
            action: #selector(togglePerformanceMonitorFromStatusBar(_:)),
            keyEquivalent: ""
        )
        perfMonitorItem.target = self
        perfMonitorItem.isEnabled = true
        menu.addItem(perfMonitorItem)

        menu.addItem(.separator())

        let toggleServiceItem = NSMenuItem(
            title: serviceRunning ? "停止服务" : "启动服务",
            action: #selector(toggleServiceFromStatusBar(_:)),
            keyEquivalent: ""
        )
        toggleServiceItem.target = self
        toggleServiceItem.isEnabled = !serviceTransitioning && !options.dryRun
        menu.addItem(toggleServiceItem)

        let settingsItem = NSMenuItem(title: "设置…", action: #selector(showSettings(_:)), keyEquivalent: "")
        settingsItem.target = self
        settingsItem.isEnabled = true
        menu.addItem(settingsItem)

        let updateItem = NSMenuItem(title: "检查更新…", action: #selector(checkForUpdates(_:)), keyEquivalent: "")
        updateItem.target = self
        updateItem.isEnabled = true
        menu.addItem(updateItem)

        menu.addItem(.separator())

        let quitItem = NSMenuItem(
            title: "退出桌伴副屏",
            action: #selector(NSApplication.terminate(_:)),
            keyEquivalent: "q"
        )
        quitItem.keyEquivalentModifierMask = .command
        quitItem.target = NSApp
        quitItem.isEnabled = true
        menu.addItem(quitItem)

        item.menu = menu
        self.statusItem = item
        self.statusUpdateActionMenuItem = updateActionItem
        self.statusSummaryMenuItem = summaryItem
        self.statusServiceToggleMenuItem = toggleServiceItem
        self.statusPerfMonitorMenuItem = perfMonitorItem
        self.lastStatusSummaryTitle = summaryItem.title
        syncStatusBarMenu()
    }

    private static func makeStatusBarIcon(showsUpdateDot: Bool = false, accentColor: NSColor? = nil) -> NSImage? {
        let baseImage: NSImage? = {
            if let url = Bundle.main.url(forResource: "display", withExtension: "svg", subdirectory: "icons"),
               let image = NSImage(contentsOf: url) {
                image.size = NSSize(width: 18, height: 18)
                image.isTemplate = true
                return image
            }
            if let fallback = NSImage(systemSymbolName: "display", accessibilityDescription: "桌伴副屏") {
                fallback.isTemplate = true
                return fallback
            }
            return nil
        }()
        guard showsUpdateDot, let baseImage else {
            return baseImage
        }
        let dotColor = accentColor ?? NSColor.controlAccentColor
        let composite = NSImage(size: NSSize(width: 18, height: 18), flipped: false) { rect in
            let tintedBase = NSImage(size: rect.size, flipped: false) { drawRect in
                baseImage.draw(in: drawRect, from: .zero, operation: .sourceOver, fraction: 1.0)
                NSColor.labelColor.set()
                drawRect.fill(using: .sourceIn)
                return true
            }
            tintedBase.draw(in: rect)

            let dotSize: CGFloat = 6.0
            let dotRect = NSRect(
                x: rect.maxX - dotSize - 0.5,
                y: rect.maxY - dotSize - 0.5,
                width: dotSize,
                height: dotSize
            )
            let knockoutRect = dotRect.insetBy(dx: -1.1, dy: -1.1)
            NSGraphicsContext.saveGraphicsState()
            NSGraphicsContext.current?.compositingOperation = .clear
            NSBezierPath(ovalIn: knockoutRect).fill()
            NSGraphicsContext.restoreGraphicsState()
            dotColor.setFill()
            NSBezierPath(ovalIn: dotRect).fill()
            return true
        }
        composite.isTemplate = false
        return composite
    }

    func syncStatusBarMenu() {
        guard let item = statusItem else { return }

        let update = updateManager.snapshot()
        let showUpdateDot = update.hasVisibleUpdate
        let accentHex = OinkThemeStore.shared.activeAccentHex
        if showUpdateDot != statusBarShowsUpdateDot || (showUpdateDot && accentHex != statusBarUpdateDotColorHex) {
            if let button = item.button {
                button.image = Self.makeStatusBarIcon(
                    showsUpdateDot: showUpdateDot,
                    accentColor: NSColor(OinkThemeStore.shared.accentColor)
                )
            }
            statusBarShowsUpdateDot = showUpdateDot
            statusBarUpdateDotColorHex = accentHex
        }
        if let button = item.button {
            let desiredTip = (showUpdateDot && update.phase == .available)
                ? "桌伴副屏 · 发现新版本 v\(update.availableVersion ?? "")"
                : "桌伴副屏"
            if button.toolTip != desiredTip {
                button.toolTip = desiredTip
            }
        }

        if let updateItem = statusUpdateActionMenuItem {
            updateItem.isHidden = !showUpdateDot
            if showUpdateDot {
                let desiredTitle: String
                if update.phase == .available, let version = update.availableVersion, !version.isEmpty {
                    desiredTitle = "发现新版本 v\(version) · 立即更新"
                } else {
                    let pct = Int((update.progress * 100.0).rounded())
                    desiredTitle = "正在更新 v\(update.availableVersion ?? "") (\(pct)%)"
                }
                if updateItem.title != desiredTitle {
                    updateItem.title = desiredTitle
                }
            }
        }

        let summaryTitle: String
        if options.dryRun {
            summaryTitle = "本机采集测试中"
        } else if !serviceRunning {
            summaryTitle = "服务已停止"
        } else if !channels.isEmpty {
            summaryTitle = "服务运行中 · 已连接 \(channels.count) 台设备"
        } else {
            summaryTitle = "服务运行中 · 等待 USB 连接"
        }

        if summaryTitle != lastStatusSummaryTitle {
            statusSummaryMenuItem?.title = summaryTitle
            lastStatusSummaryTitle = summaryTitle
        }

        if let toggleItem = statusServiceToggleMenuItem {
            let desiredTitle = serviceRunning ? "停止服务" : "启动服务"
            if toggleItem.title != desiredTitle {
                toggleItem.title = desiredTitle
            }
            let desiredEnabled = !serviceTransitioning && !options.dryRun
            if toggleItem.isEnabled != desiredEnabled {
                toggleItem.isEnabled = desiredEnabled
            }
        }

        if let perfItem = statusPerfMonitorMenuItem {
            let visible = performanceMonitorController?.isVisible ?? false
            perfItem.state = visible ? .on : .off
        }
    }

    func removeStatusItem() {
        guard let item = statusItem else { return }
        NSStatusBar.system.removeStatusItem(item)
        statusItem = nil
        statusUpdateActionMenuItem = nil
        statusSummaryMenuItem = nil
        statusServiceToggleMenuItem = nil
        statusPerfMonitorMenuItem = nil
        lastStatusSummaryTitle = ""
        statusBarShowsUpdateDot = false
        statusBarUpdateDotColorHex = ""
    }

    @objc func toggleServiceFromStatusBar(_ sender: Any?) {
        guard !serviceTransitioning, !options.dryRun else { return }
        setServiceRunning(!serviceRunning)
    }

    @objc func togglePerformanceMonitorFromStatusBar(_ sender: Any?) {
        togglePerformanceMonitor()
    }

    func syncDockVisibility() {
        let mainVisible = (window?.isVisible ?? false) || (window?.isMiniaturized ?? false)
        let desired = DockVisibilityPolicy.desiredPolicy(
            mainWindowVisible: mainVisible,
            activeModalCount: activeModalCount,
            terminationPending: terminationPending
        )
        let targetNS = desired.nsActivationPolicy
        guard NSApp.activationPolicy() != targetNS else { return }
        NSApp.setActivationPolicy(targetNS)
        if desired == .regular {
            MainMenu.install()
        }
    }

    func windowWillClose(_ notification: Notification) {
        guard let closing = notification.object as? NSWindow, closing === window else { return }
        DispatchQueue.main.async { [weak self] in
            self?.syncDockVisibility()
        }
    }

    @objc func copyStatus() {
        let report = buildDiagnosticReport(for: windowModel.state)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(report, forType: .string)
    }

    @objc func showWindow() {
        guard let window else { return }
        if NSApp.activationPolicy() != .regular {
            NSApp.setActivationPolicy(.regular)
            MainMenu.install()
        }
        if window.isMiniaturized {
            window.deminiaturize(nil)
        }
        window.makeKeyAndOrderFront(nil)
        syncWindow()
        NSApp.activate(ignoringOtherApps: true)
        if !options.dryRun {
            updateManager.checkForUpdatesIfThrottled(reason: "window_reopen")
        }
        DispatchQueue.main.async { [weak self] in
            guard let self, let window = self.window else { return }
            if window.isMiniaturized {
                window.deminiaturize(nil)
            }
            window.makeKeyAndOrderFront(nil)
            self.syncWindow()
            NSApp.activate(ignoringOtherApps: true)
        }
    }

    @objc func showSettings(_ sender: Any?) {
        windowModel.navMode = .settings
        showWindow()
    }

    @objc func showUpdateSection(_ sender: Any?) {
        windowModel.navMode = .settings
        windowModel.settingsSection = .system
        windowModel.scrollTargetSection = .system
        showWindow()
    }

    @objc func checkForUpdates(_ sender: Any?) {
        windowModel.navMode = .settings
        windowModel.settingsSection = .system
        windowModel.scrollTargetSection = .system
        showWindow()
        updateManager.checkForUpdates(manual: true)
    }

    func installWindow() {
        let frame = NSRect(x: 0, y: 0, width: 1060, height: 680)
        let window = NSWindow(
            contentRect: frame,
            styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
            backing: .buffered,
            defer: false
        )
        window.title = "桌伴副屏"
        window.titleVisibility = .hidden
        window.titlebarAppearsTransparent = true
        window.isMovableByWindowBackground = true
        window.backgroundColor = StudioPalette.windowBackgroundNSColor
        window.contentMinSize = NSSize(width: 900, height: 560)
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.center()

        window.contentView = NSHostingView(rootView: HostWindow(
            model: windowModel,
            chooseSource: { [weak self] id in self?.chooseSource(id) },
            setAutoVirtual: { [weak self] enabled in self?.setAutoVirtual(enabled) },
            setWindowSnapbackEnabled: { [weak self] enabled in self?.setWindowSnapbackEnabled(enabled) },
            setPosition: { [weak self] pos in self?.setPosition(pos, for: self?.activeTargetLinkID()) },
            setDefaultPosition: { [weak self] pos in self?.setDefaultPosition(pos) },
            selectLink: { [weak self] linkID in self?.selectLink(linkID) },
            setLinkPosition: { [weak self] linkID, pos in self?.setPosition(pos, for: linkID) },
            setLinkScalePreset: { [weak self] linkID, preset in
                Task { @MainActor in self?.setScalePreset(preset, for: linkID) }
            },
            setLinkWorkMode: { [weak self] linkID, mode in
                Task { @MainActor in self?.setWorkMode(mode, for: linkID) }
            },
            setLinkMirrorSource: { [weak self] linkID, displayID in
                Task { @MainActor in self?.setMirrorSourceDisplay(displayID, for: linkID) }
            },
            disconnectLink: { [weak self] linkID in self?.disconnectLink(linkID) },
            reconnectDevice: { [weak self] deviceID in self?.reconnectDevice(deviceID) },
            applyDisplayLayout: { [weak self] origins in self?.applyDisplayLayout(origins) },
            refreshDisplays: { [weak self] in self?.syncWindow() },
            setVideo: { [weak self] enabled in self?.setVideo(enabled) },
            setInput: { [weak self] enabled in self?.setInput(enabled) },
            setClipboardSyncEnabled: { [weak self] enabled in self?.setClipboardSyncEnabled(enabled) },
            setAudioDeviceEnabled: { [weak self] deviceID, enabled in self?.setAudioDeviceEnabled(deviceID, enabled) },
            setAudioMuteHost: { [weak self] muted in self?.setAudioMuteHost(muted) },
            toggleLinkMic: { [weak self] linkID in self?.toggleLinkMic(linkID) },
            installVirtualMicDriver: { [weak self] in self?.installVirtualMicDriver(autoEnableLinkID: nil) },
            uninstallVirtualMicDriver: { [weak self] in self?.uninstallVirtualMicDriver() },
            setAutoSwitchDefaultInputForVirtualMic: { [weak self] enabled in self?.setAutoSwitchDefaultInputForVirtualMic(enabled) },
            setTouchInputMode: { [weak self] mode in self?.setTouchInputMode(mode) },
            setMultiFingerGestureMode: { [weak self] mode in self?.setMultiFingerGestureMode(mode) },
            setPointerSpeedGain: { [weak self] gain in self?.setPointerSpeedGain(gain) },
            openTrackpadSettings: { [weak self] in self?.openTrackpadSettings() },
            openPermission: { [weak self] screen in self?.openPermission(screen: screen) },
            requestAccessibility: { [weak self] resetStale in self?.requestAccessibilityPermission(resetStale: resetStale) },
            setLaunchAtLogin: { [weak self] enabled in self?.setLaunchAtLogin(enabled) },
            openLoginItemsSettings: { [weak self] in self?.startupManager.openSystemLoginItemsSettings() },
            setAutoStartService: { [weak self] enabled in self?.setAutoStartService(enabled) },
            setAutoConnectOnPlug: { [weak self] enabled in self?.setAutoConnectOnPlug(enabled) },
            setLanEnabled: { [weak self] enabled in self?.setLanEnabled(enabled) },
            selectLanIp: { [weak self] ip in self?.selectLanIp(ip) },
            refreshLanPairing: { [weak self] in self?.refreshLanPairing() },
            clearLanTrustedDevices: { [weak self] in self?.clearLanTrustedDevices() },
            installUsbNetHelper: { [weak self] in self?.installUsbNetHelper() },
            uninstallUsbNetHelper: { [weak self] in self?.uninstallUsbNetHelper() },
            setUsbNetEnabled: { [weak self] enabled in self?.setUsbNetEnabled(enabled) },
            setUsbNetRoutingMode: { [weak self] mode in self?.setUsbNetRoutingMode(mode) },
            reconnectUsbNetHelper: { [weak self] in self?.reconnectUsbNetHelper() },
            setIdleFrameRatePolicy: { [weak self] policy in self?.setIdleFrameRatePolicy(policy) },
            setServiceRunning: { [weak self] enabled in self?.setServiceRunning(enabled) },
            refreshDevices: { [weak self] in self?.refreshPairedDevices() },
            connectPendingDevice: { [weak self] id in self?.connectPendingDevice(id) },
            setDeviceAllowed: { [weak self] id, allowed in self?.setDeviceAllowed(id: id, allowed: allowed) },
            setDeviceManualConnectOnly: { [weak self] id, manualOnly in self?.setDeviceManualConnectOnly(id: id, manualOnly: manualOnly) },
            setDevicePreferredPosition: { [weak self] id, pos in self?.setDevicePreferredPosition(id: id, position: pos) },
            renameDevice: { [weak self] id, name in self?.renameDevice(id: id, name: name) },
            removeDevice: { [weak self] id in self?.removeDevice(id: id) },
            copyDeviceID: { [weak self] id in self?.copyDeviceID(id) },
            copyText: { [weak self] text in self?.copyText(text) },
            checkForUpdates: { [weak self] in self?.updateManager.checkForUpdates(manual: true) },
            installUpdate: { [weak self] in self?.installAvailableUpdate() },
            skipUpdate: { [weak self] in self?.updateManager.skipAvailableVersion() },
            clearSkippedUpdate: { [weak self] in self?.updateManager.clearSkippedVersion() },
            setAutoCheckUpdates: { [weak self] enabled in self?.updateManager.setAutoCheckEnabled(enabled) },
            setUpdateMirrorPrefix: { [weak self] prefix in self?.updateManager.setMirrorPrefix(prefix) },
            openReleasesPage: { [weak self] in self?.updateManager.openReleasesPage() },
            togglePerformanceMonitor: { [weak self] in self?.togglePerformanceMonitor() },
            retry: { [weak self] in self?.retry() },
            copy: { [weak self] in self?.copyStatus() }
        ))
        self.window = window
        window.makeKeyAndOrderFront(nil)
    }

    func installAvailableUpdate() {
        updateManager.downloadAndInstall { [weak self] in
            await self?.prepareForAppUpdateExit()
        }
    }

    func prepareForAppUpdateExit() async {
        let state = await MainActor.run { () -> ([DeviceChannel], BridgeHandle?) in
            self.preparedForAppUpdateExit = true
            self.terminationPending = true
            self.updateManager.stopBackgroundScheduling()
            self.powerKeepAlive.release()
            self.performanceMonitorController?.shutdown()
            self.removeStatusItem()
            self.stopAudioCapture()
            TouchBarCoordinator.shared.reset()
            ClipboardSyncCoordinator.shared.stop()
            self.clipboardToastDismissWorkItem?.cancel()
            self.clipboardToastDismissWorkItem = nil
            self.wakeDebounceWorkItem?.cancel()
            self.wakeDebounceWorkItem = nil
            self.timer?.invalidate()
            self.timer = nil
            self.keyframeTimer?.invalidate()
            self.keyframeTimer = nil
            self.momentumTimer?.cancel()
            self.momentumTimer = nil
            self.serviceRunning = false
            var seen = Set<ObjectIdentifier>()
            let activeChannels = (self.allActiveChannelsSorted() + self.stoppingChannels).filter {
                seen.insert(ObjectIdentifier($0)).inserted
            }
            self.channels.removeAll()
            self.stoppingChannels.removeAll()
            self.selectedLinkID = nil
            self.dryRunChannel = nil
            self.manualPreviewSession?.destroy()
            self.manualPreviewSession = nil
            self.windowSnapback.cancelAllPendingRestores()
            for channel in activeChannels {
                channel.inputEngine.reset(displayBounds: channel.displaySession?.bounds())
                if self.windowSnapbackEnabled && channel.workMode == 1 && !channel.deviceID.isEmpty,
                   let session = channel.displaySession, session.info.createdByUs {
                    self.windowSnapback.captureFinalSnapshotSync(deviceId: channel.deviceID, displayID: session.info.displayID)
                }
                channel.removedFromBridge = true
                channel.captureWanted = false
                channel.capturePausedForSystemState = false
                channel.inputWanted = false
                channel.destroyDisplayTask?.cancel()
                channel.destroyDisplayTask = nil
                channel.captureRecoveryTask?.cancel()
                channel.captureRecoveryTask = nil
            }
            let handle = self.bridgeHandle
            self.bridgeHandle = nil
            if let token = self.activityToken {
                ProcessInfo.processInfo.endActivity(token)
                self.activityToken = nil
            }
            return (activeChannels, handle)
        }
        let activeChannels = state.0
        let handle = state.1
        if let handle {
            // Notify clients off the main thread before ScreenCaptureKit and display teardown can delay exit.
            await Task.detached(priority: .userInitiated) {
                _ = handle.withBridge { dm_bridge_stop($0) }
            }.value
        }
        var pipelinesToStop: [CapturePipeline] = []
        var stopTasks: [Task<Void, Never>] = []
        var createdSessions: [DisplaySession] = []
        let initialBatch = await MainActor.run { () -> ([Task<Void, Never>], [CapturePipeline], [DisplaySession]) in
            var tasks: [Task<Void, Never>] = []
            var pipes: [CapturePipeline] = []
            var sessions: [DisplaySession] = []
            for channel in activeChannels {
                if let stopTask = channel.captureStopTask {
                    tasks.append(stopTask)
                }
                if let capture = channel.capture {
                    channel.capture = nil
                    pipes.append(capture)
                }
                if let session = channel.displaySession {
                    if session.info.createdByUs {
                        sessions.append(session)
                    }
                    channel.displaySession = nil
                }
            }
            return (tasks, pipes, sessions)
        }
        stopTasks.append(contentsOf: initialBatch.0)
        pipelinesToStop.append(contentsOf: initialBatch.1)
        createdSessions.append(contentsOf: initialBatch.2)
        for channel in activeChannels {
            await channel.waitForCaptureStartToFinish()
            let batch = await MainActor.run { () -> ([Task<Void, Never>], [CapturePipeline], [DisplaySession]) in
                var tasks: [Task<Void, Never>] = []
                var pipes: [CapturePipeline] = []
                var sessions: [DisplaySession] = []
                if let stopTask = channel.captureStopTask {
                    tasks.append(stopTask)
                }
                if let capture = channel.capture {
                    channel.capture = nil
                    pipes.append(capture)
                }
                if let session = channel.displaySession {
                    if session.info.createdByUs {
                        sessions.append(session)
                    }
                    channel.displaySession = nil
                }
                return (tasks, pipes, sessions)
            }
            stopTasks.append(contentsOf: batch.0)
            pipelinesToStop.append(contentsOf: batch.1)
            createdSessions.append(contentsOf: batch.2)
        }
        for task in stopTasks {
            await task.value
        }
        for pipeline in pipelinesToStop {
            await pipeline.stop()
        }
        if !createdSessions.isEmpty {
            await DisplayConfigCoordinator.shared.run {
                for session in createdSessions {
                    session.destroy()
                }
            }
        }
        if let handle {
            await Task.detached(priority: .userInitiated) {
                handle.invalidateAndDestroy()
            }.value
        }
    }
}
