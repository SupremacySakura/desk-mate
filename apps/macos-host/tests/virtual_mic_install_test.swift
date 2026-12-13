import Foundation

private func check(_ condition: Bool, _ message: String) {
  if !condition {
    fputs("FAIL: \(message)\n", stderr)
    exit(1)
  }
}

private func runShell(_ script: String) -> (status: Int32, stdout: String, stderr: String) {
  let process = Process()
  process.executableURL = URL(fileURLWithPath: "/bin/sh")
  process.arguments = ["-c", script]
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

  // 3. Driver bundle permissions `chmod -R a+rX,go-w` after `chown -R root:wheel` and before `codesign`.
  let chownRange = cmd.range(of: "chown -R root:wheel '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver'")
  let chmodRange = cmd.range(of: "chmod -R a+rX,go-w '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver'")
  let codesignRange = cmd.range(of: "codesign --force --sign - '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver'")
  check(chownRange != nil && chmodRange != nil && codesignRange != nil, "Driver chown/chmod/codesign clauses must exist")
  check(chownRange!.lowerBound < chmodRange!.lowerBound && chmodRange!.lowerBound < codesignRange!.lowerBound,
        "Driver `chmod -R a+rX,go-w` must run after `chown -R root:wheel` and before `codesign`")

  // 4. Parent directory `/Library/Application Support/DeskMate` symlink rejection + 0755 root:wheel enforcement.
  check(cmd.contains("if [ -L '/Library/Application Support/DeskMate' ]"), "Parent dir must reject symlink")
  check(cmd.contains("install -d -m 0755 -o root -g wheel '/Library/Application Support/DeskMate'"), "Parent dir must create with 0755 root:wheel")
  check(cmd.contains("chown root:wheel '/Library/Application Support/DeskMate' && chmod 0755 '/Library/Application Support/DeskMate'"), "Existing parent dir must enforce 0755 root:wheel")

  // 5. Inner VirtualMic dir (2770) & SHM file (0660) with `_coreaudiod` group and no hardcoded GID 202.
  check(cmd.contains("chown 501:_coreaudiod '/Library/Application Support/DeskMate/VirtualMic'"), "VirtualMic dir must use ownerUid:_coreaudiod")
  check(cmd.contains("chmod 2770 '/Library/Application Support/DeskMate/VirtualMic'"), "VirtualMic dir must enforce 2770")
  check(cmd.contains("install -m 0660 -o 501 -g _coreaudiod /dev/null '/Library/Application Support/DeskMate/VirtualMic/mic_ring_v2.shm'"),
        "SHM pre-creation must use install -m 0660 -o ownerUid -g _coreaudiod")
  check(cmd.contains("chmod 0660 '/Library/Application Support/DeskMate/VirtualMic/mic_ring_v2.shm'"), "SHM must enforce 0660")
  check(cmd.contains("test \"$(stat -f '%u %Sg %Lp' '/Library/Application Support/DeskMate/VirtualMic')\" = \"501 _coreaudiod 2770\""),
        "End check must verify VirtualMic uid/_coreaudiod/2770")
  check(cmd.contains("test \"$(stat -f '%l %u %Sg %Lp' '/Library/Application Support/DeskMate/VirtualMic/mic_ring_v2.shm')\" = \"1 501 _coreaudiod 660\""),
        "End check must verify SHM nlink/uid/_coreaudiod/660")
  check(!cmd.contains(" 202 "), "End check must not hardcode GID 202")

  // 6. End-of-script checks for parent 755 and driver/Info.plist other read/exec bits.
  check(cmd.contains("test \"$(stat -f '%Lp' '/Library/Application Support/DeskMate')\" = \"755\""), "End check must require parent mode 755")
  check(cmd.contains("test $(( 0$(stat -f '%Lp' '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver') & 05 )) -eq 5"),
        "End check must verify driver dir other read+exec bits")
  check(cmd.contains("test $(( 0$(stat -f '%Lp' '/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver/Contents/Info.plist') & 04 )) -eq 4"),
        "End check must verify Info.plist other read bit")

  // 7. Legacy /tmp cleanup (non-symlink) and coreaudiod refresh preserved.
  check(cmd.contains("/tmp/deskmate_virtual_mic_v1.shm"), "Legacy /tmp shm cleanup must be preserved")
  check(cmd.contains("com.apple.audio.coreaudiod") && cmd.contains("killall coreaudiod"), "coreaudiod refresh must be preserved")

  print("PASS VirtualMicManager install script contract checks")
}

private func testTempDirPermissionsWithoutSudo() {
  let tmpBase = URL(fileURLWithPath: NSTemporaryDirectory())
    .appendingPathComponent("dm_vmic_install_test_\(UUID().uuidString)")
  let fm = FileManager.default
  defer { try? fm.removeItem(at: tmpBase) }

  let srcDriver = tmpBase.appendingPathComponent("src/DeskMateVirtualMic.driver")
  let srcMacOS = srcDriver.appendingPathComponent("Contents/MacOS")
  let halDir = tmpBase.appendingPathComponent("HAL")
  let dstDriver = halDir.appendingPathComponent("DeskMateVirtualMic.driver")
  let parentDir = tmpBase.appendingPathComponent("AppSupport/DeskMate")
  let shmDir = parentDir.appendingPathComponent("VirtualMic")
  let shmFile = shmDir.appendingPathComponent("mic_ring_v2.shm")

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
  // parent `chmod 0755`, subshell `(umask 007 && ...)` for VirtualMic `2770` and shm `0660`).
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
    chmod 2770 '\(shmDir.path)';
    if [ -L '\(shmFile.path)' ] || { [ -e '\(shmFile.path)' ] && [ ! -f '\(shmFile.path)' ]; }; then exit 23; fi;
    if [ ! -e '\(shmFile.path)' ]; then install -m 0660 /dev/null '\(shmFile.path)'; fi;
    chmod 0660 '\(shmFile.path)';
  });
  P_MODE=$(stat -f '%Lp' '\(parentDir.path)'); [ "$P_MODE" = "755" ];
  V_MODE=$(stat -f '%Lp' '\(shmDir.path)'); [ "$V_MODE" = "2770" ] || [ "$V_MODE" = "770" ];
  S_MODE=$(stat -f '%Lp' '\(shmFile.path)'); [ "$S_MODE" = "660" ];
  D_MODE=$(stat -f '%Lp' '\(dstDriver.path)'); [ $(( 0$D_MODE & 05 )) -eq 5 ];
  I_MODE=$(stat -f '%Lp' '\(dstDriver.path)/Contents/Info.plist'); [ $(( 0$I_MODE & 04 )) -eq 4 ];
  B_MODE=$(stat -f '%Lp' '\(dstDriver.path)/Contents/MacOS/DeskMateVirtualMic'); [ $(( 0$B_MODE & 05 )) -eq 5 ];
  [ $(( 0$V_MODE & 07 )) -eq 0 ];
  [ $(( 0$S_MODE & 07 )) -eq 0 ];
  """
  let res = runShell(script)
  check(res.status == 0, "Non-sudo temp dir permission simulation failed (status=\(res.status)): \(res.stderr)")
  print("PASS VirtualMicManager non-sudo temp-dir permission verification")
}

@main
private enum VirtualMicInstallTest {
  static func main() {
    testGeneratedInstallScriptContract()
    testTempDirPermissionsWithoutSudo()
  }
}
