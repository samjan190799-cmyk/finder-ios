import SwiftUI

struct DrawView: View {
    @Environment(\.dismiss) private var dismiss
    @State private var strokes: [[CGPoint]]
    @State private var active = false
    private let onUse: ([[CGPoint]]) -> Void

    init(strokes: [[CGPoint]], onUse: @escaping ([[CGPoint]]) -> Void) {
        _strokes = State(initialValue: strokes)
        self.onUse = onUse
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                Text("Нарисуйте предмет").font(.title2.bold())
                Spacer()
                Button { dismiss() } label: { Image(systemName: "xmark").font(.headline).frame(width: 44, height: 44) }
                    .accessibilityLabel("Закрыть")
            }
            Text("Обведите контур, как он выглядит сверху. Контур внутри контура станет отверстием.")
                .font(.subheadline)
                .fixedSize(horizontal: false, vertical: true)
            pad
            HStack(spacing: 8) {
                Button("Отменить") { _ = strokes.popLast() }
                    .buttonStyle(SolidButton(fill: .cut, text: .ink))
                Button("Стереть") { strokes = [] }
                    .buttonStyle(SolidButton(fill: .cut, text: .ink))
                Button("Искать") { onUse(strokes); dismiss() }
                    .buttonStyle(SolidButton())
            }
            .disabled(strokes.isEmpty)
            Spacer(minLength: 0)
        }
        .foregroundColor(.ink)
        .padding(16)
        .background(Color.paper.ignoresSafeArea())
        .interactiveDismissDisabled() // иначе штрих вниз закрывал бы лист
    }

    private var pad: some View {
        GeometryReader { geo in
            let side = max(geo.size.width, 1)
            ZStack {
                Color.sun
                if !active && !strokes.isEmpty {
                    MaskShape(mask: Mask(strokes: strokes)).fill(Color.ink.opacity(0.28))
                }
                Path { path in
                    for stroke in strokes {
                        path.addLines(stroke.map { CGPoint(x: $0.x * side, y: $0.y * side) })
                    }
                }
                .stroke(Color.ink, style: StrokeStyle(lineWidth: side * 0.035, lineCap: .round, lineJoin: .round))
            }
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { value in
                    let p = CGPoint(x: min(0.97, max(0.03, value.location.x / side)), y: min(0.97, max(0.03, value.location.y / side)))
                    if !active {
                        active = true
                        strokes.append([p])
                    } else if let last = strokes.last?.last, hypot(last.x - p.x, last.y - p.y) > 0.008 {
                        strokes[strokes.count - 1].append(p)
                    }
                }
                .onEnded { _ in active = false })
        }
        .aspectRatio(1, contentMode: .fit)
        .clipShape(RoundedRectangle(cornerRadius: 12))
        .accessibilityLabel("Поле для рисования")
    }
}
