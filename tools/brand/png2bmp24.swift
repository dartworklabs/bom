import AppKit
// png2bmp24 in.png out.bmp : 24-bit bottom-up BMP (what Inno Setup's wizard images use)
let a = CommandLine.arguments
let rep = NSBitmapImageRep(data: try! Data(contentsOf: URL(fileURLWithPath: a[1])))!
let w = rep.pixelsWide, h = rep.pixelsHigh, row = (w*3 + 3) & ~3
var d = Data(); func u32(_ v: Int) { var x = UInt32(v).littleEndian; d.append(Data(bytes: &x, count: 4)) }
func u16(_ v: Int) { var x = UInt16(v).littleEndian; d.append(Data(bytes: &x, count: 2)) }
d.append(contentsOf: [0x42, 0x4D]); u32(54 + row*h); u32(0); u32(54)
u32(40); u32(w); u32(h); u16(1); u16(24); u32(0); u32(row*h); u32(3779); u32(3779); u32(0); u32(0)
for y in stride(from: h-1, through: 0, by: -1) {
    var line = [UInt8](repeating: 0, count: row)
    for x in 0..<w { let c = rep.colorAt(x: x, y: y)!.usingColorSpace(.deviceRGB)!
        line[x*3] = UInt8(c.blueComponent*255+0.5); line[x*3+1] = UInt8(c.greenComponent*255+0.5); line[x*3+2] = UInt8(c.redComponent*255+0.5) }
    d.append(contentsOf: line)
}
try! d.write(to: URL(fileURLWithPath: a[2]))
