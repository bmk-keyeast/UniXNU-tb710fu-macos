import CoreGraphics
import Foundation
import ImageIO

@main
enum Icon {
    static func main() throws {
        let dir = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        for base in [16, 32, 128, 256, 512] {
            for scale in 1...2 {
                let n = base * scale
                let space = CGColorSpaceCreateDeviceRGB()
                let c = CGContext(data: nil, width: n, height: n, bitsPerComponent: 8,
                                  bytesPerRow: 0, space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
                c.scaleBy(x: CGFloat(n) / 1024, y: CGFloat(n) / 1024)
                c.addPath(CGPath(roundedRect: CGRect(x: 84, y: 84, width: 856, height: 856),
                                 cornerWidth: 205, cornerHeight: 205, transform: nil))
                c.clip()
                let colors = [CGColor(red: 0.07, green: 0.78, blue: 0.68, alpha: 1),
                              CGColor(red: 0.02, green: 0.27, blue: 0.48, alpha: 1)]
                let gradient = CGGradient(colorsSpace: space, colors: colors as CFArray, locations: [0, 1])!
                c.drawLinearGradient(gradient, start: CGPoint(x: 200, y: 940), end: CGPoint(x: 815, y: 84),
                                     options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
                let white = CGColor(gray: 1, alpha: 1)
                c.setStrokeColor(white)
                c.setLineWidth(76)
                c.setLineCap(.round)
                for radius in [465, 303] {
                    c.addArc(center: CGPoint(x: 512, y: 283), radius: CGFloat(radius),
                             startAngle: .pi * 0.27, endAngle: .pi * 0.73, clockwise: false)
                    c.strokePath()
                }
                c.setFillColor(white)
                c.move(to: CGPoint(x: 512, y: 197))
                c.addCurve(to: CGPoint(x: 392, y: 371), control1: CGPoint(x: 490, y: 218), control2: CGPoint(x: 392, y: 308))
                c.addArc(center: CGPoint(x: 512, y: 371), radius: 120, startAngle: .pi, endAngle: 0, clockwise: true)
                c.addCurve(to: CGPoint(x: 512, y: 197), control1: CGPoint(x: 632, y: 308), control2: CGPoint(x: 534, y: 218))
                c.closePath()
                c.addEllipse(in: CGRect(x: 465, y: 324, width: 94, height: 94))
                c.fillPath(using: .evenOdd)
                let name = "icon_\(base)x\(base)" + (scale == 2 ? "@2x" : "") + ".png"
                let sink = CGImageDestinationCreateWithURL(dir.appendingPathComponent(name) as CFURL, "public.png" as CFString, 1, nil)!
                CGImageDestinationAddImage(sink, c.makeImage()!, nil)
                precondition(CGImageDestinationFinalize(sink))
            }
        }
    }
}
