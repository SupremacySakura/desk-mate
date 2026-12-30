import Foundation
import IOKit.ps

// Full `HostStateSnapshot` ABI v2 JSON serializer aligned with `desktop/ffi/PHASE1_FFI_SPEC.md` §1.2.

enum SystemPowerThermalTelemetry {
    static func thermalPressureString(_ state: ProcessInfo.ThermalState = ProcessInfo.processInfo.thermalState) -> String {
        switch state {
        case .nominal: return "nominal"
        case .fair: return "fair"
        case .serious: return "serious"
        case .critical: return "critical"
        @unknown default: return "unknown"
        }
    }

    static func currentPowerThermalJson() -> [String: Any] {
        var batteryPercent: Int? = nil
        var isCharging: Bool? = nil

        if let info = IOPSCopyPowerSourcesInfo()?.takeRetainedValue(),
           let list = IOPSCopyPowerSourcesList(info)?.takeRetainedValue() as? [CFTypeRef] {
            for ps in list {
                guard let desc = IOPSGetPowerSourceDescription(info, ps)?.takeUnretainedValue() as? [String: Any] else {
                    continue
                }
                let type = desc[kIOPSTypeKey as String] as? String
                let isPresent = (desc[kIOPSIsPresentKey as String] as? Bool) ?? true
                guard isPresent, type == kIOPSInternalBatteryType else {
                    continue
                }
                if let current = (desc[kIOPSCurrentCapacityKey as String] as? NSNumber)?.doubleValue,
                   let maximum = (desc[kIOPSMaxCapacityKey as String] as? NSNumber)?.doubleValue,
                   maximum > 0 {
                    let pct = Int(((current / maximum) * 100.0).rounded())
                    batteryPercent = max(0, min(100, pct))
                }
                if let charging = desc[kIOPSIsChargingKey as String] as? Bool {
                    isCharging = charging
                } else if let chargingNum = desc[kIOPSIsChargingKey as String] as? NSNumber {
                    isCharging = chargingNum.boolValue
                }
                break
            }
        }

        return [
            "battery_percent": batteryPercent.map { $0 as Any } ?? NSNull(),
            "is_charging": isCharging.map { $0 as Any } ?? NSNull(),
            "thermal_pressure": thermalPressureString(),
        ]
    }
}

enum RealBackendJson {
    static func updatePhaseString(_ phase: UpdatePhase) -> String {
        switch phase {
        case .idle: return "idle"
        case .checking: return "checking"
        case .upToDate: return "upToDate"
        case .available: return "available"
        case .downloading: return "downloading"
        case .verifying: return "verifying"
        case .installing: return "installing"
        case .failed: return "failed"
        }
    }

    static func idlePolicyJson(_ policy: IdleFrameRatePolicy) -> [String: Any] {
        switch policy.normalized {
        case .off:
            return ["enabled": false, "idle_fps": 0, "active_fps": 60, "mode": "off"]
        case .auto:
            return ["enabled": true, "idle_fps": -2, "active_fps": 60, "mode": "auto"]
        case .matchTarget:
            return ["enabled": true, "idle_fps": -1, "active_fps": 60, "mode": "match_target"]
        case .fixed(let fps):
            return ["enabled": true, "idle_fps": fps, "active_fps": 60, "mode": "fixed"]
        }
    }

