import Cocoa

/// 使用 Even-Odd 奇偶填充规则构建纯矢量小熊头像路径（兼容 PDF 矢量模板与位图渲染，无透明通道混合伪影）
func addBearHeadSubpaths(to path: CGMutablePath, includeNose: Bool) {
    // 1. 外轮廓：左耳、右耳、圆润脸庞
    path.addEllipse(in: CGRect(x: 1.8, y: 10.6, width: 5.0, height: 5.0))
    path.addEllipse(in: CGRect(x: 11.2, y: 10.6, width: 5.0, height: 5.0))
    path.addRoundedRect(in: CGRect(x: 2.0, y: 1.8, width: 14.0, height: 12.2), cornerWidth: 5.6, cornerHeight: 5.6)

    // 2. 奇数层镂空：双眼 + 吻部（注意：为避免左右耳与脸庞重叠处奇偶抵消，耳朵与脸庞分开先填充外轮廓，再镂空五官）
    if includeNose {
        path.addEllipse(in: CGRect(x: 5.0, y: 7.8, width: 1.9, height: 2.0))
        path.addEllipse(in: CGRect(x: 11.1, y: 7.8, width: 1.9, height: 2.0))
    }
}

/// 绘制极简小熊头像剪影（纯矢量路径，支持菜单栏 PDF 模板与高分辨率 AppIcon）
func drawBearIcon(in ctx: CGContext, size: CGFloat, asAppBadge: Bool) {
    let s = size / 18.0
    ctx.saveGState()
    ctx.scaleBy(x: s, y: s)

    if asAppBadge {
        let bgRect = CGRect(x: 1.0, y: 1.0, width: 16.0, height: 16.0)
        let bgPath = CGPath(roundedRect: bgRect, cornerWidth: 3.6, cornerHeight: 3.6, transform: nil)
        ctx.setFillColor(NSColor(calibratedRed: 0.16, green: 0.18, blue: 0.22, alpha: 1.0).cgColor)
        ctx.addPath(bgPath)
        ctx.fillPath()
        ctx.scaleBy(x: 0.76, y: 0.76)
        ctx.translateBy(x: 2.84, y: 2.84)
    }

    // 合并外轮廓并利用非零填充（仅在非 PDF 位图或统一路径内：用外轮廓先构造组合路径或直接以镂空子路径处理）
    // 为保证 PDF 矢量内耳与双耳重叠处不出现奇偶洞，先单独填充外轮廓，再对头部整体用 evenOdd 构造含内孔的剪影：
    // 更稳妥方案：左耳/右耳与脸庞先画成一个 Path，再通过 CGPath.union（macOS 14+）或把内耳放高一点不与脸重叠！
    // 观察坐标：脸庞 top = 1.8 + 12.2 = 14.0，耳圆 center=(4.3, 13.1) r=2.5 (y: 10.6..15.6)。
    // 只要把内耳圆点放在 y=12.6..14.4（略微偏上或先画实心耳+脸，再按背景/clear），位图和 PDF 都可用以下纯矢量策略：
    // 策略：用单一 CGMutablePath（头部主轮廓 y: 1.8..13.5 与双耳分开不重叠，或用非零绕数规则 winding rule！）
    // 在 CGContext 默认 nonzero winding rule 下：顺时针外轮廓 + 逆时针内孔 = 100% 精确镂空，完全无重叠抵消问题！
    let bodyColor = asAppBadge ? NSColor.white.cgColor : NSColor.black.cgColor
    ctx.setFillColor(bodyColor)

    let outer = CGMutablePath()
    outer.addEllipse(in: CGRect(x: 1.8, y: 10.6, width: 5.0, height: 5.0))
    outer.addEllipse(in: CGRect(x: 11.2, y: 10.6, width: 5.0, height: 5.0))
    outer.addRoundedRect(in: CGRect(x: 2.0, y: 1.8, width: 14.0, height: 12.2), cornerWidth: 5.6, cornerHeight: 5.6)

    // 添加反向（逆时针）内孔路径，使 nonzero 填充直接挖空！
    // CGPath addEllipse 默认逆时针? CoreGraphics 默认顺时针，用 CGAffineTransform 翻转或 reversed()
    let holes = CGMutablePath()
    holes.addEllipse(in: CGRect(x: 3.3, y: 12.1, width: 2.0, height: 2.0))
    holes.addEllipse(in: CGRect(x: 12.7, y: 12.1, width: 2.0, height: 2.0))
    holes.addEllipse(in: CGRect(x: 5.0, y: 7.8, width: 1.9, height: 2.0))
    holes.addEllipse(in: CGRect(x: 11.1, y: 7.8, width: 1.9, height: 2.0))
    holes.addRoundedRect(in: CGRect(x: 6.1, y: 3.1, width: 5.8, height: 3.9), cornerWidth: 1.95, cornerHeight: 1.95)

    // 先填充外轮廓，再对内孔：在 PDF 上如果使用白色作为反相仅适用于 AppBadge；
    // 对于菜单栏单色 PDF 模板，真正的透明孔洞可通过 reversed path 实现！
    // 这里直接将 outer（顺时针）和 reversed(holes)（逆时针）放进同一个 path，再用 nonzero 填充！
    let combined = CGMutablePath()
    combined.addPath(outer)
    if let revHoles = reverseCGPath(holes) {
        combined.addPath(revHoles)
    }
    // 鼻子放在吻部内（与 outer 同向顺时针，绕数回到 +1 -> 实心！）
    combined.addRoundedRect(in: CGRect(x: 7.8, y: 5.0, width: 2.4, height: 1.5), cornerWidth: 0.75, cornerHeight: 0.75)

    ctx.addPath(combined)
    ctx.fillPath(using: .winding)

    ctx.restoreGState()
}

