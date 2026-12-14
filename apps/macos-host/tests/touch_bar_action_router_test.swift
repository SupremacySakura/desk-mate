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

@main
struct TouchBarActionRouterTestMain {
    static func main() {
        testTouchBarActionRouterCoversAllKnownKinds()
        testTouchBarActionRouterRejectsUnknownKinds()
        if failures != 0 {
            exit(1)
        }
        print("all TouchBarActionRouter tests passed")
    }
}
