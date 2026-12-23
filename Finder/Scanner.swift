import CoreVideo
import UIKit

/// Маска силуэта: 1 — предмет, 0 — фон.
struct Mask: Codable, Equatable {
    var w: Int
    var h: Int
    var bits: [UInt8]

    /// Предмет из списка: многоугольники в поле 100×100.
    init(polygons: [[Float]], side: Int = 160) {
        let scale = Float(side - 20) / 100
        let points = polygons.flatMap { $0 }.map { 10 + $0 * scale }
        let counts = polygons.map { Int32($0.count / 2) }
        bits = [UInt8](repeating: 0, count: side * side)
        w = side; h = side
        fc_fill_polygons(points, counts, Int32(counts.count), &bits, Int32(side))
    }

    /// Рисунок пальцем: штрихи в координатах 0…1.
    init(strokes: [[CGPoint]], side: Int = 160) {
        let points = strokes.flatMap { $0 }.flatMap { [Float($0.x), Float($0.y)] }
        let counts = strokes.map { Int32($0.count) }
        bits = [UInt8](repeating: 0, count: side * side)
        w = side; h = side
        fc_drawn_mask(points, counts, Int32(counts.count), &bits, Int32(side))
    }

    init(w: Int, h: Int, bits: [UInt8]) {
        self.w = w; self.h = h; self.bits = bits
    }
}

struct Find: Identifiable {
    let id: Int
    var center: CGPoint   // доли видимой области
    var size: CGSize
    var score: Double
    var outline: [CGPoint]
    var hits: Int
    var missed: Int
    var fresh: Bool       // видна в последнем кадре
}

struct Sample: Codable, Equatable {
    var mask: Mask
    var rgb: [Float]
}

/// Гоняет кадры через ядро и следит за находками между кадрами. Все методы вызываются на очереди камеры.
final class Scanner {
    var sensitivity: Float = 1
    var threshold: Double = 0.52
    var colour: fc_colour = FC_ANY
    var sampleRGB: [Float] = [0, 0, 0]
    /// Отношение ширины к высоте видимой области; nil — кадр целиком.
    var aspect: CGFloat?
    var pendingPick: CGPoint?

    var onFinds: (([Find]) -> Void)?
    var onPick: ((Sample?) -> Void)?

    private let engine = fc_create()
    private var pixels: [UInt8] = []
    private var found = [fc_found](repeating: fc_found(), count: Int(FC_MAX_FOUND))
    private var line = [Float](repeating: 0, count: 2 * Int(FC_MAX_FOUND) * Int(FC_MAX_LINE))
    private var tracks: [Find] = []
    private var nextID = 0

    deinit { fc_destroy(engine) }

    func setTemplates(_ masks: [Mask]) {
        fc_clear_templates(engine)
        for m in masks { _ = fc_add_template(engine, m.bits, Int32(m.w), Int32(m.h)) }
        reset()
    }

    func reset() { tracks = [] }

    func scan(_ buffer: CVPixelBuffer, still: Bool) {
        CVPixelBufferLockBaseAddress(buffer, .readOnly)
        defer { CVPixelBufferUnlockBaseAddress(buffer, .readOnly) }
        guard let base = CVPixelBufferGetBaseAddress(buffer) else { return }
        let fw = CVPixelBufferGetWidth(buffer), fh = CVPixelBufferGetHeight(buffer)

        // Та же часть кадра, что видна на экране
        var cw = fw, ch = fh
        if let a = aspect, a > 0 {
            if CGFloat(fw) / CGFloat(fh) > a { cw = min(fw, Int(CGFloat(fh) * a)) } else { ch = min(fh, Int(CGFloat(fw) / a)) }
        }
        guard cw >= 32, ch >= 32 else { return }
        let k = min(1, 560 / Double(max(cw, ch)))
        let w = max(32, Int(Double(cw) * k)), h = max(32, Int(Double(ch) * k))
        if pixels.count != w * h * 4 { pixels = [UInt8](repeating: 0, count: w * h * 4) }
        fc_crop_bgra(base.assumingMemoryBound(to: UInt8.self), Int32(CVPixelBufferGetBytesPerRow(buffer)),
                     Int32((fw - cw) / 2), Int32((fh - ch) / 2), Int32(cw), Int32(ch), &pixels, Int32(w), Int32(h))

        if let p = pendingPick {
            pendingPick = nil
            onPick?(pick(at: p, w: w, h: h))
            return
        }
        let n = Int(fc_detect(engine, pixels, Int32(w), Int32(h), sensitivity, colour, sampleRGB, &found, &line))
        track(Array(found.prefix(n)), still: still)
        onFinds?(tracks.filter { $0.hits >= 3 && $0.score >= threshold }.sorted { $0.score > $1.score })
    }