    static func serialize(
        state: HostWindowState,
        revision: UInt64,
        recentLogs: [String] = []
    ) -> [UInt8] {
        let activeSessions: [[String: Any]] = state.activeSessions.map { s in
            [
                "link_id": s.linkID,
                "device_id": s.deviceID,
                "device_name": s.deviceName,
                "platform": s.platform.rawValue,
                "state": s.state,
                "badge": s.badge,
                "linked": s.linked,
                "streaming": s.streaming,
                "stream_summary": s.streamSummary,
                "position": s.position.rawValue,
                "work_mode": s.workMode,
                "scale_preset": s.scalePreset.rawValue,
                "hidpi_capable": s.hiDPICapable,
                "mirror_source_display_id": s.mirrorSourceDisplayID.map { $0 as Any } ?? NSNull(),
                "quality_preset": s.qualityPreset.rawValue,
                "max_bitrate_mbps": s.maxBitrateMbps,
                "effective_color_space_label": s.effectiveColorSpaceLabel,
                "mic_enabled": s.micEnabled,
                "mic_muted": s.micMuted,
                "mic_rms_level": s.micRmsLevel,
                "live_fps": s.liveFps,
                "live_bitrate_mbps": s.liveBitrateMbps,
                "input_event_count": s.inputEventCount,
                "display_id": s.displayID.map { $0 as Any } ?? NSNull(),
                "is_lan": s.isLan,
                "transport_label": s.transportLabel,
                "transport_kind": s.transportKind,
                "available_transports": s.availableTransports.map { opt in
                    [
                        "kind": opt.kind,
                        "label": opt.label,
                        "link_id": opt.linkID,
                        "active": opt.active,
                    ] as [String: Any]
                },
                "video_enabled": s.videoEnabled,
                "input_enabled": s.inputEnabled,
                "lan_rtt_ms": s.lanRttMs,
                "lan_loss_pct": s.lanLossPercent,
                "lan_fec_recovered": s.lanFecRecovered,
                "lan_silenced": s.lanSilenced,
                "lan_fallback_reason": s.lanActiveFallbackReason,
                "lan_target_bitrate_kbps": s.lanTargetBitrateKbps,
                "is_idle_static": s.isIdleStatic,
                "has_active_anomaly": s.hasActiveAnomaly,
                "performance_preset": s.performancePreset,
                "priority_tier": s.priorityTier,
                "capture_new_fps": s.captureNewFps.map { $0 as Any } ?? NSNull(),
                "capture_idle_repeat_fps": s.captureIdleRepeatFps.map { $0 as Any } ?? NSNull(),
                "encode_fps": s.encodeFps.map { $0 as Any } ?? NSNull(),
                "send_fps": s.sendFps.map { $0 as Any } ?? NSNull(),
                "encode_ms": s.encodeMs.map { $0 as Any } ?? NSNull(),
                "send_queue_depth": s.sendQueueDepth.map { $0 as Any } ?? NSNull(),
                "is_idle_paced": s.isIdlePaced,
                "peer_protocol_caps": s.peerProtocolCaps,
                "peer_is_legacy": s.peerIsLegacy,
                "readiness_stage": s.readinessStage,
                "surface_generation": s.surfaceGeneration,
                "error": s.error.map { $0 as Any } ?? NSNull(),
            ]
        }

        let manualOnlyDeviceIDs = Set(state.pairedDevices.filter { $0.manualConnectOnly == true }.map(\.id))
        let pendingDevices: [[String: Any]] = state.pendingConnectDevices.map { d in
            [
                "id": d.id,
                "name": d.name,
                "manufacturer": d.manufacturer,
                "serial": d.serial,
                "platform": d.platform.rawValue,
                "in_accessory_mode": d.inAccessoryMode,
                "manual_only": manualOnlyDeviceIDs.contains(d.id),
            ]
        }

        let pairedDevices: [[String: Any]] = state.pairedDevices.map { d in
            [
                "id": d.id,
                "default_name": d.defaultName,
                "custom_name": d.customName ?? "",
                "serial": d.serial,
                "manufacturer": d.manufacturer,
                "platform": d.resolvedPlatform.rawValue,
                "allowed": d.allowed,
                "manual_connect_only": d.manualConnectOnly ?? false,
                "online": state.onlineDeviceIDs.contains(d.id),
                "connected": state.connectedDeviceIDs.contains(d.id),
                "manually_disconnected": state.manuallyDisconnectedDeviceIDs.contains(d.id),
                "passively_disconnected": state.passivelyDisconnectedDeviceIDs.contains(d.id),
                "last_connected_epoch_s": Int64(max(0.0, d.lastConnectedAt.timeIntervalSince1970)),
                "last_resolution": d.lastResolution ?? "",
                "preferred_position": d.preferredPosition?.rawValue ?? "right",
                "scale_preset": d.preferredScalePreset?.rawValue ?? "standard",
                "mirror_source_device_name": "",
            ]
        }

        let topologyDisplays: [[String: Any]] = state.topologyDisplays.map { d in
            let scale: Double = (d.width > 0 && d.pixelWidth > 0)
                ? Double(d.pixelWidth) / d.width
                : 1.0
            return [
                "id": d.id,
                "name": d.name,
                "is_primary": d.isPrimary,
                "is_virtual": d.isVirtual,
                "is_deskmate_virtual": d.isDeskMateVirtual,
                "x": d.x,
                "y": d.y,
                "width": d.width,
                "height": d.height,
                "scale": scale.isFinite && scale > 0.1 ? scale : 1.0,
                "refresh_hz": Int(d.refreshHz.rounded()),
                "linked_link_id": d.linkID.map { $0 as Any } ?? NSNull(),
            ]
        }

        let interfaces: [[String: Any]] = state.lan.localInterfaces.map { iface in
            [
                "name": iface.name,
                "ip": iface.ip,
                "is_usb": iface.isUsb,
            ]
        }

        let root: [String: Any] = [
            "schema_version": 2,
            "revision": revision,
            "platform": "macos",
            "host_name": state.hostName,
            "status": [
                "title": state.title,
                "guidance": state.guidance,
                "badge": state.badge,
                "linked": state.linked,
                "service_running": state.serviceRunning,
                "auto_start_service": state.autoStartService,
                "auto_connect_on_plug": state.autoConnectOnPlug,
                "launch_at_login": state.launchAtLogin,
                "login_item_needs_approval": state.loginItemNeedsApproval,
                "startup_summary": state.loginItemSummary,
                "startup_error": state.loginItemError.map { $0 as Any } ?? NSNull(),
                "can_retry": state.canRetry,
                "needs_restart": state.needsRestart,
                "fault": [
                    "kind": state.faultKind,
                    "title": state.faultTitle,
                    "message": state.faultMessage,
                    "action": state.faultAction,
                    "action_label": state.faultActionLabel,
                    "stop_command": state.faultStopCommand,
                    "is_warning": state.faultIsWarning,
                    "summary": state.faultSummary,
                ],
            ],
            "selected_link_id": state.selectedLinkID.map { $0 as Any } ?? NSNull(),
            "active_sessions": activeSessions,
            "pending_devices": pendingDevices,
            "paired_devices": pairedDevices,
            "topology_displays": topologyDisplays,
            "physical_displays": state.physicalDisplays.map { display in
                [
                    "id": display.id,
                    "name": display.name,
                    "is_primary": display.isPrimary,
                    "pixel_width": display.pixelWidth,
                    "pixel_height": display.pixelHeight,
                ] as [String: Any]
            },
            "display_choices": state.choices.map { ["id": $0.id, "title": $0.title] },
            "selected_display_id": state.selected.map { $0 as Any } ?? NSNull(),
            "capture_and_input": [
                "video_enabled": state.videoEnabled,
                "input_enabled": state.inputEnabled,
                "clipboard_sync_enabled": state.clipboardSyncEnabled,
                "auto_virtual_display": state.autoVirtualDisplay,
                "window_snapback_enabled": state.windowSnapbackEnabled,
                "default_position": state.position.rawValue,
                "negotiated_refresh_label": state.negotiatedRefreshLabel,
                "idle_fps_policy": idlePolicyJson(state.idleFrameRatePolicy),
                "touch_input_mode": state.touchInputMode.rawValue,
                "multi_finger_gesture_mode": state.multiFingerGestureMode.rawValue,
                "pointer_speed_gain": state.pointerSpeedGain,
                "hardware_hdr10_supported": state.hardwareHdr10Supported,
                "touch_capability": [
                    "virtual_hid_available": state.touchCapability.virtualHIDAvailable,
                    "fallback_active": state.touchCapability.fallbackActive,
                    "active_backend_label": state.touchCapability.activeBackendLabel,
                    "status_detail": state.touchCapability.statusDetail,
                ],
            ],
            "permissions_and_drivers": [
                "screen_permission": state.screenPermission,
                "input_permission": state.inputPermission,
                "is_elevated": false,
                "driver_missing": false,
                "vdd_installed": false,
                "vdd_active": false,
            ],
            "audio_mic": [
                "audio_target_device_ids": Array(state.audioTargetDeviceIDs).sorted(),
                "audio_mute_host": state.audioMuteHost,
                "audio_active": state.audioActive,
                "audio_error": state.audioError.map { $0 as Any } ?? NSNull(),
                "virtual_mic_installed": state.virtualMicDriverInstalled,
                "virtual_mic_busy": state.virtualMicBusy,
                "virtual_mic_status_message": state.virtualMicStatusMessage.map { $0 as Any } ?? NSNull(),
                "auto_switch_default_input_for_virtual_mic": state.autoSwitchDefaultInputForVirtualMic,
            ],
            "lan": [
                "enabled": state.lan.enabled,
                "running": state.lan.running,
                "tcp_port": state.lan.tcpPort,
                "local_ip": state.lan.localIp,
                "local_ips": state.lan.localIps,
                "usb_ips": state.lan.usbIps,
                "local_interfaces": interfaces,
                "usb_tether_device_detected": state.lan.usbTetherDeviceDetected,
                "usb_tether_rndis_detected": state.lan.usbTetherRndisDetected,
                "host_fingerprint": state.lan.hostFingerprint,
                "pin": state.lan.pin,
                "pin_locked": state.lan.pinLocked,
                "qr_remaining_seconds": state.lan.qrRemainingSeconds,
                "qr_uri": state.lan.qrUri,
                "trusted_count": state.lan.trustedCount,
                "mdns_status": state.lan.bonjourStatus,
                "error": state.lan.error,
            ],
            "usb_net": [
                "supported": true,
                "installed": state.usbNet.installed,
                "enabled": state.usbNet.enabled,
                "routing_mode": state.usbNet.routingMode.rawValue,
                "config_persisted": state.usbNet.configPersisted,
                "config_persist_error": state.usbNet.configPersistError,
                "status": state.usbNet.statusMessage,
                "error": state.usbNet.lastError.map { $0 as Any } ?? NSNull(),
            ],
            "update": [
                "current_version": state.update.currentVersion,
                "phase": updatePhaseString(state.update.phase),
                "available_version": state.update.availableVersion.map { $0 as Any } ?? NSNull(),
                "release_notes": state.update.releaseNotes,
                "release_url": state.update.releaseURL,
                "progress": state.update.progress,
                "downloaded_bytes": state.update.downloadedBytes,
                "total_bytes": state.update.totalBytes,
                "status_text": state.update.statusText,
                "error_message": state.update.errorMessage.map { $0 as Any } ?? NSNull(),
                "auto_check_updates": state.update.autoCheckEnabled,
                "mirror_prefix": state.update.mirrorPrefix,
                "skipped_version": state.update.skippedVersion.map { $0 as Any } ?? NSNull(),
                "is_skipped": state.update.isUpdateSkipped,
                "last_checked_text": state.update.lastCheckedText,
            ],
            "power_thermal": SystemPowerThermalTelemetry.currentPowerThermalJson(),
            "diagnostic_text": state.diagnostic,
            "recent_logs": recentLogs,
        ]

        let data = (try? JSONSerialization.data(withJSONObject: root, options: [])) ?? Data("{}".utf8)
        var bytes = Array(data)
        bytes.append(0)
        return bytes
    }
}
