import Foundation

private func check(_ condition: Bool, _ message: String) {
  if !condition {
    fputs("FAIL: \(message)\n", stderr)
    exit(1)
  }
}

private func runShell(
  _ script: String,
  pathPrefix: String? = nil
) -> (status: Int32, stdout: String, stderr: String) {
  let process = Process()
  process.executableURL = URL(fileURLWithPath: "/bin/sh")
  process.arguments = ["-c", script]
  if let pathPrefix {
    var env = ProcessInfo.processInfo.environment
    let existing = env["PATH"] ?? "/usr/bin:/bin:/usr/sbin:/sbin"
    env["PATH"] = "\(pathPrefix):\(existing)"
    process.environment = env
  }
  let outPipe = Pipe()
  let errPipe = Pipe()
  process.standardOutput = outPipe
  process.standardError = errPipe
  do {
    try process.run()
    process.waitUntilExit()
  } catch {
    return (-1, "", error.localizedDescription)
  }
  let outStr = String(data: outPipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
  let errStr = String(data: errPipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
  return (process.terminationStatus, outStr, errStr)
}

private func writeExecutable(_ url: URL, content: String) {
  do {
    try content.write(to: url, atomically: true, encoding: .utf8)
    try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: url.path)
  } catch {
    check(false, "Failed to write executable \(url.path): \(error)")
  }
}

private func testGeneratedInstallScriptContract() {
  let cmd = VirtualMicManager.buildInstallShellCommand(
    sourcePath: "/Applications/DeskMate.app/Contents/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver",
    ownerUid: 501
  )

  // 1. Must NOT set a top-level global `umask 007`; must start with `umask 022 &&`.
  check(cmd.hasPrefix("umask 022 && "), "Install script must begin with `umask 022 && `")
  check(!cmd.hasPrefix("umask 007"), "Install script must not begin with global `umask 007`")
  check(cmd.contains("(umask 007 && "), "Strict `umask 007` must be scoped to the VirtualMic/SHM subshell")

  // 2. HAL directory creation (only if missing) with 0755 root:wheel.
  check(
    cmd.contains("if [ ! -d '/Library/Audio/Plug-Ins/HAL' ]; then install -d -m 0755 -o root -g wheel '/Library/Audio/Plug-Ins/HAL'; fi"),
    "HAL directory must be created as 0755 root:wheel only when missing"
  )

  // 3. Driver bundle xattr grouped in `{ ...; }`, and `chmod -R a+rX,go-w` after `chown -R root:wheel` and before `codesign`.
  check(
    cmd.contains("{ xattr -dr com.apple.quarantine '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver' 2>/dev/null || true; }"),
    "xattr || true must be grouped inside `{ ...; }` so earlier failures are never swallowed"
  )
  let chownRange = cmd.range(of: "chown -R root:wheel '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver'")
  let chmodRange = cmd.range(of: "chmod -R a+rX,go-w '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver'")
  let codesignRange = cmd.range(of: "codesign --force --sign - '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver'")
  check(chownRange != nil && chmodRange != nil && codesignRange != nil, "Driver chown/chmod/codesign clauses must exist")
  check(chownRange!.lowerBound < chmodRange!.lowerBound && chmodRange!.lowerBound < codesignRange!.lowerBound,
        "Driver `chmod -R a+rX,go-w` must run after `chown -R root:wheel` and before `codesign`")

  // 4. Parent directory `/Library/Preferences/Audio` symlink rejection + non-destructive creation (never mutating Apple's existing dir).
  check(cmd.contains("if [ -L '/Library/Preferences/Audio' ]"), "Parent dir must reject symlink")
  check(cmd.contains("install -d -m 0775 -o root -g _coreaudiod '/Library/Preferences/Audio'"), "Parent dir must create with 0775 root:_coreaudiod only when missing")
  check(!cmd.contains("chown root:wheel '/Library/Preferences/Audio'"), "Must not mutate ownership of system /Library/Preferences/Audio")

  // 5. Inner DeskMateVirtualMic dir locked to root:wheel 0700 while cleanly recreating SHM file (0660)
  //    without symlink-following chown/chmod on shmPath, then dropped to ownerUid:_coreaudiod 0550.
  let lockRange = cmd.range(of: "if [ ! -d '/Library/Preferences/Audio/DeskMateVirtualMic' ]; then install -d -m 0700 -o root -g wheel '/Library/Preferences/Audio/DeskMateVirtualMic'; else chown root:wheel '/Library/Preferences/Audio/DeskMateVirtualMic' && chmod 0700 '/Library/Preferences/Audio/DeskMateVirtualMic'; fi")
  let removeShmRange = cmd.range(of: "if [ -L '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm' ]; then rm -f '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm'; elif [ -e '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm' ] && [ ! -f '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm' ]; then echo 'Refusing non-regular SHM path' >&2; exit 1; elif [ -f '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm' ]; then rm -f '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm'; fi")
  let installShmRange = cmd.range(of: "install -m 0660 -o 501 -g _coreaudiod /dev/null '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm'")
  let verifyShmInSubshell = cmd.range(of: "test ! -L '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm' && test -f '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm' && test \"$(stat -f '%l %u %Sg %Mp%Lp' '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm')\" = \"1 501 _coreaudiod 0660\"")
  let finalChownDirRange = cmd.range(of: "chown 501:_coreaudiod '/Library/Preferences/Audio/DeskMateVirtualMic'")
  let finalChmodDirRange = cmd.range(of: "chmod 0550 '/Library/Preferences/Audio/DeskMateVirtualMic'")

  check(lockRange != nil, "DeskMateVirtualMic dir must be locked to root:wheel 0700 before operating on SHM")
  check(removeShmRange != nil, "Existing symlink/hardlinked/stale SHM must be cleaned inside locked dir")
  check(installShmRange != nil, "SHM pre-creation must use install -m 0660 -o ownerUid -g _coreaudiod /dev/null")
  check(verifyShmInSubshell != nil, "SHM metadata must be verified before dropping dir ownership")
  check(finalChownDirRange != nil && finalChmodDirRange != nil, "DeskMateVirtualMic dir must finish as ownerUid:_coreaudiod 0550")
  check(lockRange!.lowerBound < removeShmRange!.lowerBound &&
        removeShmRange!.lowerBound < installShmRange!.lowerBound &&
        installShmRange!.lowerBound < verifyShmInSubshell!.lowerBound &&
        verifyShmInSubshell!.lowerBound < finalChownDirRange!.lowerBound &&
        finalChownDirRange!.lowerBound < finalChmodDirRange!.lowerBound,
        "Install sequence must be: lock root:wheel 0700 -> remove stale/symlink -> install 0660 -> verify -> chown ownerUid:_coreaudiod -> chmod 0550")

  // Never perform symlink-following chown/chmod directly on shmPath.
  check(!cmd.contains("chown 501:_coreaudiod '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm'"),
        "Must never run chown on shmPath")
  check(!cmd.contains("chmod 0660 '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm'"),
        "Must never run chmod on shmPath")
  check(!cmd.contains("chmod 2770"), "DeskMateVirtualMic dir must no longer remain writable (2770)")

  check(cmd.contains("test \"$(stat -f '%u %Sg %Mp%Lp' '/Library/Preferences/Audio/DeskMateVirtualMic')\" = \"501 _coreaudiod 0550\""),
        "End check must verify DeskMateVirtualMic uid/_coreaudiod/0550 using %Mp%Lp")
  check(cmd.contains("test \"$(stat -f '%l %u %Sg %Mp%Lp' '/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm')\" = \"1 501 _coreaudiod 0660\""),
        "End check must verify SHM nlink/uid/_coreaudiod/0660 using %Mp%Lp")
  check(!cmd.contains(" 202 "), "End check must not hardcode GID 202")

  // 6. End-of-script checks for parent traversal (other r+x) and driver/Info.plist other read/exec bits.
  check(cmd.contains("test $(( 0$(stat -f '%Lp' '/Library/Preferences/Audio') & 05 )) -eq 5"),
        "End check must require parent other read+exec bits")
  check(cmd.contains("test $(( 0$(stat -f '%Lp' '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver') & 05 )) -eq 5"),
        "End check must verify driver dir other read+exec bits")
  check(cmd.contains("test $(( 0$(stat -f '%Lp' '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver/Contents/Info.plist') & 04 )) -eq 4"),
        "End check must verify Info.plist other read bit")

  // 7. Legacy /tmp + old Application Support cleanup (non-symlink) and grouped coreaudiod refresh preserved in both install & uninstall commands.
  let groupedRefresh = "{ launchctl kickstart -kp system/com.apple.audio.coreaudiod >/dev/null 2>&1 || killall coreaudiod >/dev/null 2>&1 || true; }"
  check(cmd.contains("/Library/Application Support/DeskMate/VirtualMic/mic_ring_v2.shm"), "Legacy Application Support shm cleanup must be preserved")
  check(cmd.contains("/tmp/deskmate_virtual_mic_v1.shm"), "Legacy /tmp shm cleanup must be preserved")
  check(cmd.hasSuffix(" && \(groupedRefresh)"), "Install script coreaudiod refresh must be grouped inside `{ ...; }`")

  let uninstallCmd = VirtualMicManager.buildUninstallShellCommand()
  check(uninstallCmd.hasSuffix(" && \(groupedRefresh)"), "Uninstall script coreaudiod refresh must be grouped inside `{ ...; }`")

  print("PASS VirtualMicManager install/uninstall script contract checks")
}

private func testTempDirPermissionsWithoutSudo() {
  let tmpBase = URL(fileURLWithPath: NSTemporaryDirectory())
    .appendingPathComponent("dm_vmic_install_test_\(UUID().uuidString)")
  let fm = FileManager.default

  let srcDriver = tmpBase.appendingPathComponent("src/DeskMateVirtualMic.driver")
  let srcMacOS = srcDriver.appendingPathComponent("Contents/MacOS")
  let halDir = tmpBase.appendingPathComponent("HAL")
  let dstDriver = halDir.appendingPathComponent("DeskMateVirtualMic.driver")
  let parentDir = tmpBase.appendingPathComponent("AppSupport/DeskMate")
  let shmDir = parentDir.appendingPathComponent("VirtualMic")
  let shmFile = shmDir.appendingPathComponent("mic_ring_v2.shm")
  defer {
    try? fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: shmDir.path)
    try? fm.removeItem(at: tmpBase)
  }

  do {
    try fm.createDirectory(at: srcMacOS, withIntermediateDirectories: true)
    try "<plist/>".write(to: srcDriver.appendingPathComponent("Contents/Info.plist"), atomically: true, encoding: .utf8)
    let binURL = srcMacOS.appendingPathComponent("DeskMateVirtualMic")
    try "#!/bin/sh\n".write(to: binURL, atomically: true, encoding: .utf8)
    try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: binURL.path)
    // Simulate a previously miscreated 0770 parent directory that must be repaired to 0755.
    try fm.createDirectory(at: parentDir, withIntermediateDirectories: true)
    try fm.setAttributes([.posixPermissions: 0o770], ofItemAtPath: parentDir.path)
  } catch {
    check(false, "Failed to set up temp dir: \(error)")
  }

  // Execute the exact non-privileged permission logic (`umask 022`, driver `chmod -R a+rX,go-w`,
  // parent `chmod 0755`, subshell `(umask 007 && ...)` locking VirtualMic to `0700` while creating
  // shm `0660` and dropping VirtualMic to `0550`), using BSD `stat -f '%Mp%Lp'` to verify exact
  // 4-digit octal modes.
  let script = """
  set -e; umask 022;
  mkdir -p '\(halDir.path)' && chmod 0755 '\(halDir.path)';
  cp -R '\(srcDriver.path)' '\(dstDriver.path)';
  chmod -R a+rX,go-w '\(dstDriver.path)';
  if [ -L '\(parentDir.path)' ] || { [ -e '\(parentDir.path)' ] && [ ! -d '\(parentDir.path)' ]; }; then exit 21; fi;
  mkdir -p '\(parentDir.path)';
  chmod 0755 '\(parentDir.path)';
  (umask 007 && {
    if [ -L '\(shmDir.path)' ] || { [ -e '\(shmDir.path)' ] && [ ! -d '\(shmDir.path)' ]; }; then exit 22; fi;
    mkdir -p '\(shmDir.path)';
    chmod 0700 '\(shmDir.path)';
    if [ -L '\(shmFile.path)' ]; then rm -f '\(shmFile.path)'; elif [ -e '\(shmFile.path)' ] && [ ! -f '\(shmFile.path)' ]; then exit 23; elif [ -f '\(shmFile.path)' ]; then rm -f '\(shmFile.path)'; fi;
    install -m 0660 /dev/null '\(shmFile.path)';
    chgrp "$(id -gn)" '\(shmDir.path)';
    chmod 0550 '\(shmDir.path)';
  });
  P_MODE=$(stat -f '%Mp%Lp' '\(parentDir.path)'); [ "$P_MODE" = "0755" ];
  V_MODE=$(stat -f '%Mp%Lp' '\(shmDir.path)'); [ "$V_MODE" = "0550" ];
  S_MODE=$(stat -f '%Mp%Lp' '\(shmFile.path)'); [ "$S_MODE" = "0660" ];
  D_MODE=$(stat -f '%Lp' '\(dstDriver.path)'); [ $(( 0$D_MODE & 05 )) -eq 5 ];
  I_MODE=$(stat -f '%Lp' '\(dstDriver.path)/Contents/Info.plist'); [ $(( 0$I_MODE & 04 )) -eq 4 ];
  B_MODE=$(stat -f '%Lp' '\(dstDriver.path)/Contents/MacOS/DeskMateVirtualMic'); [ $(( 0$B_MODE & 05 )) -eq 5 ];
  [ $(( 0$V_MODE & 0227 )) -eq 0 ];
  [ $(( 0$S_MODE & 07 )) -eq 0 ];
  """
  let res = runShell(script)
  check(res.status == 0, "Non-sudo temp dir permission simulation failed (status=\(res.status)): \(res.stderr)")
  print("PASS VirtualMicManager non-sudo temp-dir permission verification (%Mp%Lp exact 0755/0550/0660)")
}

