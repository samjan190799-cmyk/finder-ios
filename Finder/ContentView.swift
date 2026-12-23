import PhotosUI
import SwiftUI

struct ContentView: View {
    @StateObject private var model = FinderModel()
    @Environment(\.scenePhase) private var phase
    @State private var drawing = false
    @State private var photo: PhotosPickerItem?

    var body: some View {
        VStack(spacing: 0) {
            StageView(model: model, photo: $photo)
            panel
        }
        .background(Color.sun.ignoresSafeArea())
        .sheet(isPresented: $drawing) {
            DrawView(strokes: model.strokes) { model.useDrawing($0) }
        }
        .onAppear { model.startCamera() }
        .onChange(of: phase) { value in
            if value == .active { model.startCamera() } else if value == .background { model.stopCamera() }
        }
        .onChange(of: photo) { item in
            guard let item = item else { return }
            Task {
                let data = try? await item.loadTransferable(type: Data.self)
                model.openPhoto(data)
                photo = nil
            }
        }
    }

    private var panel: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Что потеряли?").font(.title2.bold())
            ItemPicker(model: model)
            HStack(spacing: 8) {
                Button("Нарисовать") { drawing = true }
                    .buttonStyle(SolidButton())
                Button(model.teaching ? "Отмена" : "Показать образец") { model.teaching.toggle() }
                    .buttonStyle(SolidButton())
            }
            HStack(spacing: 16) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Цвет").font(.footnote.weight(.medium))
                    Picker("Цвет", selection: $model.colour) {
                        ForEach(Colour.allCases) { Text($0.name).tag($0) }
                    }
                    .pickerStyle(.menu)
                    .labelsHidden()
                    .frame(maxWidth: .infinity, minHeight: 44)
                    .background(Color.paper, in: RoundedRectangle(cornerRadius: 10))
                }
                VStack(alignment: .leading, spacing: 2) {
                    Text("Чувствительность").font(.footnote.weight(.medium))
                    Slider(value: $model.sensitivity, in: 0...1)
                        .frame(minHeight: 44)
                        .accessibilityLabel("Чувствительность")
                }
            }
        }
        .foregroundColor(.ink)
        .padding(.horizontal, 16)
        .padding(.vertical, 14)
        .background(Color.sun)
    }
}

struct SolidButton: ButtonStyle {
    var fill = Color.ink
    var text = Color.paper
    @Environment(\.isEnabled) private var enabled

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.callout.weight(.semibold))
            .lineLimit(1)
            .minimumScaleFactor(0.8)
            .padding(.horizontal, 12)
            .frame(maxWidth: .infinity, minHeight: 46)
            .foregroundColor(text)
            .background(fill, in: RoundedRectangle(cornerRadius: 10))
            .opacity(!enabled ? 0.4 : configuration.isPressed ? 0.7 : 1)
    }
}

// MARK: - Изображение и метки

struct StageView: View {
    @ObservedObject var model: FinderModel
    @Binding var photo: PhotosPickerItem?

    var body: some View {
        GeometryReader { geo in
            let area = contentRect(in: geo.size)
            ZStack {
                Color.black
                CameraPreview(session: model.camera.session)
                    .accessibilityHidden(true)
                if let image = model.still {
                    Color.black
                    Image(uiImage: image)
                        .resizable()
                        .aspectRatio(contentMode: model.source == .photo ? .fit : .fill)
                        .frame(width: geo.size.width, height: geo.size.height)
                        .clipped()
                }
                if !model.teaching { Marks(finds: model.finds, area: area).allowsHitTesting(false) }
            }
            .contentShape(Rectangle())
            .gesture(SpatialTapGesture().onEnded { tap in
                let p = CGPoint(x: (tap.location.x - area.minX) / area.width, y: (tap.location.y - area.minY) / area.height)
                if (0...1).contains(p.x) && (0...1).contains(p.y) { model.tap(at: p) }
            })
            .onAppear { model.setViewSize(geo.size) }
            .onChange(of: geo.size) { model.setViewSize($0) }
        }
        .clipped()
        .overlay(alignment: .topLeading) {
            Text(model.status)
                .font(.subheadline.weight(.medium))
                .foregroundColor(.paper)
                .padding(.horizontal, 12)
                .padding(.vertical, 8)
                .background(Color.ink, in: RoundedRectangle(cornerRadius: 10))
                .padding(12)
                .padding(.trailing, 64)
        }
        .overlay(alignment: .topTrailing) { tools }
        .overlay { if model.source == .live && model.cameraFailure != nil { failure } }
    }