/// 将 CGPath 中所有子路径反向（使顺时针外轮廓变为逆时针内孔）
func reverseCGPath(_ path: CGPath) -> CGPath? {
    let ns = NSBezierPath()
    var currentStart = NSPoint.zero
    path.applyWithBlock { elemPtr in
        let elem = elemPtr.pointee
        switch elem.type {
        case .moveToPoint:
            currentStart = elem.points[0]
            ns.move(to: currentStart)
        case .addLineToPoint:
            ns.line(to: elem.points[0])
        case .addQuadCurveToPoint:
            let p0 = ns.currentPoint
            let qp = elem.points[0]
            let p2 = elem.points[1]
            let cp1 = NSPoint(x: p0.x + 2.0 / 3.0 * (qp.x - p0.x), y: p0.y + 2.0 / 3.0 * (qp.y - p0.y))
            let cp2 = NSPoint(x: p2.x + 2.0 / 3.0 * (qp.x - p2.x), y: p2.y + 2.0 / 3.0 * (qp.y - p2.y))
            ns.curve(to: p2, controlPoint1: cp1, controlPoint2: cp2)
        case .addCurveToPoint:
            ns.curve(to: elem.points[2], controlPoint1: elem.points[0], controlPoint2: elem.points[1])
        case .closeSubpath:
            ns.close()
        @unknown default:
            break
        }
    }
    let rev = ns.reversed
    let out = CGMutablePath()
    var pts = [NSPoint](repeating: .zero, count: 3)
    for i in 0..<rev.elementCount {
        switch rev.element(at: i, associatedPoints: &pts) {
        case .moveTo: out.move(to: pts[0])
        case .lineTo: out.addLine(to: pts[0])
        case .curveTo, .cubicCurveTo: out.addCurve(to: pts[2], control1: pts[0], control2: pts[1])
        case .quadraticCurveTo: out.addQuadCurve(to: pts[1], control: pts[0])
        case .closePath: out.closeSubpath()
        @unknown default: break
        }
    }
    return out
}

func makeBitmap(pixelWidth: Int, pixelHeight: Int, pointWidth: CGFloat, pointHeight: CGFloat, asAppBadge: Bool) -> NSBitmapImageRep {
    let rep = NSBitmapImageRep(
        bitmapDataPlanes: nil,
        pixelsWide: pixelWidth,
        pixelsHigh: pixelHeight,
        bitsPerSample: 8,
        samplesPerPixel: 4,
        hasAlpha: true,
        isPlanar: false,
        colorSpaceName: .deviceRGB,
        bytesPerRow: 0,
        bitsPerPixel: 0
    )!
    rep.size = NSSize(width: pointWidth, height: pointHeight)
    let nsCtx = NSGraphicsContext(bitmapImageRep: rep)!
    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = nsCtx
    let cgCtx = nsCtx.cgContext
    cgCtx.clear(CGRect(x: 0, y: 0, width: pixelWidth, height: pixelHeight))
    let scaleX = CGFloat(pixelWidth) / pointWidth
    let scaleY = CGFloat(pixelHeight) / pointHeight
    cgCtx.scaleBy(x: scaleX, y: scaleY)
    cgCtx.translateBy(x: (pointWidth - min(pointWidth, pointHeight)) / 2, y: 0)
    drawBearIcon(in: cgCtx, size: min(pointWidth, pointHeight), asAppBadge: asAppBadge)
    NSGraphicsContext.restoreGraphicsState()
    return rep
}

