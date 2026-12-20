import AppKit
import CoreGraphics
import Foundation

// Stub DisplayInventory required by LiveTouchInputSink.swift
enum DisplayInventory {
    static func onlineDisplayIDs() -> [UInt32] { [] }
}

private var failures = 0

private func check(_ condition: Bool, _ message: String, file: String = #file, line: Int = #line) {
    if !condition {
        fputs("\(file):\(line): CHECK failed: \(message)\n", stderr)
        failures += 1
    }
}

private func assertNoSplitSurrogates(_ chunks: [[UniChar]], original: String) {
    var rebuilt: [UniChar] = []
    for (idx, chunk) in chunks.enumerated() {
        check(!chunk.isEmpty, "chunk \(idx) must not be empty")
        check(chunk.count <= 20, "chunk \(idx) exceeds 20 UTF-16 code units: \(chunk.count)")
        if let first = chunk.first {
            check(!(0xDC00...0xDFFF).contains(first), "chunk \(idx) starts with lone low surrogate")
        }
        if let last = chunk.last {
            check(!(0xD800...0xDBFF).contains(last), "chunk \(idx) ends with lone high surrogate")
        }
        rebuilt.append(contentsOf: chunk)
    }
    check(rebuilt == Array(original.utf16), "rebuilt UTF-16 must equal original for '\(original)'")
}

private func testEmptyAndAscii() {
    check(TouchInputEngine.splitUtf16Chunks("").isEmpty, "empty string produces no chunks")
    let short = "Hello"
    let shortChunks = TouchInputEngine.splitUtf16Chunks(short)
    check(shortChunks.count == 1, "short ASCII fits in 1 chunk")
    assertNoSplitSurrogates(shortChunks, original: short)

    let longAscii = String(repeating: "a", count: 45)
    let longChunks = TouchInputEngine.splitUtf16Chunks(longAscii)
    check(longChunks.count == 3, "45 ASCII chars split into 3 chunks")
    assertNoSplitSurrogates(longChunks, original: longAscii)
}

private func testChineseLongSentence() {
    let chinese = "这是一段超过二十个汉字的中文长句用于验证原生直写分片逻辑完全正常"
    let chunks = TouchInputEngine.splitUtf16Chunks(chinese)
    check(chunks.count == 2, "chinese sentence > 20 code units splits into 2 chunks")
    assertNoSplitSurrogates(chunks, original: chinese)
}

private func testEmojiSurrogateBoundaryNotSplit() {
    // 19 ASCII units + 1 emoji (2 UTF-16 units: 0xD83D, 0xDE80) + trailing ASCII.
    // Index 19 is the high surrogate — must NOT be cut at boundary 20.
    let text = String(repeating: "x", count: 19) + "🚀end"
    let chunks = TouchInputEngine.splitUtf16Chunks(text)
    check(chunks.count == 2, "boundary emoji splits into 2 chunks")
    check(chunks[0].count == 19, "chunk 0 stops before boundary high surrogate, got \(chunks[0].count)")
    check(chunks[1].count == 5, "chunk 1 starts with full surrogate pair + 'end', got \(chunks[1].count)")
    check(chunks[1][0] == 0xD83D && chunks[1][1] == 0xDE80, "rocket surrogate pair stays intact")
    assertNoSplitSurrogates(chunks, original: text)

    // Consecutive emojis across multiple boundaries.
    let emojiStream = String(repeating: "🚀🎉🔥🌟✨", count: 6)
    let emojiChunks = TouchInputEngine.splitUtf16Chunks(emojiStream)
    check(emojiChunks.count >= 3, "emoji stream spans multiple chunks")
    assertNoSplitSurrogates(emojiChunks, original: emojiStream)
}

@main
struct TextInputTestMain {
    static func main() {
        testEmptyAndAscii()
        testChineseLongSentence()
        testEmojiSurrogateBoundaryNotSplit()
        if failures != 0 {
            exit(1)
        }
        print("all text input chunking tests passed")
    }
}
