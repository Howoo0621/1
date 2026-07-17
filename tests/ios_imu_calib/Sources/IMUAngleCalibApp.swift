import SwiftUI
import UIKit

@main
struct IMUAngleCalibApp: App {
    var body: some Scene {
        WindowGroup {
            ContentView()
                // Keep the screen awake through long sweeps/records.
                .onAppear { UIApplication.shared.isIdleTimerDisabled = true }
                .onDisappear { UIApplication.shared.isIdleTimerDisabled = false }
        }
    }
}
