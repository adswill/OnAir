// DVB-NIP through the whole chain: the generator puts the announcement channel, a gateway configuration session and a media session into GSE-Lite
// (and into GSE with fragments, and GSE-HEM) on a DVB-S2 carrier; the receiver finds the carrier, de-encapsulates, reads the FLUTE sessions and
// must give back the files byte for byte and the documents (network, services, gateway sessions) with the content that was sent.
#include "nip_run.h"
#include "../common/jobs.h"
#include <atomic>
#include <cstdio>

using namespace niptest;
using testjobs::jprintf;

static std::atomic<int> fails{0};
#define CHECK(c, ...) do { if (!(c)) { jprintf("FAIL: "); jprintf(__VA_ARGS__); jprintf("\n"); fails++; } } while (0)

int main() {
    testjobs::Jobs jobs;
    struct K { GseKind kind; const char* name; };
    for (K k : {K{GseKind::Lite, "GSE-Lite"}, K{GseKind::Standard, "GSE with fragments"}, K{GseKind::Hem, "GSE-HEM"}}) jobs.add([k] {
        dvbs::DvbsSignalConfig c = nipSignalConfig(k.kind, 4e6, dvbs::s2QefEsN0(dvbs::kQpsk, 5, false) + 4.0);
        const NipRun r = runNip(c, k.kind, AlcParams(), AlcParams(), true, 4.0);
        const DvbNipTelemetry& t = r.tel;
        jprintf("  %-20s %d of %d files, %zu sessions, %llu IP packets, %llu UDP, phy %s %s %s\n", k.name, r.filesOk, r.filesTotal, t.sessions.size(), (unsigned long long)t.ipPackets,
                (unsigned long long)t.udpDatagrams, t.phy.modulationName.c_str(), t.phy.codeRate.c_str(), t.phy.signalNote.c_str());
        CHECK(t.phy.standard == 2 && t.phy.modulationName == "QPSK" && t.phy.codeRate == "2/3", "%s: the physical layer is found: standard %d %s %s", k.name, t.phy.standard, t.phy.modulationName.c_str(), t.phy.codeRate.c_str());
        CHECK(t.gseFrames > 20 && t.ipPackets > 50, "%s: GSE frames %llu, IP packets %llu", k.name, (unsigned long long)t.gseFrames, (unsigned long long)t.ipPackets);
        CHECK(t.announcement && t.announceSource == "10.20.0.1", "%s: announcement channel from %s", k.name, t.announceSource.c_str());
        CHECK(t.sessions.size() == 3 && t.sessions[0].announcement && t.sessions[0].fdtInstances > 0, "%s: %zu sessions", k.name, t.sessions.size());
        CHECK(r.filesOk == r.filesTotal, "%s: %d of %d files byte for byte", k.name, r.filesOk, r.filesTotal);
        CHECK(r.docs, "%s: documents (nif %d sif %d gateway %d, %zu networks, %zu services, %zu gateway sessions)", k.name, t.haveNif, t.haveSif, t.haveGateway, t.nif.networks.size(), t.serviceCount, t.gateway.sessions.size());
        CHECK(t.dataValid && t.state == 2, "%s: data valid, locked (state %d)", k.name, t.state);
        size_t kinds = 0;
        for (const auto& f : t.files) kinds += f.complete && (f.kind == "nif" || f.kind == "sif" || f.kind == "servicelist" || f.kind == "gateway" || f.kind == "mpd");
        CHECK(kinds == 6, "%s: documents told apart: %zu", k.name, kinds);
    });
    jobs.run();
    printf(fails ? "dvbnip loop: FAILED (%d)\n" : "dvbnip loop: ok\n", fails.load());
    return fails ? 1 : 0;
}