    /// Где на экране лежит обработанная часть кадра.
    private func contentRect(in size: CGSize) -> CGRect {
        guard model.source == .photo, let image = model.still, image.size.width > 0, image.size.height > 0,
              size.width > 0, size.height > 0 else {
            return CGRect(x: 0, y: 0, width: max(size.width, 1), height: max(size.height, 1))
        }
        let k = min(size.width / image.size.width, size.height / image.size.height)
        let w = image.size.width * k, h = image.size.height * k
        return CGRect(x: (size.width - w) / 2, y: (size.height - h) / 2, width: w, height: h)
    }

    private var tools: some View {
        VStack(spacing: 8) {
            if model.source == .live && model.cameraFailure == nil {
                if model.hasTorch {
                    tool(model.torch ? "flashlight.on.fill" : "flashlight.off.fill", "Фонарик", on: model.torch) { model.toggleTorch() }
                }
                Button { model.cycleZoom() } label: { Text("\(model.zoom)×").font(.callout.bold()).modifier(ToolFace(on: model.zoom > 1)) }
                    .accessibilityLabel("Увеличение \(model.zoom)")
            }
            if model.source != .live {
                tool("play.fill", "Вернуться к камере", on: true) { model.resumeLive() }
            } else if model.cameraFailure == nil {
                tool("pause.fill", "Стоп-кадр", on: false) { model.toggleFreeze() }
            }
            PhotosPicker(selection: $photo, matching: .images) {
                Image(systemName: "photo").modifier(ToolFace(on: false))
            }
            .accessibilityLabel("Искать на фото")
            tool(model.sound ? "speaker.wave.2.fill" : "speaker.slash.fill", "Звук", on: model.sound) { model.sound.toggle() }
        }
        .padding(12)
    }

    private func tool(_ icon: String, _ label: String, on: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) { Image(systemName: icon).modifier(ToolFace(on: on)) }
            .accessibilityLabel(label)
    }

    private var failure: some View {
        VStack(spacing: 12) {
            Text(model.cameraFailure == .denied ? "Нет доступа к камере. Разрешите его в настройках или выберите фото." : "Камера не найдена. Можно искать на фото.")
                .multilineTextAlignment(.center)
            if model.cameraFailure == .denied, let url = URL(string: UIApplication.openSettingsURLString) {
                Button("Открыть настройки") { UIApplication.shared.open(url) }
                    .buttonStyle(SolidButton(fill: .sun, text: .ink))
                    .frame(maxWidth: 240)
            }
        }
        .foregroundColor(.paper)
        .padding(.horizontal, 72)
    }
}

struct ToolFace: ViewModifier {
    let on: Bool
    func body(content: Content) -> some View {
        content
            .frame(width: 46, height: 46)
            .foregroundColor(.ink)
            .background(on ? Color.sun : Color.paper, in: RoundedRectangle(cornerRadius: 10))
    }
}

struct Marks: View {
    let finds: [Find]
    let area: CGRect

