// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

import XCTest

final class BridgeTests: XCTestCase {
    func testSyntheticFmGivesSpectrumAndAudio() throws {
        XCTAssertEqual(onair_init(nil), 1)
        XCTAssertEqual(onair_set_mode("fm"), 1)
        if let e = onair_start_synthetic(100e6) { XCTFail(String(cString: e)); return }
        defer { onair_stop() }
        var bins = [Float](repeating: 0, count: 256)
        var gotSpectrum = false, gotAudio = false
        var audio = [Float](repeating: 0, count: 2048)
        let end = Date().addingTimeInterval(30)
        while Date() < end && !(gotSpectrum && gotAudio) {
            if !gotSpectrum { gotSpectrum = onair_spectrum(&bins, 256, nil) != 0 }
            if !gotAudio {
                let ch = onair_audio_pull(&audio, 1024, 2)
                gotAudio = ch > 0 && audio.contains { abs($0) > 1e-6 }
            }
            Thread.sleep(forTimeInterval: 0.02)
        }
        XCTAssertTrue(gotSpectrum, "no spectrum frame")
        XCTAssertTrue(gotAudio, "no FM audio samples")
    }
}
