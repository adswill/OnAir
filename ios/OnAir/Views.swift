// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

import SwiftUI

struct ConnectView: View {
    @ObservedObject var radio: RadioModel
    @State private var kind = SourceKind.synthetic
    @State private var host = "192.168.1.10"
    @State private var port = "1234"
    var body: some View {
        NavigationStack {
            Form {
                Picker("Source", selection: $kind) { ForEach(SourceKind.allCases) { Text($0.rawValue).tag($0) } }
                if kind != .synthetic {
                    TextField("Host", text: $host).textInputAutocapitalization(.never).autocorrectionDisabled()
                    TextField("Port", text: $port).keyboardType(.numberPad)
                }
                Picker("Mode", selection: $radio.mode) { ForEach(ModeKind.allCases) { Text($0.rawValue).tag($0) } }.pickerStyle(.segmented)
                Button("Connect") {
                    radio.connect(kind: kind, host: host, port: Int(port) ?? (kind == .spyServer ? 5555 : 1234))
                }
                if !radio.error.isEmpty { Text(radio.error).foregroundStyle(.red) }
            }
            .navigationTitle("OnAir")
        }
    }
}

struct ReceiverView: View {
    @ObservedObject var radio: RadioModel
    @State private var dragStart: Double?
    var body: some View {
        VStack(spacing: 8) {
            HStack {
                Button("Disconnect") { radio.disconnect() }
                Spacer()
                Text(String(format: "%.3f MHz", radio.centreHz / 1e6)).font(.title2.monospacedDigit())
            }.padding(.horizontal)
            Picker("Mode", selection: Binding(get: { radio.mode }, set: { radio.setMode($0) })) {
                ForEach(ModeKind.allCases) { Text($0.rawValue).tag($0) }
            }.pickerStyle(.segmented).padding(.horizontal)
            GeometryReader { geo in
                VStack(spacing: 0) {
                    SpectrumLine(values: radio.spectrum).frame(height: geo.size.height * 0.35)
                    if let img = radio.waterfall {
                        Image(decorative: img, scale: 1).resizable().interpolation(.none).frame(maxHeight: .infinity)
                    } else { Color.black }
                }
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 2).onChanged { g in
                    if dragStart == nil { dragStart = radio.centreHz }
                    radio.tune((dragStart ?? radio.centreHz) - g.translation.width / geo.size.width * radio.spanHz)
                }.onEnded { _ in dragStart = nil })
            }
            if !radio.summary.isEmpty {
                Text(radio.summary).font(.footnote.monospacedDigit()).lineLimit(3).padding(.horizontal)
            }
            Text("Drag the spectrum to tune").font(.footnote).foregroundStyle(.secondary)
        }
    }
}

struct SpectrumLine: View {
    let values: [Float]
    var body: some View {
        Canvas { ctx, size in
            var p = Path()
            let n = values.count
            for i in 0..<n {
                let x = size.width * CGFloat(i) / CGFloat(max(1, n - 1))
                let t = CGFloat(max(0, min(1, (values[i] + 110) / 80)))
                let pt = CGPoint(x: x, y: size.height * (1 - t))
                if i == 0 { p.move(to: pt) } else { p.addLine(to: pt) }
            }
            ctx.stroke(p, with: .color(.green), lineWidth: 1)
        }.background(Color.black)
    }
}
