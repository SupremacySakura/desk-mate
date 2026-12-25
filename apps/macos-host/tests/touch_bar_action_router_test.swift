import Foundation

private var failures = 0

private func check(_ condition: Bool, _ message: String, file: String = #file, line: Int = #line) {
    if !condition {
        fputs("\(file):\(line): CHECK failed: \(message)\n", stderr)
        failures += 1
    }
}

private func testTouchBarActionRouterCoversAllKnownKinds() {
    check(TouchBarActionRouter.parse(kind: 1, param: 65, payload: "") == .setVolume(65), "kind 1 -> setVolume")
    check(TouchBarActionRouter.parse(kind: 2, param: 80, payload: "") == .setBrightness(80), "kind 2 -> setBrightness")
    check(TouchBarActionRouter.parse(kind: 3, param: 0, payload: "") == .toggleMute, "kind 3 -> toggleMute")
    check(TouchBarActionRouter.parse(kind: 4, param: 0, payload: "") == .playPause, "kind 4 -> playPause")
    check(TouchBarActionRouter.parse(kind: 5, param: 0, payload: "") == .nextTrack, "kind 5 -> nextTrack")
    check(TouchBarActionRouter.parse(kind: 6, param: 0, payload: "") == .prevTrack, "kind 6 -> prevTrack")
    check(TouchBarActionRouter.parse(kind: 7, param: 12345, payload: "") == .seekMs(12345), "kind 7 -> seekMs")
    check(TouchBarActionRouter.parse(kind: 7, param: -50, payload: "") == .seekMs(0), "kind 7 negative clamps to 0")
    check(TouchBarActionRouter.parse(kind: 8, param: 0, payload: "hello") == .writeClipboard("hello"), "kind 8 -> writeClipboard")
    check(TouchBarActionRouter.parse(kind: 9, param: 0, payload: "") == .cycleInputMethod, "kind 9 -> cycleInputMethod")
    check(TouchBarActionRouter.parse(kind: 10, param: 0, payload: "") == .lockScreen, "kind 10 -> lockScreen")
    check(TouchBarActionRouter.parse(kind: 11, param: 0, payload: "") == .screenshot, "kind 11 -> screenshot")
}

private func testTouchBarActionRouterRejectsUnknownKinds() {
    check(TouchBarActionRouter.parse(kind: 0, param: 0, payload: "") == nil, "kind 0 -> nil")
    check(TouchBarActionRouter.parse(kind: 12, param: 0, payload: "") == nil, "kind 12 -> nil")
    check(TouchBarActionRouter.parse(kind: 255, param: 0, payload: "") == nil, "kind 255 -> nil")
}

private func testTouchBarActionPolicyGating() {
    let allowAll = TouchBarLinkPolicy(
        allowInput: true,
        allowClipboardWrite: true,
        isLocked: false,
        isLanSilenced: false
    )
    let inputDenied = TouchBarLinkPolicy(
        allowInput: false,
        allowClipboardWrite: true,
        isLocked: false,
        isLanSilenced: false
    )
    let clipboardDenied = TouchBarLinkPolicy(
        allowInput: true,
        allowClipboardWrite: false,
        isLocked: false,
        isLanSilenced: false
    )
    let locked = TouchBarLinkPolicy(
        allowInput: true,
        allowClipboardWrite: true,
        isLocked: true,
        isLanSilenced: false
    )
    let silenced = TouchBarLinkPolicy(
        allowInput: true,
        allowClipboardWrite: true,
        isLocked: false,
        isLanSilenced: true
    )

    let inputActions: [TouchBarAction] = [
        .setVolume(50),
        .setBrightness(60),
        .toggleMute,
        .playPause,
        .nextTrack,
        .prevTrack,
        .seekMs(1000),
        .cycleInputMethod,
        .lockScreen,
        .screenshot
    ]
    let clipAction = TouchBarAction.writeClipboard("secret")

    for action in inputActions {
        check(TouchBarActionRouter.isAllowed(action, policy: allowAll), "\(action) allowed under allowAll")
        check(!TouchBarActionRouter.isAllowed(action, policy: inputDenied), "\(action) blocked when allowInput=false")
        check(TouchBarActionRouter.isAllowed(action, policy: clipboardDenied), "\(action) unaffected by allowClipboardWrite=false")
        check(!TouchBarActionRouter.isAllowed(action, policy: locked), "\(action) blocked when isLocked=true")
        check(!TouchBarActionRouter.isAllowed(action, policy: silenced), "\(action) blocked when isLanSilenced=true")
        check(!TouchBarActionRouter.isAllowed(action, policy: .denyAll), "\(action) blocked under denyAll")
    }

    check(TouchBarActionRouter.isAllowed(clipAction, policy: allowAll), "writeClipboard allowed under allowAll")
    check(TouchBarActionRouter.isAllowed(clipAction, policy: inputDenied), "writeClipboard allowed when allowInput=false & allowClipboardWrite=true")
    check(!TouchBarActionRouter.isAllowed(clipAction, policy: clipboardDenied), "writeClipboard blocked when allowClipboardWrite=false")
    check(!TouchBarActionRouter.isAllowed(clipAction, policy: locked), "writeClipboard blocked when isLocked=true")
    check(!TouchBarActionRouter.isAllowed(clipAction, policy: silenced), "writeClipboard blocked when isLanSilenced=true")
    check(!TouchBarActionRouter.isAllowed(clipAction, policy: .denyAll), "writeClipboard blocked under denyAll")
}

private func testTouchBarClampedMillis() {
    check(TouchBarActionRouter.clampedMillis(.nan) == 0, "NaN -> 0")
    check(TouchBarActionRouter.clampedMillis(.infinity) == 0, "+Inf -> 0")
    check(TouchBarActionRouter.clampedMillis(-.infinity) == 0, "-Inf -> 0")
    check(TouchBarActionRouter.clampedMillis(-12.5) == 0, "negative -> 0")
    check(TouchBarActionRouter.clampedMillis(0.0) == 0, "zero -> 0")
    check(TouchBarActionRouter.clampedMillis(12.345) == 12345, "12.345s -> 12345ms")
    check(TouchBarActionRouter.clampedMillis(1e20) == UInt32.max, "huge finite -> UInt32.max")
}

@main
struct TouchBarActionRouterTestMain {
    static func main() {
        testTouchBarActionRouterCoversAllKnownKinds()
        testTouchBarActionRouterRejectsUnknownKinds()
        testTouchBarActionPolicyGating()
        testTouchBarClampedMillis()
        if failures != 0 {
            exit(1)
        }
        print("all TouchBarActionRouter tests passed")
    }
}
