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
  let cmd = UsbNetHelperManager.buildInstallShellCommand(
    sourceHelperPath: "/Applications/桌伴副屏.app/Contents/Library/Helpers/DeskMateUsbNetHelper",
    sourceLibusbPath: "/Applications/桌伴副屏.app/Contents/Frameworks/libusb-1.0.0.dylib",
    ownerUid: 501,
    initialRoutingMode: .directOnly
  )

  check(cmd.hasPrefix("umask 022 && "), "Install script must begin with `umask 022 && `")
  check(cmd.contains("if [ -L '/Library/Application Support/DeskMate' ]"), "Parent dir must reject symlink")
  check(cmd.contains("if [ -L '/Library/Application Support/DeskMate/UsbNet' ]"), "Support dir must reject symlink")
  check(cmd.contains("if [ -L '/Library/LaunchDaemons/dev.deskmate.usbnet.plist' ]"), "Plist path must reject symlink")
  check(cmd.contains("if [ -L '/Library/Application Support/DeskMate/UsbNet/config.json' ]"), "Config path must reject symlink")

  check(
    cmd.contains("{ xattr -d com.apple.quarantine '/Library/Application Support/DeskMate/UsbNet/DeskMateUsbNetHelper' 2>/dev/null || true; }"),
    "xattr must be grouped inside `{ ...; }`"
  )
  let chownRange = cmd.range(of: "chown root:wheel '/Library/Application Support/DeskMate/UsbNet/DeskMateUsbNetHelper'")
  let chmodRange = cmd.range(of: "chmod 0755 '/Library/Application Support/DeskMate/UsbNet/DeskMateUsbNetHelper'")
  let signRange = cmd.range(of: "codesign --force --sign - '/Library/Application Support/DeskMate/UsbNet/DeskMateUsbNetHelper'")
  check(chownRange != nil && chmodRange != nil && signRange != nil, "Helper chown/chmod/codesign clauses must exist")
  check(chownRange!.lowerBound < chmodRange!.lowerBound && chmodRange!.lowerBound < signRange!.lowerBound,
        "Helper chmod 0755 must run after chown root:wheel and before codesign")

  check(cmd.contains("chown root:wheel '/Library/Application Support/DeskMate/UsbNet/libusb-1.0.0.dylib'"),
        "Bundled libusb must be chowned to root:wheel")
  check(cmd.contains("chmod 0755 '/Library/Application Support/DeskMate/UsbNet/libusb-1.0.0.dylib'"),
        "Bundled libusb must be chmod 0755")

  check(cmd.contains("test \"$(stat -f '%Mp%Lp' '/Library/Application Support/DeskMate')\" = \"0755\""),
        "Must verify parent dir mode 0755 with %Mp%Lp")
  check(cmd.contains("test \"$(stat -f '%Mp%Lp' '/Library/Application Support/DeskMate/UsbNet')\" = \"0755\""),
        "Must verify support dir mode 0755 with %Mp%Lp")
  check(cmd.contains("test \"$(stat -f '%Mp%Lp' '/Library/Application Support/DeskMate/UsbNet/DeskMateUsbNetHelper')\" = \"0755\""),
        "Must verify helper mode 0755 with %Mp%Lp")
  check(cmd.contains("test \"$(stat -f '%Mp%Lp' '/Library/LaunchDaemons/dev.deskmate.usbnet.plist')\" = \"0644\""),
        "Must verify LaunchDaemon plist mode 0644 with %Mp%Lp")

  check(cmd.contains("launchctl bootstrap system '/Library/LaunchDaemons/dev.deskmate.usbnet.plist'"),
        "Must bootstrap LaunchDaemon into system domain")
  check(cmd.contains("<key>RunAtLoad</key>"), "LaunchDaemon plist must set RunAtLoad")
  check(cmd.contains("<key>KeepAlive</key>"), "LaunchDaemon plist must set KeepAlive")
  check(cmd.contains("direct_only"), "Initial config must default to direct_only")

  let uninstallCmd = UsbNetHelperManager.buildUninstallShellCommand()
  check(uninstallCmd.contains("launchctl bootout 'system/dev.deskmate.usbnet'"), "Uninstall must bootout LaunchDaemon")
  check(uninstallCmd.contains("feth[0-9]*"), "Uninstall must strictly match feth[0-9]* when cleaning managed interfaces")
  check(uninstallCmd.contains("rm -f '/Library/LaunchDaemons/dev.deskmate.usbnet.plist'"), "Uninstall must remove plist")
  check(uninstallCmd.contains("rm -f '/Library/Application Support/DeskMate/UsbNet/DeskMateUsbNetHelper'"), "Uninstall must remove helper")

  print("PASS UsbNetHelperManager install/uninstall script contract checks")
}

