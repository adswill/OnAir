// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

import SwiftUI

@main
struct OnAirApp: App {
    @StateObject private var radio = RadioModel()
    var body: some Scene {
        WindowGroup {
            if radio.connected { ReceiverView(radio: radio) } else { ConnectView(radio: radio) }
        }
    }
}
