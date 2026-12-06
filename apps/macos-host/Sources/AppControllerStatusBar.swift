import AppKit
import Foundation
import SwiftUI

extension AppController {
    func installStatusItem() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        if let button = item.button {
            button.image = MenuBarIcon.makeImage(connected: false, streaming: false)
            button.imagePosition = .imageOnly
            button.title = ""
            button.toolTip = "桌伴副屏"
            button.target = self
            button.action = #selector(togglePopover(_:))
            button.sendAction(on: [.leftMouseUp, .rightMouseUp])
        }
        let popover = NSPopover()
        popover.behavior = .transient
        popover.animates = true
        popover.contentViewController = NSHostingController(rootView: MenuBarPopoverView(
            model: windowModel,
            setVideo: { [weak self] enabled in self?.setVideo(enabled) },
            setInput: { [weak self] enabled in self?.setInput(enabled) },
            setAudioDeviceEnabled: { [weak self] deviceID, enabled in self?.setAudioDeviceEnabled(deviceID, enabled) },
            setAudioMuteHost: { [weak self] muted in self?.setAudioMuteHost(muted) },
            setTouchInputMode: { [weak self] mode in self?.setTouchInputMode(mode) },
            setPosition: { [weak self] pos in self?.setPosition(pos, for: self?.activeTargetLinkID()) },
            selectLink: { [weak self] linkID in self?.selectLink(linkID) },
            disconnectLink: { [weak self] linkID in self?.disconnectLink(linkID) },
            reconnectDevice: { [weak self] deviceID in self?.reconnectDevice(deviceID) },
            setServiceRunning: { [weak self] enabled in self?.setServiceRunning(enabled) },
            openPermission: { [weak self] screen in
                self?.popover?.performClose(nil)
                self?.openPermission(screen: screen)
            },
            requestAccessibility: { [weak self] resetStale in
                self?.popover?.performClose(nil)
                self?.requestAccessibilityPermission(resetStale: resetStale)
            },
            showWindow: { [weak self] in
                self?.popover?.performClose(nil)
                self?.showWindow()
            },
            copyStatus: { [weak self] in
                self?.copyStatus()
                self?.popover?.performClose(nil)
            },
            quit: { [weak self] in
                self?.popover?.performClose(nil)
                self?.quit()
            }
        ))
        self.popover = popover
        self.statusItem = item
    }

    @objc func togglePopover(_ sender: AnyObject?) {
        guard let popover, let button = statusItem?.button else { return }
        if popover.isShown {
            popover.performClose(sender)
        } else {
            refreshPermissions(force: true)
            syncWindow()
            NSApp.activate(ignoringOtherApps: true)
            popover.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
            popover.contentViewController?.view.window?.makeKey()
        }
    }

    @objc func copyStatus() {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(windowModel.state.diagnostic, forType: .string)
    }

    @objc func quit() {
        NSApp.terminate(nil)
    }

    @objc func showWindow() {
        window?.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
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
        window.backgroundColor = NSColor(name: nil) { appearance in
            let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            return isDark
                ? NSColor(srgbRed: 0.106, green: 0.110, blue: 0.125, alpha: 1.0) // #1B1C20
                : NSColor(srgbRed: 0.976, green: 0.980, blue: 0.984, alpha: 1.0) // #F9FAFB
        }
        window.contentMinSize = NSSize(width: 900, height: 560)
        window.isReleasedWhenClosed = false
        window.center()

        window.contentView = NSHostingView(rootView: HostWindow(
            model: windowModel,
            chooseSource: { [weak self] id in self?.chooseSource(id) },
            setAutoVirtual: { [weak self] enabled in self?.setAutoVirtual(enabled) },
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
            setAudioDeviceEnabled: { [weak self] deviceID, enabled in self?.setAudioDeviceEnabled(deviceID, enabled) },
            setAudioMuteHost: { [weak self] muted in self?.setAudioMuteHost(muted) },
            setTouchInputMode: { [weak self] mode in self?.setTouchInputMode(mode) },
            openTrackpadSettings: { [weak self] in self?.openTrackpadSettings() },
            openPermission: { [weak self] screen in self?.openPermission(screen: screen) },
            requestAccessibility: { [weak self] resetStale in self?.requestAccessibilityPermission(resetStale: resetStale) },
            setLaunchAtLogin: { [weak self] enabled in self?.setLaunchAtLogin(enabled) },
            openLoginItemsSettings: { [weak self] in self?.startupManager.openSystemLoginItemsSettings() },
            setAutoStartService: { [weak self] enabled in self?.setAutoStartService(enabled) },
            setServiceRunning: { [weak self] enabled in self?.setServiceRunning(enabled) },
            refreshDevices: { [weak self] in self?.refreshPairedDevices() },
            setDeviceAllowed: { [weak self] id, allowed in self?.setDeviceAllowed(id: id, allowed: allowed) },
            setDevicePreferredPosition: { [weak self] id, pos in self?.setDevicePreferredPosition(id: id, position: pos) },
            renameDevice: { [weak self] id, name in self?.renameDevice(id: id, name: name) },
            removeDevice: { [weak self] id in self?.removeDevice(id: id) },
            copyDeviceID: { [weak self] id in self?.copyDeviceID(id) },
            checkForUpdates: { [weak self] in self?.updateManager.checkForUpdates(manual: true) },
            installUpdate: { [weak self] in self?.installAvailableUpdate() },
            setAutoCheckUpdates: { [weak self] enabled in self?.updateManager.setAutoCheckEnabled(enabled) },
            setUpdateMirrorPrefix: { [weak self] prefix in self?.updateManager.setMirrorPrefix(prefix) },
            openReleasesPage: { [weak self] in self?.updateManager.openReleasesPage() },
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
        let state = await MainActor.run { () -> ([DeviceChannel], UInt?) in
            self.timer?.invalidate()
            self.timer = nil
            self.keyframeTimer?.invalidate()
            self.keyframeTimer = nil
            self.momentumTimer?.cancel()
            self.momentumTimer = nil
            self.serviceRunning = false
            let activeChannels = self.allActiveChannelsSorted()
            self.channels.removeAll()
            self.selectedLinkID = nil
            self.dryRunChannel = nil
            self.manualPreviewSession?.destroy()
            self.manualPreviewSession = nil
            for channel in activeChannels {
                channel.removedFromBridge = true
                channel.captureWanted = false
                channel.inputWanted = false
                channel.destroyDisplayTask?.cancel()
                channel.destroyDisplayTask = nil
                channel.captureRecoveryTask?.cancel()
                channel.captureRecoveryTask = nil
            }
            let bridgeRaw = self.bridge.map { UInt(bitPattern: $0) }
            self.bridge = nil
            if let token = self.activityToken {
                ProcessInfo.processInfo.endActivity(token)
                self.activityToken = nil
            }
            return (activeChannels, bridgeRaw)
        }
        let activeChannels = state.0
        for channel in activeChannels {
            await channel.capture?.stop()
            channel.capture = nil
        }
        let createdSessions = activeChannels.compactMap { $0.displaySession }.filter { $0.info.createdByUs }
        if !createdSessions.isEmpty {
            await DisplayConfigCoordinator.shared.run {
                for session in createdSessions {
                    session.destroy()
                }
            }
        }
        for channel in activeChannels {
            channel.displaySession = nil
        }
        if let bridgeRaw = state.1, let ptr = OpaquePointer(bitPattern: bridgeRaw) {
            dm_bridge_destroy(ptr)
        }
    }

    func updateStatusIcon() {
        guard let button = statusItem?.button else { return }
        let linked = windowModel.state.linked
        let streaming = allActiveChannelsSorted().contains { $0.capture != nil && $0.captureWanted && videoEnabled }
        if linked != lastIconLinked || streaming != lastIconStreaming {
            lastIconLinked = linked
            lastIconStreaming = streaming
            button.image = MenuBarIcon.makeImage(connected: linked, streaming: streaming)
        }
        button.toolTip = fatalError ?? (windowModel.state.streamSummary.isEmpty ? "桌伴副屏" : "桌伴副屏 · \(windowModel.state.streamSummary)")
    }
}