private func testFailurePathsAndSymlinkRejection() {
  let tmpBase = URL(fileURLWithPath: NSTemporaryDirectory())
    .appendingPathComponent("dm_usbnet_install_test_\(UUID().uuidString)")
  let fm = FileManager.default
  defer { try? fm.removeItem(at: tmpBase) }

  let shimBin = tmpBase.appendingPathComponent("shim_bin")
  let marker = tmpBase.appendingPathComponent("launchctl_called.marker")
  let parentDir = tmpBase.appendingPathComponent("AppSupport/DeskMate")
  let supportDir = parentDir.appendingPathComponent("UsbNet")
  let dstHelper = supportDir.appendingPathComponent("DeskMateUsbNetHelper")
  let dstLibusb = supportDir.appendingPathComponent("libusb-1.0.0.dylib")
  let configFile = supportDir.appendingPathComponent("config.json")
  let socketFile = supportDir.appendingPathComponent("control.sock")
  let plistFile = tmpBase.appendingPathComponent("LaunchDaemons/dev.deskmate.usbnet.plist")

  do {
    try fm.createDirectory(at: shimBin, withIntermediateDirectories: true)
    try fm.createDirectory(at: plistFile.deletingLastPathComponent(), withIntermediateDirectories: true)
  } catch {
    check(false, "Failed to create test directories: \(error)")
  }

  let launchctlShim = "#!/bin/sh\necho \"$0 $*\" >> '\(marker.path)'\nexit 0\n"
  writeExecutable(shimBin.appendingPathComponent("launchctl"), content: launchctlShim)
  let noopShim = "#!/bin/sh\nexit 0\n"
  writeExecutable(shimBin.appendingPathComponent("chown"), content: noopShim)
  writeExecutable(shimBin.appendingPathComponent("codesign"), content: noopShim)

  // Case A: Missing source helper must exit non-zero and never touch launchctl.
  let missingCmd = UsbNetHelperManager.buildInstallShellCommand(
    sourceHelperPath: tmpBase.appendingPathComponent("missing-helper").path,
    ownerUid: getuid(),
    parentDir: parentDir.path,
    supportDir: supportDir.path,
    installedHelperPath: dstHelper.path,
    installedLibusbPath: dstLibusb.path,
    configPath: configFile.path,
    socketPath: socketFile.path,
    launchDaemonPlistPath: plistFile.path
  )
  let resA = runShell(missingCmd, pathPrefix: shimBin.path)
  check(resA.status != 0, "Missing source helper must fail")
  check(!fm.fileExists(atPath: marker.path), "Missing source helper must not call launchctl")

  // Case B: Symlink at parentDir must be rejected before copying or calling launchctl.
  let srcHelper = tmpBase.appendingPathComponent("src/DeskMateUsbNetHelper")
  let evilTarget = tmpBase.appendingPathComponent("evil_target")
  do {
    try fm.createDirectory(at: srcHelper.deletingLastPathComponent(), withIntermediateDirectories: true)
    try fm.createDirectory(at: evilTarget, withIntermediateDirectories: true)
    try fm.createDirectory(at: parentDir.deletingLastPathComponent(), withIntermediateDirectories: true)
    writeExecutable(srcHelper, content: "#!/bin/sh\nexit 0\n")
    try fm.createSymbolicLink(atPath: parentDir.path, withDestinationPath: evilTarget.path)
  } catch {
    check(false, "Failed to set up symlink test: \(error)")
  }

  let symlinkCmd = UsbNetHelperManager.buildInstallShellCommand(
    sourceHelperPath: srcHelper.path,
    ownerUid: getuid(),
    parentDir: parentDir.path,
    supportDir: supportDir.path,
    installedHelperPath: dstHelper.path,
    installedLibusbPath: dstLibusb.path,
    configPath: configFile.path,
    socketPath: socketFile.path,
    launchDaemonPlistPath: plistFile.path
  )
  let resB = runShell(symlinkCmd, pathPrefix: shimBin.path)
  check(resB.status != 0, "Symlink parentDir must fail")
  check(!fm.fileExists(atPath: marker.path), "Symlink parentDir must not call launchctl")

  // Case C: Non-sudo clean install into temp sandbox succeeds with exact 0755 / 0644 permissions.
  try? fm.removeItem(at: parentDir)
  let srcLibusb = tmpBase.appendingPathComponent("src/libusb-1.0.0.dylib")
  writeExecutable(srcLibusb, content: "stub")
  let okCmd = UsbNetHelperManager.buildInstallShellCommand(
    sourceHelperPath: srcHelper.path,
    sourceLibusbPath: srcLibusb.path,
    ownerUid: getuid(),
    parentDir: parentDir.path,
    supportDir: supportDir.path,
    installedHelperPath: dstHelper.path,
    installedLibusbPath: dstLibusb.path,
    configPath: configFile.path,
    socketPath: socketFile.path,
    launchDaemonPlistPath: plistFile.path
  )
  // Rewrite `install -o root -g wheel` since this test runs unprivileged.
  let unprivCmd = okCmd
    .replacingOccurrences(of: "-o root -g wheel ", with: "")
  let resC = runShell(unprivCmd, pathPrefix: shimBin.path)
  check(resC.status == 0, "Temp sandbox install failed (status=\(resC.status)): \(resC.stderr)")
  check(fm.fileExists(atPath: dstHelper.path), "Helper should be copied")
  check(fm.fileExists(atPath: dstLibusb.path), "libusb should be copied")
  check(fm.fileExists(atPath: configFile.path), "config.json should be created")
  check(fm.fileExists(atPath: plistFile.path), "LaunchDaemon plist should be created")

  let cfgText = (try? String(contentsOf: configFile, encoding: .utf8)) ?? ""
  check(cfgText.contains("\"routingMode\":\"direct_only\""), "Default config must be direct_only")

  // Case D: Uninstall cleans up helper, libusb, config, plist, and empty dir.
  let uninstallCmd = UsbNetHelperManager.buildUninstallShellCommand(
    supportDir: supportDir.path,
    installedHelperPath: dstHelper.path,
    installedLibusbPath: dstLibusb.path,
    configPath: configFile.path,
    socketPath: socketFile.path,
    managedInterfacesPath: supportDir.appendingPathComponent("managed_interfaces.txt").path,
    launchDaemonPlistPath: plistFile.path
  )
  let resD = runShell(uninstallCmd, pathPrefix: shimBin.path)
  check(resD.status == 0, "Temp sandbox uninstall failed: \(resD.stderr)")
  check(!fm.fileExists(atPath: dstHelper.path), "Helper should be removed")
  check(!fm.fileExists(atPath: dstLibusb.path), "libusb should be removed")
  check(!fm.fileExists(atPath: plistFile.path), "plist should be removed")
  check(!fm.fileExists(atPath: supportDir.path), "empty supportDir should be removed")

  print("PASS UsbNetHelperManager temp sandbox install/uninstall & failure path checks")
}

