#!/usr/bin/env swift
// Generates the Retina (2x) DMG window background image for DeskMate macOS releases.
// Logical window size: 660x420 pt (1320x840 px @ 144 DPI).

import AppKit
import CoreGraphics
import Foundation

let outPath: String = CommandLine.arguments.dropFirst().first
    ?? "apps/macos-host/Resources/dmg-background.png"

let width = 660
let height = 420
let scale = 2

guard let rep = NSBitmapImageRep(
    bitmapDataPlanes: nil,
    pixelsWide: width * scale,
    pixelsHigh: height * scale,
    bitsPerSample: 8,
    samplesPerPixel: 4,
    hasAlpha: true,
    isPlanar: false,
    colorSpaceName: .deviceRGB,
    bytesPerRow: 0,
    bitsPerPixel: 0
) else {
    fputs("error: failed to allocate bitmap\n", stderr)
    exit(1)
}
rep.size = NSSize(width: width, height: height)

NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)

let canvasColor = NSColor(srgbRed: 0.953, green: 0.957, blue: 0.965, alpha: 1.0)
let surfaceColor = NSColor(srgbRed: 1.0, green: 1.0, blue: 1.0, alpha: 1.0)
let slotFillColor = NSColor(srgbRed: 0.969, green: 0.973, blue: 0.980, alpha: 1.0)
let hairlineColor = NSColor(srgbRed: 0.902, green: 0.906, blue: 0.925, alpha: 1.0)
let accentColor = NSColor(srgbRed: 0.180, green: 0.482, blue: 1.0, alpha: 1.0)
let accentSoft = NSColor(srgbRed: 0.922, green: 0.953, blue: 1.0, alpha: 1.0)
let accentBorder = NSColor(srgbRed: 0.780, green: 0.875, blue: 1.0, alpha: 1.0)
let inkColor = NSColor(srgbRed: 0.106, green: 0.110, blue: 0.133, alpha: 1.0)
let secondaryColor = NSColor(srgbRed: 0.373, green: 0.380, blue: 0.420, alpha: 1.0)

canvasColor.setFill()
NSRect(x: 0, y: 0, width: width, height: height).fill()

// Top card: drag app -> Applications
let mainCard = NSBezierPath(roundedRect: NSRect(x: 32, y: 158, width: 596, height: 230), xRadius: 20, yRadius: 20)
surfaceColor.setFill()
mainCard.fill()
hairlineColor.setStroke()
mainCard.lineWidth = 1.0
mainCard.stroke()

let titleAttr: [NSAttributedString.Key: Any] = [
    .font: NSFont(name: "PingFangSC-Semibold", size: 15) ?? NSFont.systemFont(ofSize: 15, weight: .semibold),
    .foregroundColor: inkColor
]
let subAttr: [NSAttributedString.Key: Any] = [
    .font: NSFont(name: "PingFangSC-Regular", size: 12) ?? NSFont.systemFont(ofSize: 12),
    .foregroundColor: secondaryColor
]
let titleStr = "拖入「应用程序」完成安装"
let subStr = "桌伴副屏 DeskMate · 已内置 libusb，无需 Xcode 或额外配置"
let titleSize = titleStr.size(withAttributes: titleAttr)
let subSize = subStr.size(withAttributes: subAttr)
titleStr.draw(at: NSPoint(x: (CGFloat(width) - titleSize.width) / 2, y: 352), withAttributes: titleAttr)
subStr.draw(at: NSPoint(x: (CGFloat(width) - subSize.width) / 2, y: 330), withAttributes: subAttr)

// Icon pedestals centered on Finder (180, 175) and (480, 175) -> AppKit y = 420 - 175 = 245
for cx in [180.0, 480.0] {
    let slot = NSBezierPath(roundedRect: NSRect(x: cx - 58, y: 184, width: 116, height: 116), xRadius: 18, yRadius: 18)
    slotFillColor.setFill()
    slot.fill()
    hairlineColor.setStroke()
    slot.lineWidth = 1.0
    slot.stroke()
}

