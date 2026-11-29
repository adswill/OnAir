// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Shared by the DVB-NIP signal tests: the test stream goes through the DVB-S2 generator, an optional fault, 8-bit quantisation like a HackRF, and the
// receiver; the result says which files came out byte for byte and what the receiver reported.
#pragma once
#include "dect2/dvbnip/dvbnip_gen.h"
#include "dect2/dvbnip/dvbnip_rx.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace niptest {
using namespace dect2;
using namespace dect2::dvbnip;

struct NipRun {
    DvbNipTelemetry tel;
    int filesOk = 0, filesTotal = 0;
    bool docs = false;              // NIF, SIF, service list and gateway configuration all read, with the content that was sent
    bool exact() const { return filesOk == filesTotal && docs; }
};

inline NipRun runNip(dvbs::DvbsSignalConfig c, GseKind kind, const AlcParams& ann, const AlcParams& other, bool fdtFirst, double secs,
                     const std::function<void(std::vector<cf32>&)>& fault = nullptr, double manualRs = 0, std::vector<std::string>* log = nullptr) {
    const NipTestStream t = makeTestStream();
    NipCarousel car(carouselDatagrams(t, ann, other, fdtFirst), kind);
    c.tx.gseField = car.field();
    c.tx.hem = kind == GseKind::Hem;
    dvbs::DvbsSignal sig(c);
    std::vector<cf32> x((size_t)(secs * c.sampleRate));
    sig.generate(x.data(), x.size());
    if (fault) fault(x);
    for (auto& v : x) {
        auto q = [](float a) { return std::round(std::min(127.f, std::max(-128.f, a * 128.f))) / 128.f; };
        v = cf32(q(v.real()), q(v.imag()));
    }
    DvbNipReceiver rx;
    rx.setBlocking(true);
    rx.configure(c.sampleRate);
    if (manualRs > 0) rx.setSymbolRate(manualRs);
    if (log) rx.setLogCallback([log](const std::string& s) { log->push_back(s); });
    uint64_t seq = 0;
    NipRun r;
    for (size_t i = 0; i < x.size(); i += 65536) {
        rx.feed(x.data() + i, std::min<size_t>(65536, x.size() - i));
        DvbNipTelemetry u;
        if (rx.telemetry(u, seq)) seq = u.seq;
    }
    rx.flush();
    rx.telemetry(r.tel, 0);
    for (const auto* v : {&t.announce, &t.configFiles, &t.mediaFiles})
        for (const AlcFile& f : *v) {
            std::vector<uint8_t> d;
            r.filesTotal++;
            if (rx.fileData(f.location, d) && d == f.data) r.filesOk++;
        }
    const DvbNipTelemetry& u = r.tel;
    r.docs = u.haveNif && u.haveSif && u.haveGateway && u.nif.networks.size() == 2 && u.nif.networks[0].streams.size() == 2 && u.nif.networks[0].streams[0].frequencyKHz == 1152300 &&
             u.serviceCount == 2 && u.serviceLists.size() == 1 && u.serviceLists[0].services[0].uri == t.list.services[0].uri && u.gateway.sessions.size() == 2 &&
             u.sif.streams.size() == 1 && u.sif.streams[0].uris == t.sif.streams[0].uris;
    return r;
}

} // namespace niptest