    private func pick(at p: CGPoint, w: Int, h: Int) -> Sample? {
        var mw: Int32 = 0, mh: Int32 = 0
        var rgb: [Float] = [0, 0, 0]
        guard let raw = fc_pick(pixels, Int32(w), Int32(h), Float(p.x) * Float(w), Float(p.y) * Float(h), &mw, &mh, &rgb) else { return nil }
        defer { fc_free(raw) }
        let bits = Array(UnsafeBufferPointer(start: raw, count: Int(mw) * Int(mh)))
        return Sample(mask: Mask(w: Int(mw), h: Int(mh), bits: bits), rgb: rgb)
    }

    private func track(_ list: [fc_found], still: Bool) {
        for i in tracks.indices { tracks[i].fresh = false }
        for f in list {
            let center = CGPoint(x: CGFloat(f.x), y: CGFloat(f.y))
            var outline: [CGPoint] = []
            outline.reserveCapacity(Int(f.lineCount))
            for j in Int(f.lineStart)..<Int(f.lineStart + f.lineCount) {
                outline.append(CGPoint(x: CGFloat(line[j * 2]), y: CGFloat(line[j * 2 + 1])))
            }
            var best: Int?
            var reach: CGFloat = still ? 0.02 : 0.1
            for i in tracks.indices where !tracks[i].fresh {
                let d = hypot(tracks[i].center.x - center.x, tracks[i].center.y - center.y)
                if d < reach { reach = d; best = i }
            }
            let size = CGSize(width: CGFloat(f.w), height: CGFloat(f.h))
            if let i = best {
                tracks[i].center = center
                tracks[i].size = size
                tracks[i].outline = outline
                tracks[i].score = tracks[i].score * 0.6 + Double(f.score) * 0.4
                tracks[i].hits += 1
                tracks[i].missed = 0
                tracks[i].fresh = true
            } else {
                nextID += 1
                tracks.append(Find(id: nextID, center: center, size: size, score: Double(f.score), outline: outline,
                                   hits: still ? 3 : 1, missed: 0, fresh: true))
            }
        }
        for i in tracks.indices where !tracks[i].fresh { tracks[i].missed += 1 }
        tracks.removeAll { $0.missed >= (still ? 1 : 5) }
    }
}

extension UIImage {
    /// Перерисовывает снимок в BGRA с учётом поворота, длинная сторона не больше maxSide.
    func pixelBuffer(maxSide: CGFloat = 2400) -> CVPixelBuffer? {
        let px = CGSize(width: size.width * scale, height: size.height * scale)
        guard px.width > 0, px.height > 0 else { return nil }
        let k = min(1, maxSide / max(px.width, px.height))
        let w = Int(px.width * k), h = Int(px.height * k)
        var made: CVPixelBuffer?
        CVPixelBufferCreate(nil, w, h, kCVPixelFormatType_32BGRA, nil, &made)
        guard let buffer = made else { return nil }
        CVPixelBufferLockBaseAddress(buffer, [])
        defer { CVPixelBufferUnlockBaseAddress(buffer, []) }
        guard let ctx = CGContext(data: CVPixelBufferGetBaseAddress(buffer), width: w, height: h, bitsPerComponent: 8,
                                  bytesPerRow: CVPixelBufferGetBytesPerRow(buffer), space: CGColorSpaceCreateDeviceRGB(),
                                  bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue) else { return nil }
        ctx.translateBy(x: 0, y: CGFloat(h))
        ctx.scaleBy(x: 1, y: -1)
        UIGraphicsPushContext(ctx)
        draw(in: CGRect(x: 0, y: 0, width: w, height: h))
        UIGraphicsPopContext()
        return buffer
    }
}