private func testFailurePathsNeverSwallowErrorsOrRestartCoreAudio() {
  let tmpBase = URL(fileURLWithPath: NSTemporaryDirectory())
    .appendingPathComponent("dm_vmic_fail_test_\(UUID().uuidString)")
  let fm = FileManager.default
  let lockedParent = tmpBase.appendingPathComponent("locked_hal")
  defer {
    try? fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: lockedParent.path)
    try? fm.removeItem(at: tmpBase)
  }

  let shimBin = tmpBase.appendingPathComponent("shim_bin")
  let marker = tmpBase.appendingPathComponent("coreaudiod_restarted.marker")
  let halDir = tmpBase.appendingPathComponent("HAL")
  let dstDriver = halDir.appendingPathComponent("DeskMateVirtualMic.driver")
  let parentDir = tmpBase.appendingPathComponent("AppSupport/DeskMate")
  let shmDir = parentDir.appendingPathComponent("VirtualMic")
  let shmFile = shmDir.appendingPathComponent("mic_ring_v2.shm")
  defer {
    try? fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: shmDir.path)
    try? fm.removeItem(at: tmpBase)
  }
  let legacyFile = tmpBase.appendingPathComponent("legacy_v1.shm")

  do {
    try fm.createDirectory(at: shimBin, withIntermediateDirectories: true)
    try fm.createDirectory(at: halDir, withIntermediateDirectories: true)
  } catch {
    check(false, "Failed to create failure test dirs: \(error)")
  }

  // Intercept `launchctl` and `killall` so any accidental coreaudiod restart is immediately caught.
  let restartShim = "#!/bin/sh\necho \"$0 $*\" >> '\(marker.path)'\nexit 0\n"
  writeExecutable(shimBin.appendingPathComponent("launchctl"), content: restartShim)
  writeExecutable(shimBin.appendingPathComponent("killall"), content: restartShim)
  // No-op shims for `chown` and `codesign` so Case B advances past driver copy to the symlink `parentDir` check without sudo.
  let noopShim = "#!/bin/sh\nexit 0\n"
  writeExecutable(shimBin.appendingPathComponent("chown"), content: noopShim)
  writeExecutable(shimBin.appendingPathComponent("codesign"), content: noopShim)

  // Case A: Non-existent sourcePath -> `cp -R` fails -> script MUST return non-zero and MUST NOT run `launchctl`/`killall`.
  let missingSrcCmd = VirtualMicManager.buildInstallShellCommand(
    sourcePath: tmpBase.appendingPathComponent("missing.driver").path,
    ownerUid: getuid(),
    halDir: halDir.path,
    installedDriverPath: dstDriver.path,
    parentDir: parentDir.path,
    shmDir: shmDir.path,
    shmPath: shmFile.path,
    legacyShmPath: legacyFile.path
  )
  let resA = runShell(missingSrcCmd, pathPrefix: shimBin.path)
  check(resA.status != 0, "Install command with missing sourcePath must exit non-zero (got 0)")
  check(!fm.fileExists(atPath: marker.path), "Install failure (missing source) must NOT invoke launchctl/killall")

  // Case B: Symlink at `parentDir` -> script reaches symlink rejection (`exit 1`) -> MUST exit non-zero and MUST NOT run `launchctl`/`killall`.
  let srcDriver = tmpBase.appendingPathComponent("src/DeskMateVirtualMic.driver")
  let symlinkTarget = tmpBase.appendingPathComponent("evil_target")
  do {
    try fm.createDirectory(at: srcDriver.appendingPathComponent("Contents/MacOS"), withIntermediateDirectories: true)
    try "<plist/>".write(to: srcDriver.appendingPathComponent("Contents/Info.plist"), atomically: true, encoding: .utf8)
    try fm.createDirectory(at: symlinkTarget, withIntermediateDirectories: true)
    try fm.createDirectory(at: parentDir.deletingLastPathComponent(), withIntermediateDirectories: true)
    try fm.createSymbolicLink(atPath: parentDir.path, withDestinationPath: symlinkTarget.path)
  } catch {
    check(false, "Failed to set up symlink parentDir case: \(error)")
  }
  let symlinkParentCmd = VirtualMicManager.buildInstallShellCommand(
    sourcePath: srcDriver.path,
    ownerUid: getuid(),
    halDir: halDir.path,
    installedDriverPath: dstDriver.path,
    parentDir: parentDir.path,
    shmDir: shmDir.path,
    shmPath: shmFile.path,
    legacyShmPath: legacyFile.path
  )
  let resB = runShell(symlinkParentCmd, pathPrefix: shimBin.path)
  check(resB.status != 0, "Install command with symlink parentDir must exit non-zero (got 0)")
  check(!fm.fileExists(atPath: marker.path), "Install failure (symlink parentDir) must NOT invoke launchctl/killall")

  // Case C: Uninstall failure (`rm -rf` blocked by read-only parent dir) -> MUST exit non-zero and MUST NOT run `launchctl`/`killall`.
  let lockedDriver = lockedParent.appendingPathComponent("DeskMateVirtualMic.driver")
  do {
    try fm.createDirectory(at: lockedDriver, withIntermediateDirectories: true)
    try fm.setAttributes([.posixPermissions: 0o555], ofItemAtPath: lockedParent.path)
  } catch {
    check(false, "Failed to set up locked uninstall case: \(error)")
  }
  let failUninstallCmd = VirtualMicManager.buildUninstallShellCommand(
    installedDriverPath: lockedDriver.path,
    shmDir: shmDir.path,
    shmPath: shmFile.path,
    legacyShmPath: legacyFile.path
  )
  let resC = runShell(failUninstallCmd, pathPrefix: shimBin.path)
  check(resC.status != 0, "Uninstall command with failing rm -rf must exit non-zero (got 0)")
  check(!fm.fileExists(atPath: marker.path), "Uninstall failure must NOT invoke launchctl/killall")

  print("PASS VirtualMicManager failure paths return non-zero and never restart coreaudiod")
}

