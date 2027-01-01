import AppKit
import CoreGraphics

let size = 1024
let colorSpace = CGColorSpaceCreateDeviceRGB()
let ctx = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8,
                    bytesPerRow: 0, space: colorSpace,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
let cs = CGColorSpaceCreateDeviceRGB()

func color(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> CGColor {
  return CGColor(colorSpace: cs, components: [r, g, b, a])!
}

// Rounded rect clip
let inset: CGFloat = 48
let rect = CGRect(x: inset, y: inset, width: CGFloat(size) - 2 * inset, height: CGFloat(size) - 2 * inset)
let radius: CGFloat = 180
let path = CGPath(roundedRect: rect, cornerWidth: radius, cornerHeight: radius, transform: nil)
ctx.addPath(path)
ctx.clip()

// Background gradient
let bg = CGGradient(colorsSpace: cs, colors: [color(0.09, 0.10, 0.13), color(0.02, 0.02, 0.04)] as CFArray,
                    locations: [0, 1])!
ctx.drawLinearGradient(bg, start: CGPoint(x: 0, y: 1024), end: CGPoint(x: 1024, y: 0), options: [])

// Speed streaks
for i in 0..<9 {
  let y = CGFloat(150 + i * 42)
  let alpha = CGFloat(0.06 + 0.02 * CGFloat(i % 3))
  ctx.setFillColor(color(0.55, 0.75, 1.0, alpha))
  let w = CGFloat(520 + (i * 97) % 420)
  let x0 = CGFloat(-60 + (i * 173) % 300)
  ctx.saveGState()
  ctx.translateBy(x: x0, y: y)
  ctx.rotate(by: -0.24)
  ctx.fill(CGRect(x: 0, y: 0, width: w, height: 10 + CGFloat(i % 4) * 5))
  ctx.restoreGState()
}

// Warm glow bottom-left
let glow = CGGradient(colorsSpace: cs, colors: [color(0.95, 0.55, 0.15, 0.55), color(0.95, 0.55, 0.15, 0.0)] as CFArray,
                      locations: [0, 1])!
ctx.drawRadialGradient(glow, startCenter: CGPoint(x: 230, y: 210), startRadius: 10,
                       endCenter: CGPoint(x: 230, y: 210), endRadius: 520, options: [])

// Cool glow top-right
let glow2 = CGGradient(colorsSpace: cs, colors: [color(0.20, 0.55, 0.95, 0.45), color(0.20, 0.55, 0.95, 0.0)] as CFArray,
                       locations: [0, 1])!
ctx.drawRadialGradient(glow2, startCenter: CGPoint(x: 800, y: 800), startRadius: 10,
                       endCenter: CGPoint(x: 800, y: 800), endRadius: 480, options: [])

let fontBig = NSFont(name: "HelveticaNeue-CondensedBlack", size: 360) ?? NSFont.boldSystemFont(ofSize: 340)
let fontMid = NSFont(name: "HelveticaNeue-BoldItalic", size: 118) ?? NSFont.boldSystemFont(ofSize: 118)
let fontSmall = NSFont(name: "HelveticaNeue-Medium", size: 64) ?? NSFont.systemFont(ofSize: 64)

func draw(_ text: String, font: NSFont, color: NSColor, center: CGPoint, shadow: NSShadow?) {
  let attrs: [NSAttributedString.Key: Any] = [
    .font: font,
    .foregroundColor: color,
    .shadow: shadow ?? NSShadow(),
  ]
  let s = NSAttributedString(string: text, attributes: attrs)
  let sz = s.size()
  s.draw(at: CGPoint(x: center.x - sz.width / 2, y: center.y - sz.height / 2))
}

let shadow = NSShadow()
shadow.shadowColor = NSColor(calibratedWhite: 0, alpha: 0.65)
shadow.shadowBlurRadius = 24
shadow.shadowOffset = CGSize(width: 0, height: -10)

NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: false)
draw("NFS", font: fontBig, color: NSColor(calibratedWhite: 0.97, alpha: 1), center: CGPoint(x: 512, y: 600), shadow: shadow)
draw("UNDERCOVER", font: fontMid, color: NSColor(calibratedRed: 1.0, green: 0.72, blue: 0.22, alpha: 1),
     center: CGPoint(x: 512, y: 380), shadow: shadow)
draw("N E E D   F O R   S P E E D", font: fontSmall, color: NSColor(calibratedWhite: 0.85, alpha: 0.9),
     center: CGPoint(x: 512, y: 255), shadow: nil)
NSGraphicsContext.restoreGraphicsState()

let image = ctx.makeImage()!
let rep = NSBitmapImageRep(cgImage: image)
let data = rep.representation(using: .png, properties: [:])!
try! data.write(to: URL(fileURLWithPath: CommandLine.arguments[1]))
