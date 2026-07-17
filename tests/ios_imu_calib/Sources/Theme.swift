import SwiftUI

/// Design tokens — kept in the spirit of the tests/ios DCMotorBLE app.
enum Theme {
    static let bg = Color(red: 0.96, green: 0.96, blue: 0.94)
    static let card = Color.white
    static let ink = Color(red: 0.13, green: 0.15, blue: 0.16)
    static let sub = Color(red: 0.45, green: 0.47, blue: 0.48)
    static let accent = Color(red: 0.09, green: 0.44, blue: 0.32)
    static let warn = Color(red: 0.80, green: 0.32, blue: 0.10)
    static let good = Color(red: 0.12, green: 0.55, blue: 0.28)
    /// High-visibility red for record/stop controls.
    static let danger = Color(red: 0.86, green: 0.10, blue: 0.12)

    static let corner: CGFloat = 14
}

struct Card<Content: View>: View {
    let title: String
    @ViewBuilder var content: Content

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(title)
                .font(.system(size: 13, weight: .semibold))
                .foregroundColor(Theme.sub)
                .textCase(.uppercase)
                .kerning(0.8)
            content
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(14)
        .background(Theme.card)
        .cornerRadius(Theme.corner)
        .shadow(color: .black.opacity(0.05), radius: 4, y: 2)
    }
}

struct PrimaryButton: View {
    let label: String
    var color: Color = Theme.accent
    var enabled: Bool = true
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Text(label)
                .font(.system(size: 15, weight: .semibold))
                .frame(maxWidth: .infinity)
                .padding(.vertical, 11)
                .background(enabled ? color : Color.gray.opacity(0.35))
                .foregroundColor(.white)
                .cornerRadius(10)
        }
        .disabled(!enabled)
    }
}