// Center arrow pill
let arrowY: CGFloat = 248
let arrowCircle = NSBezierPath(ovalIn: NSRect(x: 306, y: arrowY - 24, width: 48, height: 48))
accentSoft.setFill()
arrowCircle.fill()
accentBorder.setStroke()
arrowCircle.lineWidth = 1.2
arrowCircle.stroke()

let arrowPath = NSBezierPath()
arrowPath.move(to: NSPoint(x: 319, y: arrowY))
arrowPath.line(to: NSPoint(x: 341, y: arrowY))
arrowPath.move(to: NSPoint(x: 334, y: arrowY + 7))
arrowPath.line(to: NSPoint(x: 341, y: arrowY))
arrowPath.line(to: NSPoint(x: 334, y: arrowY - 7))
arrowPath.lineCapStyle = .round
arrowPath.lineJoinStyle = .round
arrowPath.lineWidth = 2.2
accentColor.setStroke()
arrowPath.stroke()

// Bottom-left icon slot for 首次打开说明.txt at Finder (116, 335) -> AppKit y = 85
let docSlot = NSBezierPath(roundedRect: NSRect(x: 32, y: 26, width: 168, height: 116), xRadius: 16, yRadius: 16)
surfaceColor.setFill()
docSlot.fill()
hairlineColor.setStroke()
docSlot.lineWidth = 1.0
docSlot.stroke()

// Bottom-right Gatekeeper guidance card
let tipCard = NSBezierPath(roundedRect: NSRect(x: 214, y: 26, width: 414, height: 116), xRadius: 16, yRadius: 16)
surfaceColor.setFill()
tipCard.fill()
hairlineColor.setStroke()
tipCard.lineWidth = 1.0
tipCard.stroke()

let tipHeadAttr: [NSAttributedString.Key: Any] = [
    .font: NSFont(name: "PingFangSC-Semibold", size: 12.5) ?? NSFont.systemFont(ofSize: 12.5, weight: .semibold),
    .foregroundColor: inkColor
]
let tipBodyAttr: [NSAttributedString.Key: Any] = [
    .font: NSFont(name: "PingFangSC-Regular", size: 11.5) ?? NSFont.systemFont(ofSize: 11.5),
    .foregroundColor: secondaryColor
]
"首次打开若提示「已损坏 / 无法验证开发者」".draw(at: NSPoint(x: 232, y: 113), withAttributes: tipHeadAttr)
"拖入后在终端执行一次解除隔离（也可右键 → 打开，详情见左侧说明）：".draw(at: NSPoint(x: 232, y: 90), withAttributes: tipBodyAttr)

let cmdBox = NSBezierPath(roundedRect: NSRect(x: 232, y: 42, width: 378, height: 34), xRadius: 10, yRadius: 10)
accentSoft.setFill()
cmdBox.fill()
accentBorder.setStroke()
cmdBox.lineWidth = 1.0
cmdBox.stroke()

let monoAttr: [NSAttributedString.Key: Any] = [
    .font: NSFont(name: "Menlo-Regular", size: 10.2) ?? NSFont.monospacedSystemFont(ofSize: 10.2, weight: .regular),
    .foregroundColor: accentColor
]
"xattr -dr com.apple.quarantine \"/Applications/桌伴副屏.app\"".draw(at: NSPoint(x: 243, y: 53), withAttributes: monoAttr)

NSGraphicsContext.restoreGraphicsState()

guard let pngData = rep.representation(using: .png, properties: [:]) else {
    fputs("error: failed to encode PNG\n", stderr)
    exit(1)
}
let outURL = URL(fileURLWithPath: outPath)
try FileManager.default.createDirectory(at: outURL.deletingLastPathComponent(), withIntermediateDirectories: true)
try pngData.write(to: outURL)
print("Generated \(outPath) (\(pngData.count) bytes)")
