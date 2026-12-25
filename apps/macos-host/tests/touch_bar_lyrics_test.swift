import Foundation

private var failures = 0

private func check(_ condition: Bool, _ message: String, file: String = #file, line: Int = #line) {
    if !condition {
        fputs("\(file):\(line): CHECK failed: \(message)\n", stderr)
        failures += 1
    }
}

private func testParseRawLrcExtremeOffsets() {
    let service = TouchBarLyricsService()
    let negLrc = "[offset:-5000000000]\n[00:10.00]Hello\n[01:00.50]World\n"
    let negParsed = service.parseRawLrc(negLrc)
    check(negParsed.count == 2, "negative huge offset parses 2 lines")
    check(negParsed[0].0 == 3_610_000, "offset clamped to -3_600_000 ms (got \(negParsed[0].0))")

    let posLrc = "[offset:5000000000]\n[00:10.00]Hello\n[01:00.50]World\n"
    let posParsed = service.parseRawLrc(posLrc)
    check(posParsed.count == 2, "positive huge offset parses 2 lines")
    check(posParsed[0].0 == 0 && posParsed[1].0 == 0, "positive huge offset clamps adjusted timestamp to 0")

    let overflowOffset = "[offset:999999999999999999999999999]\n[00:05.00]Line\n"
    let overflowParsed = service.parseRawLrc(overflowOffset)
    check(overflowParsed.count == 1 && overflowParsed[0].0 == 5_000, "unparseable huge offset falls back safely to 0")
}

private func testCoverArtURLAllowlist() {
    let netEaseHttp = TouchBarLyricsService.validateCoverArtURL("http://p1.music.126.net/abc/123.jpg?param=128y128")
    check(netEaseHttp?.scheme == "https" && netEaseHttp?.host == "p1.music.126.net", "upgrades NetEase http cover URL to https")

    let netEaseRoot = TouchBarLyricsService.validateCoverArtURL("https://music.126.net/cover.jpg")
    check(netEaseRoot != nil, "accepts https://music.126.net")

    let qqHttps = TouchBarLyricsService.validateCoverArtURL("https://y.gtimg.cn/music/photo_new/T002R150x150M000abc.jpg")
    check(qqHttps != nil, "accepts https://y.gtimg.cn")

    check(TouchBarLyricsService.validateCoverArtURL("http://y.gtimg.cn/music/photo_new/abc.jpg") == nil, "rejects http://y.gtimg.cn")
    check(TouchBarLyricsService.validateCoverArtURL("https://evil.example/cover.jpg") == nil, "rejects non-allowlisted host")
    check(TouchBarLyricsService.validateCoverArtURL("https://music.126.net.evil.example/cover.jpg") == nil, "rejects suffix-spoofed host")
    check(TouchBarLyricsService.validateCoverArtURL("http://127.0.0.1:8080/internal") == nil, "rejects loopback SSRF URL")
    check(TouchBarLyricsService.validateCoverArtURL("file:///etc/passwd") == nil, "rejects file:// URL")
    check(TouchBarLyricsService.validateCoverArtURL("https://user:pass@p1.music.126.net/cover.jpg") == nil, "rejects userinfo URL")
}

private func testQQAlbumMidValidation() {
    check(TouchBarLyricsService.sanitizeQQAlbumMid("003RLebC1aeL3i") == "003RLebC1aeL3i", "accepts valid alphanumeric albummid")
    check(TouchBarLyricsService.sanitizeQQAlbumMid("abc_123-XYZ") == "abc_123-XYZ", "accepts underscore and hyphen")
    check(TouchBarLyricsService.sanitizeQQAlbumMid("../etc/passwd") == nil, "rejects path traversal")
    check(TouchBarLyricsService.sanitizeQQAlbumMid("abc/def") == nil, "rejects slash")
    check(TouchBarLyricsService.sanitizeQQAlbumMid("abc?foo=bar") == nil, "rejects query injection")
    check(TouchBarLyricsService.sanitizeQQAlbumMid("abc#frag") == nil, "rejects fragment injection")
    check(TouchBarLyricsService.sanitizeQQAlbumMid("") == nil, "rejects empty")
    check(TouchBarLyricsService.sanitizeQQAlbumMid(String(repeating: "a", count: 65)) == nil, "rejects oversized albummid")
}

@main
struct TouchBarLyricsTestMain {
    static func main() {
        testParseRawLrcExtremeOffsets()
        testCoverArtURLAllowlist()
        testQQAlbumMidValidation()
        if failures != 0 {
            exit(1)
        }
        print("PASS TouchBarLyricsService hardening tests")
    }
}