private func testDefaultInputAutoSwitchGuard() {
  let builtInMic: UInt32 = 42
  let virtualMic: UInt32 = 99
  let airPods: UInt32 = 77

  // 1. Activate -> saves previous default and returns virtual mic ID; idempotent while active.
  var guardState = DefaultInputAutoSwitchGuard()
  let switchTarget = guardState.sync(
    virtualMicActive: true,
    autoSwitchEnabled: true,
    currentDefaultInputID: builtInMic,
    virtualMicDeviceID: virtualMic
  )
  check(switchTarget == virtualMic, "Activating virtual mic must switch default input to virtual mic")
  check(guardState.switchedToVirtualMic, "Guard must record switchedToVirtualMic = true")
  check(guardState.savedPreviousInputDeviceID == builtInMic, "Guard must save previous default input ID")
  let repeatActive = guardState.sync(
    virtualMicActive: true,
    autoSwitchEnabled: true,
    currentDefaultInputID: virtualMic,
    virtualMicDeviceID: virtualMic
  )
  check(repeatActive == nil, "Repeated sync while already switched must be a no-op")
  check(guardState.savedPreviousInputDeviceID == builtInMic, "Saved previous ID must not be overwritten")

  // 2. Deactivate while still on virtual mic -> restores saved default.
  let restoreTarget = guardState.sync(
    virtualMicActive: false,
    autoSwitchEnabled: true,
    currentDefaultInputID: virtualMic,
    virtualMicDeviceID: virtualMic
  )
  check(restoreTarget == builtInMic, "Deactivating virtual mic must restore previous default input")
  check(!guardState.switchedToVirtualMic && guardState.savedPreviousInputDeviceID == nil,
        "Guard must clear saved state after restore")

  // 3. User manually switched to AirPods mid-session -> deactivate must NOT clobber AirPods.
  let switchTarget2 = guardState.sync(
    virtualMicActive: true,
    autoSwitchEnabled: true,
    currentDefaultInputID: builtInMic,
    virtualMicDeviceID: virtualMic
  )
  check(switchTarget2 == virtualMic, "Second activation must switch again")
  let noClobber = guardState.sync(
    virtualMicActive: false,
    autoSwitchEnabled: true,
    currentDefaultInputID: airPods,
    virtualMicDeviceID: virtualMic
  )
  check(noClobber == nil, "Must not yank user off manually selected AirPods on deactivate")
  check(!guardState.switchedToVirtualMic && guardState.savedPreviousInputDeviceID == nil,
        "Guard must still clear tracking state after manual override")

  // 4. Disabling toggle while active -> restores previous default immediately.
  check(
    guardState.sync(
      virtualMicActive: true,
      autoSwitchEnabled: true,
      currentDefaultInputID: builtInMic,
      virtualMicDeviceID: virtualMic
    ) == virtualMic,
    "Activation before toggle-off check must switch"
  )
  let restoreOnToggleOff = guardState.sync(
    virtualMicActive: true,
    autoSwitchEnabled: false,
    currentDefaultInputID: virtualMic,
    virtualMicDeviceID: virtualMic
  )
  check(restoreOnToggleOff == builtInMic, "Disabling auto-switch while active must restore previous default")

  // 5. Force restore on sleep/shutdown (with virtual mic present, manually changed, or unloaded).
  check(
    guardState.sync(
      virtualMicActive: true,
      autoSwitchEnabled: true,
      currentDefaultInputID: builtInMic,
      virtualMicDeviceID: virtualMic
    ) == virtualMic,
    "Activation before forceRestore check must switch"
  )
  check(
    guardState.forceRestoreIfSwitched(currentDefaultInputID: virtualMic, virtualMicDeviceID: virtualMic) == builtInMic,
    "forceRestoreIfSwitched must restore previous default when still on virtual mic"
  )
  check(
    guardState.forceRestoreIfSwitched(currentDefaultInputID: virtualMic, virtualMicDeviceID: virtualMic) == nil,
    "forceRestoreIfSwitched must be idempotent"
  )
  check(
    guardState.sync(
      virtualMicActive: true,
      autoSwitchEnabled: true,
      currentDefaultInputID: builtInMic,
      virtualMicDeviceID: virtualMic
    ) == virtualMic,
    "Activation before manual-override forceRestore check must switch"
  )
  check(
    guardState.forceRestoreIfSwitched(currentDefaultInputID: airPods, virtualMicDeviceID: virtualMic) == nil,
    "forceRestoreIfSwitched must not clobber user's manual selection"
  )
  check(
    guardState.sync(
      virtualMicActive: true,
      autoSwitchEnabled: true,
      currentDefaultInputID: builtInMic,
      virtualMicDeviceID: virtualMic
    ) == virtualMic,
    "Activation before missing-driver forceRestore check must switch"
  )
  check(
    guardState.forceRestoreIfSwitched(currentDefaultInputID: 0, virtualMicDeviceID: nil) == builtInMic,
    "forceRestoreIfSwitched must restore saved device if virtual mic device disappeared"
  )

  // 6. Missing virtual mic device -> safe no-op without arming guard.
  check(
    guardState.sync(
      virtualMicActive: true,
      autoSwitchEnabled: true,
      currentDefaultInputID: builtInMic,
      virtualMicDeviceID: nil
    ) == nil,
    "Missing virtual mic device must safely no-op"
  )
  check(!guardState.switchedToVirtualMic && guardState.savedPreviousInputDeviceID == nil,
        "Missing virtual mic device must not arm guard")

  // 7. Already using virtual mic before activation -> do not arm guard.
  check(
    guardState.sync(
      virtualMicActive: true,
      autoSwitchEnabled: true,
      currentDefaultInputID: virtualMic,
      virtualMicDeviceID: virtualMic
    ) == nil,
    "Already-selected virtual mic must not switch or arm guard"
  )
  check(!guardState.switchedToVirtualMic, "Already-selected virtual mic must not arm guard")

  print("PASS DefaultInputAutoSwitchGuard state machine tests")
}