func makeVectorPDF(path: String) {
    var mediaBox = CGRect(x: 0, y: 0, width: 18, height: 16)
    guard let consumer = CGDataConsumer(url: URL(fileURLWithPath: path) as CFURL),
          let pdfCtx = CGContext(consumer: consumer, mediaBox: &mediaBox, nil) else {
        return
    }
    pdfCtx.beginPDFPage(nil)
    pdfCtx.translateBy(x: 1.0, y: 0.0)
    drawBearIcon(in: pdfCtx, size: 16.0, asAppBadge: false)
    pdfCtx.endPDFPage()
    pdfCtx.closePDF()
}

guard CommandLine.arguments.count >= 5 else {
    fputs("Usage: make_icons.swift <out_pdf> <out_tiff> <out_iconset_dir> <out_preview_png>\n", stderr)
    exit(1)
}

let pdfPath = CommandLine.arguments[1]
let tiffPath = CommandLine.arguments[2]
let iconsetDir = CommandLine.arguments[3]
let previewPath = CommandLine.arguments[4]

// 1. 纯矢量 PDF 图标（供 macOS 菜单栏与系统设置高清模板渲染）
makeVectorPDF(path: pdfPath)

// 2. 多分辨率 TIFF 图标（1x 18x16 + 2x 36x32）
let rep1x = makeBitmap(pixelWidth: 18, pixelHeight: 16, pointWidth: 18, pointHeight: 16, asAppBadge: false)
let rep2x = makeBitmap(pixelWidth: 36, pixelHeight: 32, pointWidth: 18, pointHeight: 16, asAppBadge: false)
let tiffData = NSBitmapImageRep.tiffRepresentationOfImageReps(in: [rep1x, rep2x])!
try tiffData.write(to: URL(fileURLWithPath: tiffPath))

// 3. AppIcon PNG
let fm = FileManager.default
try fm.createDirectory(atPath: iconsetDir, withIntermediateDirectories: true)
let rep512 = makeBitmap(pixelWidth: 512, pixelHeight: 512, pointWidth: 512, pointHeight: 512, asAppBadge: true)
let png512 = rep512.representation(using: .png, properties: [:])!
try png512.write(to: URL(fileURLWithPath: "\(iconsetDir)/icon_512x512.png"))

// 4. 预览图
let previewRep = NSBitmapImageRep(
    bitmapDataPlanes: nil,
    pixelsWide: 320,
    pixelsHigh: 160,
    bitsPerSample: 8,
    samplesPerPixel: 4,
    hasAlpha: true,
    isPlanar: false,
    colorSpaceName: .deviceRGB,
    bytesPerRow: 0,
    bitsPerPixel: 0
)!
previewRep.size = NSSize(width: 320, height: 160)
let pCtx = NSGraphicsContext(bitmapImageRep: previewRep)!
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = pCtx
let cg = pCtx.cgContext
cg.setFillColor(NSColor(calibratedWhite: 0.94, alpha: 1.0).cgColor)
cg.fill(CGRect(x: 0, y: 0, width: 320, height: 160))
cg.saveGState()
cg.translateBy(x: 24, y: 24)
drawBearIcon(in: cg, size: 112, asAppBadge: false)
cg.restoreGState()
cg.saveGState()
cg.translateBy(x: 184, y: 24)
drawBearIcon(in: cg, size: 112, asAppBadge: true)
cg.restoreGState()
NSGraphicsContext.restoreGraphicsState()
let previewPng = previewRep.representation(using: .png, properties: [:])!
try previewPng.write(to: URL(fileURLWithPath: previewPath))