private func testIpcConfigPersistenceDecoding() {
  // Backward compatibility: older helper omitting configPersisted defaults to persisted=true.
  let legacyJson = """
  {"ok":true,"version":"1.0.2","build":3,"running":true,"enabled":true,"routingMode":"direct_only","tetherKitConflict":false,"conflictProcess":"","statusMessage":"等待 RNDIS 设备接入","lastError":"","rxBytes":0,"txBytes":0,"activeInterfaces":[]}
  """
  switch UsbNetHelperClient.decodeIpcResponse(Data(legacyJson.utf8)) {
  case .success(let state):
    check(state.configPersisted, "Legacy IPC reply must default configPersisted to true")
    check(state.configPersistError.isEmpty, "Legacy IPC reply must default configPersistError to empty")
    check(state.lastError == nil, "Legacy IPC reply with empty lastError must keep nil")
  case .failure(let error):
    check(false, "Legacy IPC reply should decode cleanly: \(error)")
  }

  // set_config persistence failure: ok=false with live snapshot preserved.
  let failJson = """
  {"ok":false,"error":"failed to replace config: Is a directory","version":"1.0.2","build":3,"running":true,"enabled":false,"routingMode":"share_internet","configPersisted":false,"configPersistError":"failed to replace config: Is a directory","tetherKitConflict":false,"conflictProcess":"","statusMessage":"已暂停（配置未写入磁盘，重启后将恢复，请重试）","lastError":"配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置）：failed to replace config: Is a directory","rxBytes":10,"txBytes":20,"activeInterfaces":[]}
  """
  switch UsbNetHelperClient.decodeIpcResponse(Data(failJson.utf8)) {
  case .success:
    check(false, "set_config persistence failure must not return .success")
  case .failure(let error):
    guard case UsbNetHelperError.configPersistFailed(let message, let state) = error else {
      check(false, "Expected configPersistFailed error, got \(error)")
      return
    }
    check(message.contains("Is a directory"), "Expected concrete persist error message, got: \(message)")
    check(state.running, "Live snapshot running state must be preserved")
    check(state.enabled == false, "Applied in-memory enabled state must be preserved")
    check(state.routingMode == .shareInternet, "Applied in-memory routingMode must be preserved")
    check(!state.configPersisted, "configPersisted must be false")
    check(state.configPersistError.contains("Is a directory"), "configPersistError must be populated")
    check(state.lastError?.contains("写入磁盘失败") == true, "lastError must surface persistence failure")
  }

  // Status poll while unpersisted: ok=true with configPersisted=false.
  let statusUnpersistedJson = """
  {"ok":true,"version":"1.0.2","build":3,"running":true,"enabled":false,"routingMode":"share_internet","configPersisted":false,"configPersistError":"permission denied","tetherKitConflict":false,"conflictProcess":"","statusMessage":"已暂停（配置未写入磁盘，重启后将恢复，请重试）","lastError":"","rxBytes":0,"txBytes":0,"activeInterfaces":[]}
  """
  switch UsbNetHelperClient.decodeIpcResponse(Data(statusUnpersistedJson.utf8)) {
  case .success(let state):
    check(!state.configPersisted, "Status reply must keep configPersisted=false")
    check(state.configPersistError == "permission denied", "Status reply must keep configPersistError")
    check(state.lastError?.contains("permission denied") == true, "Status reply must synthesize lastError when unpersisted")
  case .failure(let error):
    check(false, "Status reply with ok=true should decode as .success: \(error)")
  }

  print("PASS UsbNetHelperClient IPC config persistence decoding checks")
}

@main
private enum UsbNetHelperInstallTest {
  static func main() {
    testGeneratedInstallScriptContract()
    testFailurePathsAndSymlinkRejection()
    testIpcConfigPersistenceDecoding()
  }
}
