import CoreImage
import Foundation
import ImageIO
import UniformTypeIdentifiers
// gen DIR: reads lines "name|level|text" and writes DIR/name.png, one pixel for a module, with a quiet zone around it.
let dir = CommandLine.arguments[1]
let ctx = CIContext(options: [.useSoftwareRenderer: true])
while let line = readLine() {
    let p = line.split(separator: "|", maxSplits: 2, omittingEmptySubsequences: false).map(String.init)
    let f = CIFilter(name: "CIQRCodeGenerator")!
    f.setValue(p[2].data(using: .utf8), forKey: "inputMessage")
    f.setValue(p[1], forKey: "inputCorrectionLevel")
    guard let out = f.outputImage, let img = ctx.createCGImage(out, from: out.extent) else { print("none \(p[0])"); continue }
    let d = CGImageDestinationCreateWithURL(URL(fileURLWithPath: "\(dir)/\(p[0]).png") as CFURL, UTType.png.identifier as CFString, 1, nil)!
    CGImageDestinationAddImage(d, img, nil); CGImageDestinationFinalize(d)
}
