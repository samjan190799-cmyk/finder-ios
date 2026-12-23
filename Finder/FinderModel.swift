import AudioToolbox
import CoreImage
import SwiftUI
import UIKit

enum Colour: String, CaseIterable, Identifiable {
    case any, steel, black, white, gold, copper, red, green, blue

    var id: String { rawValue }
    var name: String {
        switch self {
        case .any: return "Любой"
        case .steel: return "Стальной, серый"
        case .black: return "Чёрный"
        case .white: return "Белый"
        case .gold: return "Золото, латунь"
        case .copper: return "Медь, бронза"
        case .red: return "Красный"
        case .green: return "Зелёный"
        case .blue: return "Синий"
        }
    }
    var core: fc_colour {
        switch self {
        case .any: return FC_ANY
        case .steel: return FC_STEEL
        case .black: return FC_BLACK
        case .white: return FC_WHITE
        case .gold: return FC_GOLD
        case .copper: return FC_COPPER
        case .red: return FC_RED
        case .green: return FC_GREEN
        case .blue: return FC_BLUE
        }
    }
}

@MainActor
final class FinderModel: ObservableObject {
    enum Source { case live, frozen, photo }
    static let drawnID = "drawn", sampleID = "sample"

    @Published private(set) var finds: [Find] = []
    @Published private(set) var source: Source = .live
    @Published private(set) var still: UIImage?
    @Published private(set) var cameraFailure: Camera.Failure?
    @Published private(set) var hasTorch = false
    @Published private(set) var torch = false
    @Published private(set) var zoom = 1
    @Published private(set) var note: String?
    @Published var teaching = false

    @Published private(set) var itemID: String
    @Published private(set) var sample: Sample?
    @Published private(set) var strokes: [[CGPoint]]
    @Published var colour: Colour { didSet { save(); push() } }
    @Published var sensitivity: Double { didSet { save(); push() } }
    @Published var sound: Bool { didSet { save() } }

    let camera = Camera()
    private let scanner = Scanner()
    private let haptics = UINotificationFeedbackGenerator()
    private var stillBuffer: CVPixelBuffer?
    private let lastFrame = FrameBox()
    private var announced = Set<Int>()
    private var lastPing = Date.distantPast
    private var noteTask: Task<Void, Never>?
    private var viewAspect: CGFloat = 0.75

    /// Последний кадр камеры и признак паузы; доступ только с очереди камеры.
    private final class FrameBox {
        var buffer: CVPixelBuffer?
        var paused = false
    }

    init() {
        let store = UserDefaults.standard
        func load<T: Decodable>(_ type: T.Type, _ key: String) -> T? {
            store.data(forKey: key).flatMap { try? JSONDecoder().decode(type, from: $0) }
        }
        sample = load(Sample.self, "sample")
        strokes = load([[CGPoint]].self, "strokes") ?? []
        itemID = store.string(forKey: "item") ?? "screw"
        colour = Colour(rawValue: store.string(forKey: "colour") ?? "") ?? .any
        sensitivity = store.object(forKey: "sensitivity") as? Double ?? 0.5
        sound = store.object(forKey: "sound") as? Bool ?? true

        let scanner = self.scanner, box = self.lastFrame
        camera.onFrame = { buffer in
            guard !box.paused else { return }
            box.buffer = buffer
            scanner.scan(buffer, still: false)
        }
        scanner.onFinds = { [weak self] list in Task { @MainActor [weak self] in self?.show(list) } }
        scanner.onPick = { [weak self] result in Task { @MainActor [weak self] in self?.learned(result) } }
        retarget()
    }

    // MARK: что ищем

    var itemName: String {
        switch itemID {
        case Self.drawnID: return "мой рисунок"
        case Self.sampleID: return "образец"
        default: return Item.all.first { $0.id == itemID }?.name.lowercased() ?? ""
        }
    }

    func select(_ id: String) {
        itemID = id
        if id != Self.sampleID { teaching = false }
        retarget()
    }

    func useDrawing(_ new: [[CGPoint]]) {
        strokes = new
        select(Self.drawnID)
    }

    private func retarget() {
        if itemID == Self.drawnID && strokes.isEmpty || itemID == Self.sampleID && sample == nil
            || ![Self.drawnID, Self.sampleID].contains(itemID) && !Item.all.contains(where: { $0.id == itemID }) {
            itemID = "screw"
        }
        let masks: [Mask]
        if itemID == Self.drawnID {
            masks = [Mask(strokes: strokes)]
        } else if itemID == Self.sampleID, let s = sample {
            masks = [s.mask]
        } else {
            masks = (Item.all.first { $0.id == itemID }?.views ?? []).map { Mask(polygons: $0) }
        }
        let scanner = self.scanner
        camera.queue.async { scanner.setTemplates(masks) }
        save()
        push()
    }

