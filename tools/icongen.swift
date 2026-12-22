// SPDX-License-Identifier: GPL-2.0
//
// Draw the boot menu icons (assets/icons/*.png) with CoreGraphics.
//
// The icons are original drawings made of simple shapes: a penguin for
// Linux kernels and a generic laptop for macOS. Apple's logo and macOS
// artwork are Apple's trademarks and copyrighted, so they are not used;
// any other PNG can replace these through CRAB_ICON_LINUX/CRAB_ICON_MACOS.
//
// Run once (the PNGs are kept in the repository):
//   swiftc -O tools/icongen.swift -o build/icongen && build/icongen assets/icons

import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

let size = 256

func rgb(_ hex: UInt32, _ alpha: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xff) / 255,
            green: CGFloat((hex >> 8) & 0xff) / 255,
            blue: CGFloat(hex & 0xff) / 255, alpha: alpha)
}

/* Canvas with y up, origin at the bottom left. */
func draw(_ path: String, _ body: (CGContext) -> Void) {
    let cs = CGColorSpace(name: CGColorSpace.sRGB)!
    guard let ctx = CGContext(data: nil, width: size, height: size,
                              bitsPerComponent: 8, bytesPerRow: size * 4,
                              space: cs,
                              bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
    else { fatalError("no context") }
    ctx.setShouldAntialias(true)
    body(ctx)
    let url = URL(fileURLWithPath: path) as CFURL
    guard let img = ctx.makeImage(),
          let dst = CGImageDestinationCreateWithURL(url, UTType.png.identifier as CFString, 1, nil)
    else { fatalError("cannot write \(path)") }
    CGImageDestinationAddImage(dst, img, nil)
    if !CGImageDestinationFinalize(dst) { fatalError("cannot write \(path)") }
}

func ellipse(_ c: CGContext, _ cx: CGFloat, _ cy: CGFloat, _ w: CGFloat,
             _ h: CGFloat, _ color: CGColor, rotate deg: CGFloat = 0) {
    c.saveGState()
    c.translateBy(x: cx, y: cy)
    c.rotate(by: deg * .pi / 180)
    c.setFillColor(color)
    c.fillEllipse(in: CGRect(x: -w / 2, y: -h / 2, width: w, height: h))
    c.restoreGState()
}

func roundRect(_ c: CGContext, _ r: CGRect, _ radius: CGFloat, _ color: CGColor) {
    c.setFillColor(color)
    c.addPath(CGPath(roundedRect: r, cornerWidth: radius, cornerHeight: radius,
                     transform: nil))
    c.fillPath()
}

/* Penguin: shadow, flippers, body and head, belly, feet, eyes, beak. */
func penguin(_ c: CGContext) {
    let black = rgb(0x1d1d22), white = rgb(0xf4f1ea)
    let orange = rgb(0xf5a623), orangeDark = rgb(0xd9861a)
    ellipse(c, 128, 20, 180, 22, rgb(0x000000, 0.28))
    /* Light rim: the black body stays readable on a dark background. */
    let rim = rgb(0x4a5266)
    ellipse(c, 62, 104, 46, 112, rim, rotate: -18)
    ellipse(c, 194, 104, 46, 112, rim, rotate: 18)
    ellipse(c, 128, 108, 160, 184, rim)
    ellipse(c, 128, 180, 116, 108, rim)
    ellipse(c, 62, 104, 38, 104, black, rotate: -18)
    ellipse(c, 194, 104, 38, 104, black, rotate: 18)
    ellipse(c, 128, 108, 152, 176, black)
    ellipse(c, 128, 180, 108, 100, black)
    ellipse(c, 128, 96, 106, 134, white)
    ellipse(c, 90, 30, 72, 32, orangeDark)
    ellipse(c, 166, 30, 72, 32, orangeDark)
    ellipse(c, 90, 33, 68, 28, orange)
    ellipse(c, 166, 33, 68, 28, orange)
    ellipse(c, 110, 190, 30, 40, white)
    ellipse(c, 146, 190, 30, 40, white)
    ellipse(c, 113, 186, 13, 18, black)
    ellipse(c, 143, 186, 13, 18, black)
    ellipse(c, 128, 158, 48, 22, orangeDark)
    ellipse(c, 128, 162, 46, 18, orange)
}

/* Laptop: shadow, base, lid with a gradient screen and a menu bar. */
func laptop(_ c: CGContext) {
    ellipse(c, 128, 48, 230, 18, rgb(0x000000, 0.28))
    roundRect(c, CGRect(x: 14, y: 52, width: 228, height: 20), 10, rgb(0xaeb2b9))
    roundRect(c, CGRect(x: 14, y: 60, width: 228, height: 12), 6, rgb(0xd6d9de))
    roundRect(c, CGRect(x: 104, y: 66, width: 48, height: 6), 3, rgb(0x9a9ea5))
    roundRect(c, CGRect(x: 34, y: 76, width: 188, height: 138), 14, rgb(0x2a2d33))
    let screen = CGRect(x: 44, y: 86, width: 168, height: 118)
    c.saveGState()
    c.addPath(CGPath(roundedRect: screen, cornerWidth: 5, cornerHeight: 5, transform: nil))
    c.clip()
    let grad = CGGradient(colorsSpace: CGColorSpace(name: CGColorSpace.sRGB),
                          colors: [rgb(0x3f8fe0), rgb(0x7b4fd6)] as CFArray,
                          locations: [0, 1])!
    c.drawLinearGradient(grad, start: CGPoint(x: 128, y: screen.maxY),
                         end: CGPoint(x: 128, y: screen.minY), options: [])
    c.setFillColor(rgb(0xffffff, 0.55))
    c.fill(CGRect(x: screen.minX, y: screen.maxY - 8, width: screen.width, height: 8))
    roundRect(c, CGRect(x: 96, y: 92, width: 64, height: 12), 6, rgb(0xffffff, 0.35))
    c.restoreGState()
}

/* Power symbol (IEC 60417-5009): an open ring with a bar through its gap,
 * white, for the power-off button. */
func power(_ c: CGContext) {
    c.setStrokeColor(rgb(0xffffff))
    c.setLineWidth(26)
    c.setLineCap(.round)
    let gap: CGFloat = 0.30 * .pi
    c.addArc(center: CGPoint(x: 128, y: 120), radius: 84,
             startAngle: .pi / 2 + gap, endAngle: .pi / 2 - gap, clockwise: false)
    c.strokePath()
    c.move(to: CGPoint(x: 128, y: 128))
    c.addLine(to: CGPoint(x: 128, y: 226))
    c.strokePath()
}

let outDir = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "."
draw(outDir + "/linux.png", penguin)
draw(outDir + "/macos.png", laptop)
draw(outDir + "/power.png", power)
print("icongen: wrote linux.png, macos.png and power.png in \(outDir)")
