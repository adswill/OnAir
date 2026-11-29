// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

import AVFoundation
import SwiftUI

enum SourceKind: String, CaseIterable, Identifiable {
    case synthetic = "Test signal", rtlTcp = "rtl_tcp", spyServer = "SpyServer"
    var id: String { rawValue }
}
enum ModeKind: String, CaseIterable, Identifiable {
    case fm = "FM", am = "AM"
    var id: String { rawValue }
    var coreId: String { self == .fm ? "fm" : "am" }
    var defaultMHz: Double { self == .fm ? 100.0 : 1.0 }
}

/// The engine, the spectrum and waterfall rows, and the sound output.
final class RadioModel: ObservableObject {
    static let bins = 512, rows = 160
    @Published var connected = false
    @Published var error = ""
    @Published var mode: ModeKind = .fm
    @Published var centreHz = 100e6
    @Published var spanHz = 4e6
    @Published var spectrum = [Float](repeating: -120, count: RadioModel.bins)
    @Published var waterfall: CGImage?
    @Published var summary = ""
    private var rowsData = [[Float]]()
    private var timer: Timer?
    private let audio = AVAudioEngine()

    init() { _ = onair_init(nil) }

    func connect(kind: SourceKind, host: String, port: Int) {
        error = ""
        _ = onair_set_mode(mode.coreId)
        centreHz = mode.defaultMHz * 1e6
        let msg: UnsafePointer<CChar>?
        switch kind {
        case .synthetic: msg = onair_start_synthetic(centreHz)
        case .rtlTcp: msg = host.withCString { onair_start_rtltcp($0, Int32(port), centreHz) }
        case .spyServer: msg = host.withCString { onair_start_spyserver($0, Int32(port), centreHz) }
        }
        if let m = msg { error = String(cString: m); return }
        startAudio()
        timer = Timer.scheduledTimer(withTimeInterval: 1.0 / 20, repeats: true) { [weak self] _ in self?.poll() }
        connected = true
    }

    func disconnect() {
        timer?.invalidate(); timer = nil
        audio.stop()
        onair_stop()
        rowsData.removeAll(); waterfall = nil
        connected = false
    }

    func setMode(_ m: ModeKind) {
        mode = m
        _ = onair_set_mode(m.coreId)
        centreHz = m.defaultMHz * 1e6
        onair_tune(centreHz)
    }

    func tune(_ hz: Double) {
        centreHz = max(1e5, hz)
        onair_tune(centreHz)
    }

    private func startAudio() {
        let session = AVAudioSession.sharedInstance()
        try? session.setCategory(.playback)
        try? session.setActive(true)
        let format = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 48000, channels: 2, interleaved: true)!
        let node = AVAudioSourceNode(format: format) { _, _, frames, abl -> OSStatus in
            let list = UnsafeMutableAudioBufferListPointer(abl)
            if let p = list.first?.mData?.assumingMemoryBound(to: Float.self) { _ = onair_audio_pull(p, frames, 2) }
            return noErr
        }
        audio.attach(node)
        audio.connect(node, to: audio.mainMixerNode, format: format)
        try? audio.start()
    }

    private func poll() {
        var line = [Float](repeating: 0, count: RadioModel.bins)
        var meta = [Double](repeating: 0, count: 4)
        if onair_spectrum(&line, Int32(RadioModel.bins), &meta) != 0 {
            spectrum = line
            if meta[1] > 0 { spanHz = meta[1] }
            rowsData.append(line)
            if rowsData.count > RadioModel.rows { rowsData.removeFirst() }
            waterfall = Self.render(rowsData)
        }
        if let j = onair_telemetry_json() {
            let text = String(cString: j); onair_free(j)
            summary = Self.statusLine(json: text, mode: mode)
        }
    }

    /// One line from the core's telemetry JSON: mode, lock state, signal level, then the mode's summary (the decoded text, e.g. the RDS name).
    static func statusLine(json: String, mode: ModeKind) -> String {
        guard let d = json.data(using: .utf8), let o = try? JSONSerialization.jsonObject(with: d) as? [String: Any] else { return mode.rawValue }
        var parts = [mode.rawValue]
        if let cards = o["cards"] as? [[String]] {
            for c in cards where c.count == 2 && (c[0] == "State" || c[0] == "Level" || c[0] == "SNR") { parts.append(c[1]) }
        }
        if let sum = o["summary"] as? String, !sum.isEmpty { parts.append(sum) }
        return parts.joined(separator: " · ")
    }

    /// Waterfall: newest row on top, dBFS -110 ... -30 mapped to a blue - yellow - white ramp.
    static func render(_ data: [[Float]]) -> CGImage? {
        let w = bins, h = data.count
        var px = [UInt8](repeating: 255, count: w * h * 4)
        for (r, row) in data.reversed().enumerated() {
            for x in 0..<w {
                let t = max(0, min(1, (row[x] + 110) / 80))
                let i = (r * w + x) * 4
                px[i] = UInt8(255 * min(1, t * 2))
                px[i + 1] = UInt8(255 * max(0, min(1, t * 2 - 0.5)))
                px[i + 2] = UInt8(255 * (t < 0.5 ? 0.3 + t : max(0, 1.6 - t * 2) ))
            }
        }
        let provider = CGDataProvider(data: Data(px) as CFData)!
        return CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4,
                       space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                       provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
    }
}