    private func save() {
        let store = UserDefaults.standard
        store.set(itemID, forKey: "item")
        store.set(colour.rawValue, forKey: "colour")
        store.set(sensitivity, forKey: "sensitivity")
        store.set(sound, forKey: "sound")
        if let s = sample, let data = try? JSONEncoder().encode(s) { store.set(data, forKey: "sample") }
        if let data = try? JSONEncoder().encode(strokes) { store.set(data, forKey: "strokes") }
    }

    /// Передаёт настройки на очередь камеры и пересчитывает стоп-кадр.
    private func push() {
        finds = []
        announced = []
        let scanner = self.scanner
        let useSample = itemID == Self.sampleID && colour == .any && sample != nil
        let core = useSample ? FC_SAMPLE : colour.core
        let rgb = sample?.rgb ?? [0, 0, 0]
        let sens = Float(pow(2, (0.5 - sensitivity) * 2.5))
        // Ниже 0.46 на экран попадают уже случайные пятна
        let threshold = sensitivity < 0.5 ? 0.74 - 0.44 * sensitivity : 0.58 - 0.12 * sensitivity
        let aspect: CGFloat? = source == .photo ? nil : viewAspect
        camera.queue.async {
            scanner.sensitivity = sens
            scanner.threshold = threshold
            scanner.colour = core
            scanner.sampleRGB = rgb
            scanner.aspect = aspect
            scanner.reset()
        }
        rescan()
    }

    private func rescan() {
        guard source != .live, let buffer = stillBuffer else { return }
        let scanner = self.scanner
        camera.queue.async { scanner.scan(buffer, still: true) }
    }

    func setViewSize(_ size: CGSize) {
        guard size.width > 0, size.height > 0 else { return }
        let aspect = size.width / size.height
        if abs(aspect - viewAspect) > 0.001 { viewAspect = aspect; push() }
    }

    // MARK: камера и снимки

    func startCamera() {
        UIApplication.shared.isIdleTimerDisabled = true
        camera.start { failure, torch in
            Task { @MainActor [weak self] in
                self?.cameraFailure = failure
                self?.hasTorch = torch
            }
        }
    }

    func stopCamera() {
        UIApplication.shared.isIdleTimerDisabled = false
        torch = false
        camera.setTorch(false)
        camera.stop()
    }

    func toggleTorch() {
        torch.toggle()
        camera.setTorch(torch)
    }

    func cycleZoom() {
        zoom = zoom == 1 ? 2 : zoom == 2 ? 4 : 1
        camera.setZoom(CGFloat(zoom))
        push()
    }

    func toggleFreeze() {
        if source != .live { resumeLive(); return }
        let box = lastFrame
        camera.queue.async { [weak self] in
            guard let buffer = box.buffer else { return }
            box.paused = true
            let image = CIImage(cvPixelBuffer: buffer)
            let picture = CIContext().createCGImage(image, from: image.extent).map { UIImage(cgImage: $0) }
            Task { @MainActor [weak self] in self?.showStill(picture, buffer: buffer, source: .frozen) }
        }
    }

    func openPhoto(_ data: Data?) {
        guard let data = data, let image = UIImage(data: data), let buffer = image.pixelBuffer() else {
            say("Не удалось открыть это фото")
            return
        }
        let box = lastFrame
        camera.queue.async { box.paused = true }
        showStill(image, buffer: buffer, source: .photo)
    }

    private func showStill(_ image: UIImage?, buffer: CVPixelBuffer, source: Source) {
        still = image
        stillBuffer = buffer
        self.source = source
        push()
    }

    func resumeLive() {
        source = .live
        still = nil
        stillBuffer = nil
        push()
        let box = lastFrame
        camera.queue.async { box.paused = false }
    }

    // MARK: образец

    func tap(at point: CGPoint) {
        guard teaching else { return }
        let scanner = self.scanner
        camera.queue.async { scanner.pendingPick = point }
        rescan()
    }

    private func learned(_ result: Sample?) {
        guard let result = result else {
            say("Не вижу предмета. Положите его на ровный фон.")
            return
        }
        teaching = false
        sample = result
        haptics.notificationOccurred(.success)
        select(Self.sampleID)
        say("Образец запомнен, ищу такие же")
    }

    // MARK: находки

    private func show(_ list: [Find]) {
        finds = Array(list.prefix(5))
        let ids = Set(finds.map(\.id))
        if !teaching, !ids.subtracting(announced).isEmpty, Date().timeIntervalSince(lastPing) > 0.9 {
            lastPing = Date()
            haptics.notificationOccurred(.success)
            if sound { AudioServicesPlaySystemSound(1057) }
        }
        announced.formUnion(ids)
    }

    private func say(_ text: String) {
        note = text
        noteTask?.cancel()
        noteTask = Task { [weak self] in
            try? await Task.sleep(nanoseconds: 4_000_000_000)
            if !Task.isCancelled { self?.note = nil }
        }
    }

    var status: String {
        if teaching { return "Коснитесь образца на экране" }
        if let note = note { return note }
        return finds.isEmpty ? "Ищу: \(itemName)…" : "Похоже на «\(itemName)»: \(finds.count)"
    }
}
