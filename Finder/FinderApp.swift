import SwiftUI

@main
struct FinderApp: App {
    var body: some Scene {
        WindowGroup {
            ContentView()
                .preferredColorScheme(.light)
                .tint(.ink)
        }
    }
}

extension Color {
    static let sun = Color(red: 1, green: 0.827, blue: 0.098)
    static let cut = Color(red: 0.914, green: 0.737, blue: 0)
    static let ink = Color(red: 0.09, green: 0.082, blue: 0.059)
    static let paper = Color(red: 1, green: 0.992, blue: 0.957)
}