    var body: some View {
        Canvas { ctx, size in
            for (i, find) in finds.enumerated().reversed() {
                let main = i == 0
                let c = CGPoint(x: area.minX + find.center.x * area.width, y: area.minY + find.center.y * area.height)
                if main && find.fresh {
                    var dots = Path()
                    for p in find.outline {
                        dots.addRect(CGRect(x: area.minX + p.x * area.width - 1.2, y: area.minY + p.y * area.height - 1.2, width: 2.4, height: 2.4))
                    }
                    ctx.fill(dots, with: .color(.sun))
                }
                let r = max(24, hypot(find.size.width * area.width, find.size.height * area.height) / 2 + 10)
                let ring = Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: r * 2, height: r * 2))
                ctx.stroke(ring, with: .color(.ink), lineWidth: 7)
                ctx.stroke(ring, with: .color(main ? .sun : .paper), lineWidth: main ? 4 : 2.5)

                let percent = "\(Int((find.score * 100).rounded())) %"
                let label = ctx.resolve(Text(main ? "Сходство " + percent : percent).font(.subheadline.weight(.semibold)).foregroundColor(.ink))
                let box = label.measure(in: size)
                let w = box.width + 16, h = box.height + 8
                let below = c.y + r + 8 + h < size.height
                let frame = CGRect(x: min(max(c.x - w / 2, 4), max(4, size.width - w - 4)), y: below ? c.y + r + 8 : c.y - r - 8 - h, width: w, height: h)
                ctx.fill(Path(roundedRect: frame, cornerRadius: 6), with: .color(main ? .sun : .paper))
                ctx.draw(label, at: CGPoint(x: frame.midX, y: frame.midY))
            }
        }
        .accessibilityHidden(true)
    }
}

// MARK: - Список предметов

struct ItemPicker: View {
    @ObservedObject var model: FinderModel

    var body: some View {
        ScrollViewReader { proxy in
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    if let sample = model.sample {
                        cell(FinderModel.sampleID, "Образец") { MaskShape(mask: sample.mask).fill() }
                    }
                    if !model.strokes.isEmpty {
                        cell(FinderModel.drawnID, "Рисунок") { MaskShape(mask: Mask(strokes: model.strokes, side: 80)).fill() }
                    }
                    ForEach(Item.all) { item in
                        cell(item.id, item.name) {
                            ItemShape(item: item).fill(style: FillStyle(eoFill: true)).rotationEffect(.degrees(item.tilted ? 40 : 0))
                        }
                    }
                }
                .padding(.horizontal, 16)
            }
            .padding(.horizontal, -16)
            .onAppear { proxy.scrollTo(model.itemID, anchor: .center) }
            .onChange(of: model.itemID) { id in withAnimation { proxy.scrollTo(id, anchor: .center) } }
        }
    }

    private func cell<Figure: View>(_ id: String, _ name: String, @ViewBuilder figure: () -> Figure) -> some View {
        let on = model.itemID == id
        return Button { model.select(id) } label: {
            VStack(spacing: 6) {
                figure().frame(width: 46, height: 46)
                Text(name).font(.caption.weight(.medium)).lineLimit(1).minimumScaleFactor(0.8)
            }
            .frame(width: 84, height: 82)
            .foregroundColor(on ? .sun : .ink)
            .background(on ? Color.ink : Color.cut, in: RoundedRectangle(cornerRadius: 10))
        }
        .id(id)
        .accessibilityAddTraits(on ? .isSelected : [])
    }
}

struct ItemShape: Shape {
    let item: Item
    func path(in rect: CGRect) -> Path {
        var path = Path()
        let k = min(rect.width, rect.height) / 100
        for polygon in item.views[0] {
            let points = stride(from: 0, to: polygon.count - 1, by: 2).map {
                CGPoint(x: rect.minX + CGFloat(polygon[$0]) * k, y: rect.minY + CGFloat(polygon[$0 + 1]) * k)
            }
            path.addLines(points)
            path.closeSubpath()
        }
        return path
    }
}

/// Силуэт из пикселей: строки маски одинаковых значений склеены в полоски.
struct MaskShape: Shape {
    let mask: Mask
    func path(in rect: CGRect) -> Path {
        var path = Path()
        let k = min(rect.width / CGFloat(mask.w), rect.height / CGFloat(mask.h))
        let ox = rect.midX - CGFloat(mask.w) * k / 2, oy = rect.midY - CGFloat(mask.h) * k / 2
        for y in 0..<mask.h {
            var x = 0
            while x < mask.w {
                guard mask.bits[y * mask.w + x] != 0 else { x += 1; continue }
                let start = x
                while x < mask.w && mask.bits[y * mask.w + x] != 0 { x += 1 }
                path.addRect(CGRect(x: ox + CGFloat(start) * k, y: oy + CGFloat(y) * k, width: CGFloat(x - start) * k, height: k + 0.3))
            }
        }
        return path
    }
}
