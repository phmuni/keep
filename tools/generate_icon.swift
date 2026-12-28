// Draws the engine's icon in the shape of macOS's own (the squircle) from the tower of the logo, and writes
// assets/brand/icon.png (the window's and the Dock's) and icon.icns (the .app's). Needs a Mac:
//   swift tools/generate_icon.swift
//
// The shape was measured on the system's icons in macOS 27: 824 of 1024 points, with corners of the continuous kind.
// macOS gives it to an .app's icon by itself, but not to the one a running program puts in the Dock
// (WindowSystem::setIcon), which is shown as it is. Windows's icon.ico is not made here.

import AppKit
import SwiftUI

let tile: CGFloat = 824, canvas: CGFloat = 1024, corner: CGFloat = 215
let towerHeight: CGFloat = 0.6 // of the tile
let background = CGColor(srgbRed: 0x23 / 255, green: 0x24 / 255, blue: 0x27 / 255, alpha: 1)
let stone = CGColor(srgbRed: 0x9A / 255, green: 0x9D / 255, blue: 0xA3 / 255, alpha: 1)

let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()

// The first path of the logo: "M8.0 64.5 L8.1 65.4 ... Z", nothing but lines
func tower() -> CGPath {
  let svg = try! String(contentsOf: root.appendingPathComponent("docs/images/keep-logo-dark.svg"), encoding: .utf8)
  let start = svg.range(of: " d=\"M")!.upperBound
  let text = svg[start..<svg[start...].firstIndex(of: "Z")!]
  let numbers = text.split(whereSeparator: { " L".contains($0) }).map { CGFloat(Double($0)!) }
  let path = CGMutablePath()
  path.addLines(between: stride(from: 0, to: numbers.count, by: 2).map { CGPoint(x: numbers[$0], y: numbers[$0 + 1]) })
  path.closeSubpath()
  return path
}

func png(_ pixels: Int) -> Data {
  let context = CGContext(
    data: nil, width: pixels, height: pixels, bitsPerComponent: 8, bytesPerRow: 0,
    space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
  context.scaleBy(x: CGFloat(pixels) / canvas, y: CGFloat(pixels) / canvas)
  let edge = (canvas - tile) / 2
  let shape = Path(
    roundedRect: CGRect(x: edge, y: edge, width: tile, height: tile), cornerRadius: corner, style: .continuous)
  context.addPath(shape.cgPath)
  context.setFillColor(background)
  context.fillPath()
  let mark = tower(), box = mark.boundingBoxOfPath
  let scale = tile * towerHeight / box.height
  context.translateBy(x: canvas / 2, y: canvas / 2)
  context.scaleBy(x: scale, y: -scale) // an SVG's y goes down
  context.translateBy(x: -box.midX, y: -box.midY)
  context.addPath(mark)
  context.setFillColor(stone)
  context.fillPath()
  return NSBitmapImageRep(cgImage: context.makeImage()!).representation(using: .png, properties: [:])!
}

let brand = root.appendingPathComponent("assets/brand")
try png(512).write(to: brand.appendingPathComponent("icon.png"))
let set = FileManager.default.temporaryDirectory.appendingPathComponent("keep-\(UUID().uuidString).iconset")
try FileManager.default.createDirectory(at: set, withIntermediateDirectories: true)
for points in [16, 32, 128, 256, 512] {
  try png(points).write(to: set.appendingPathComponent("icon_\(points)x\(points).png"))
  try png(points * 2).write(to: set.appendingPathComponent("icon_\(points)x\(points)@2x.png"))
}
let iconutil = Process()
iconutil.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
iconutil.arguments = ["-c", "icns", set.path, "-o", brand.appendingPathComponent("icon.icns").path]
try iconutil.run()
iconutil.waitUntilExit()
try FileManager.default.removeItem(at: set)
print(iconutil.terminationStatus == 0 ? "icon.png and icon.icns written" : "iconutil failed")
exit(iconutil.terminationStatus)