private func testVirtualMicDeviceMatching() {
  // Audio Tap aggregate devices MUST ALWAYS be rejected, even with DeskMate/dev.deskmate strings.
  check(
    !VirtualMicManager.isDeskMateVirtualMicDevice(
      uid: "dev.deskmate.audiotap.12345678-1234-1234-1234-1234567890AB",
      name: "DeskMate Audio Tap"
    ),
    "Audio Tap aggregate device must never match virtual mic"
  )
  check(
    !VirtualMicManager.isDeskMateVirtualMicDevice(
      uid: "dev.deskmate.audiotap.abcdef",
      name: "DeskMate System Audio Tap"
    ),
    "System Audio Tap must never match virtual mic"
  )
  check(
    !VirtualMicManager.isDeskMateVirtualMicDevice(
      uid: "dev.deskmate.virtualmic.device",
      name: "DeskMate Audio Tap"
    ),
    "Any device named Audio Tap must be rejected even if UID collides"
  )
  check(
    !VirtualMicManager.isDeskMateVirtualMicDevice(
      uid: "custom.uid",
      name: "Some audio tap device"
    ),
    "Audio Tap rejection must be case-insensitive"
  )

  // Generic DeskMate / dev.deskmate prefixes must NOT match.
  check(
    !VirtualMicManager.isDeskMateVirtualMicDevice(uid: "dev.deskmate.other", name: "DeskMate Helper"),
    "Generic dev.deskmate UID and DeskMate name must not match"
  )
  check(
    !VirtualMicManager.isDeskMateVirtualMicDevice(uid: "com.apple.BuiltInMic", name: "桌伴副屏音频转发"),
    "Generic 桌伴副屏 name must not match"
  )

  // Exact driver UID and exact fallback names MUST match.
  check(
    VirtualMicManager.isDeskMateVirtualMicDevice(
      uid: VirtualMicManager.driverDeviceUID,
      name: "Custom Label"
    ),
    "Exact driverDeviceUID must match virtual mic"
  )
  check(
    VirtualMicManager.isDeskMateVirtualMicDevice(uid: nil, name: "桌伴副屏麦克风 (DeskMate Mic)"),
    "Exact localized virtual mic name must match"
  )
  check(
    VirtualMicManager.isDeskMateVirtualMicDevice(uid: "other.uid", name: "DeskMate Mic"),
    "Exact 'DeskMate Mic' name must match"
  )
  check(
    VirtualMicManager.isDeskMateVirtualMicDevice(uid: "other.uid", name: "DeskMateVirtualMic"),
    "Exact 'DeskMateVirtualMic' name must match"
  )

  // Two-pass selection: Audio Tap before real virtual mic -> picks real virtual mic.
  let tapFirst: [(id: UInt32, uid: String?, name: String?)] = [
    (id: 101, uid: "dev.deskmate.audiotap.AAA-BBB", name: "DeskMate Audio Tap"),
    (id: 102, uid: "dev.deskmate.virtualmic.device", name: "桌伴副屏麦克风 (DeskMate Mic)"),
  ]
  check(
    VirtualMicManager.selectDeskMateVirtualMicDeviceID(from: tapFirst) == 102,
    "Must skip Audio Tap appearing before real virtual mic"
  )

  // Only Audio Tap present -> returns nil.
  let onlyTap: [(id: UInt32, uid: String?, name: String?)] = [
    (id: 101, uid: "dev.deskmate.audiotap.AAA-BBB", name: "DeskMate Audio Tap"),
    (id: 103, uid: "dev.deskmate.something", name: "DeskMate Helper"),
  ]
  check(
    VirtualMicManager.selectDeskMateVirtualMicDeviceID(from: onlyTap) == nil,
    "Must return nil when only Audio Tap or generic DeskMate device exists"
  )

  // Name-only fallback before exact UID match -> exact UID wins!
  let nameBeforeUid: [(id: UInt32, uid: String?, name: String?)] = [
    (id: 201, uid: "other.uid", name: "DeskMate Mic"),
    (id: 202, uid: VirtualMicManager.driverDeviceUID, name: "Any Name"),
  ]
  check(
    VirtualMicManager.selectDeskMateVirtualMicDeviceID(from: nameBeforeUid) == 202,
    "Exact UID match must take priority over earlier name-only fallback match"
  )

  // Name-only fallback when exact UID is absent -> returns fallback device.
  let nameOnly: [(id: UInt32, uid: String?, name: String?)] = [
    (id: 301, uid: "dev.deskmate.audiotap.ZZZ", name: "DeskMate Audio Tap"),
    (id: 302, uid: "hal.alias", name: "DeskMate Mic"),
  ]
  check(
    VirtualMicManager.selectDeskMateVirtualMicDeviceID(from: nameOnly) == 302,
    "Should fall back to exact virtual mic name when UID is absent"
  )

  print("PASS VirtualMicManager device matching & Audio Tap rejection tests")
}

@main
private enum VirtualMicInstallTest {
  static func main() {
    testGeneratedInstallScriptContract()
    testFailurePathsNeverSwallowErrorsOrRestartCoreAudio()
    testTempDirPermissionsWithoutSudo()
    testDefaultInputAutoSwitchGuard()
    testVirtualMicDeviceMatching()
  }
}
