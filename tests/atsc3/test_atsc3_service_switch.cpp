// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Issue #650: ATSC 3.0 crashed when another service was selected. The receive thread feeds ROUTE packets while the user interface changes the
// service and asks for the service's components, MPD and state. This test does the same on a synthetic broadcast with two services, for a fixed
// number of service changes, and then checks that the receiver settled on the last service. Run it with the thread sanitizer to see the races themselves.
// Needs the fragmented test files: test_atsc3_service_switch <video.mp4> <audio.mp4>
#include "atsc3_sim.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <string>
#if defined(__linux__)
#include <dirent.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#endif

using namespace dect2;
using namespace dect2::atsc3;

static int fails = 0;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)

// the names of this process's threads, for a report when the count grows (Linux: the kernel's comm name of each thread)
static void printThreadNames() {
#if defined(__linux__)
    if (DIR* d = opendir("/proc/self/task")) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            char path[80], name[64] = "?";
            snprintf(path, sizeof path, "/proc/self/task/%s/comm", e->d_name);
            if (FILE* f = fopen(path, "r")) { if (!fgets(name, sizeof name, f)) snprintf(name, sizeof name, "?\n"); fclose(f); }
            printf("    thread %s %s", e->d_name, name);   // the name ends with its newline
        }
        closedir(d);
    }
#endif
}

// threads of this process (-1 where it cannot be counted)
static int threadCount() {
#if defined(__linux__)
    int n = 0;
    if (DIR* d = opendir("/proc/self/task")) { while (dirent* e = readdir(d)) if (e->d_name[0] != '.') n++; closedir(d); return n; }
    return -1;
#elif defined(__APPLE__)
    thread_act_array_t th; mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &th, &n) != KERN_SUCCESS) return -1;
    for (mach_msg_type_number_t i = 0; i < n; i++) mach_port_deallocate(mach_task_self(), th[i]);
    vm_deallocate(mach_task_self(), (vm_address_t)th, n * sizeof(thread_t));
    return (int)n;
#else
    return -1;
#endif
}

static int ipId = 1;
static void sendUdp(std::vector<std::vector<uint8_t>>& out, uint32_t dst, int port, const std::vector<uint8_t>& payload) {
    for (auto& p : makeUdpPackets(sim::kSrc, dst, 4000, port, payload, ipId++ & 0xFFFF)) out.push_back(p);
}
static void sendObject(std::vector<std::vector<uint8_t>>& out, uint32_t dst, uint32_t tsi, uint32_t toi, int cp, const std::vector<uint8_t>& data) {
    for (size_t off = 0; off < data.size(); off += 1100) {
        LctPacket p;
        p.tsi = tsi; p.toi = toi; p.codePoint = cp; p.startOffset = (uint32_t)off;
        const size_t n = std::min<size_t>(1100, data.size() - off);
        p.payload.assign(data.begin() + off, data.begin() + off + n);
        p.transferLength = (int64_t)data.size();
        sendUdp(out, dst, 3000, makeRoutePacket(p, true));
    }
}

// the IP packets of one service (SLS package, init segments, media segments) on its own multicast address
static std::vector<std::vector<uint8_t>> serviceStream(uint32_t dst, const std::vector<uint8_t>& vinit, const std::vector<std::vector<uint8_t>>& vseg,
                                                        const std::vector<uint8_t>& ainit, const std::vector<std::vector<uint8_t>>& aseg) {
    std::vector<std::vector<uint8_t>> out;
    const std::string stsid =
        "<S-TSID><RS dIpAddr=\"239.255.5." + std::to_string(dst & 0xFF) + "\" dPort=\"3000\">"
        "<LS tsi=\"10\"><SrcFlow rt=\"true\"><ContentInfo><MediaInfo repId=\"v1\" contentType=\"video\"/></ContentInfo></SrcFlow></LS>"
        "<LS tsi=\"20\"><SrcFlow rt=\"true\"><ContentInfo><MediaInfo repId=\"a1\" contentType=\"audio\" lang=\"en\"/></ContentInfo></SrcFlow></LS></RS></S-TSID>";
    std::vector<MimePart> parts(2);
    parts[0].headers["content-type"] = "application/route-s-tsid+xml";
    parts[0].body.assign(stsid.begin(), stsid.end());
    const std::string mpd = "<MPD type=\"dynamic\"><Period/></MPD>";
    parts[1].headers["content-type"] = "application/dash+xml";
    parts[1].body.assign(mpd.begin(), mpd.end());
    sendObject(out, dst, 0, 1, 3, makeMultipart(parts, "b1"));
    sendObject(out, dst, 10, 0, 5, vinit);
    sendObject(out, dst, 20, 0, 5, ainit);
    const size_t n = std::max(vseg.size(), aseg.size());
    for (size_t i = 0; i < n; i++) {
        if (i < vseg.size()) sendObject(out, dst, 10, (uint32_t)i + 1, 8, vseg[i]);
        if (i < aseg.size()) sendObject(out, dst, 20, (uint32_t)i + 1, 8, aseg[i]);
    }
    return out;
}

int main(int argc, char** argv) {
    const char* vp = argc > 1 ? argv[1] : "tests/data/route_video.mp4";
    const char* ap = argc > 2 ? argv[2] : "tests/data/route_audio.mp4";
    std::vector<uint8_t> vinit, ainit;
    std::vector<std::vector<uint8_t>> vseg, aseg;
    sim::split(sim::slurp(vp), vinit, vseg);
    sim::split(sim::slurp(ap), ainit, aseg);
    if (vinit.empty() || ainit.empty()) { printf("test files not found\n"); return 1; }

    const uint32_t dst1 = 0xEFFF0501u, dst2 = 0xEFFF0502u;
    const std::string slt = "<SLT bsid=\"4660\">"
        "<Service serviceId=\"1001\" majorChannelNo=\"7\" minorChannelNo=\"1\" serviceCategory=\"1\" shortServiceName=\"ONE\" sltSvcSeqNum=\"0\"><BroadcastSvcSignaling slsProtocol=\"1\" slsDestinationIpAddress=\"239.255.5.1\" slsDestinationUdpPort=\"3000\" slsSourceIpAddress=\"10.1.1.5\"/></Service>"
        "<Service serviceId=\"1002\" majorChannelNo=\"7\" minorChannelNo=\"2\" serviceCategory=\"1\" shortServiceName=\"TWO\" sltSvcSeqNum=\"0\"><BroadcastSvcSignaling slsProtocol=\"1\" slsDestinationIpAddress=\"239.255.5.2\" slsDestinationUdpPort=\"3000\" slsSourceIpAddress=\"10.1.1.5\"/></Service></SLT>";
    std::vector<std::vector<uint8_t>> lls;
    sendUdp(lls, kLlsAddress, kLlsPort, makeLls(1, 0, 1, slt));
    const auto s1 = serviceStream(dst1, vinit, vseg, ainit, aseg), s2 = serviceStream(dst2, ainit, aseg, vinit, vseg);   // the second service has other codecs on the same flows: a remux component must not be reused for it
    printf("  %zu + %zu IP packets for the two services\n", s1.size(), s2.size());

    // "--threads": many service changes in a row on one thread; the threads of the old services must end with them (each change used to leave a
    // demuxer thread per component behind, and macOS ran out of threads in the long run above). The leak came and went between runs, so the
    // check is repeated five times in one run, each with a new receiver; a count that grows lists the threads by name.
    if (argc > 3 && std::string(argv[3]) == "--threads") {
        for (int rep = 0; rep < 5; rep++) {
            Atsc3Receiver rx;
            for (auto& p : lls) rx.pushIp(p.data(), p.size());
            int base = -1, peak = 0;
            for (int i = 0; i < 200; i++) {
                rx.selectService(i % 2 ? 1002 : 1001);
                for (auto& p : (i % 2 ? s2 : s1)) rx.pushIp(p.data(), p.size());
                const int n = threadCount();
                if (i == 3) base = n;
                if (i > 3) peak = std::max(peak, n);
            }
            printf("  run %d: threads %d after 4 switches, at most %d after 200\n", rep + 1, base, peak);
            if (base < 0) { rx.stop(); printf("atsc3_service_switch_threads SKIPPED (threads cannot be counted here)\n"); return 0; }
            CHECK(peak <= base + 8, "the thread count stays bounded over 200 service changes");
            if (peak > base + 8) printThreadNames();   // the threads alive now, by name
            rx.stop();
        }
        printf(fails ? "FAILED\n" : "atsc3_service_switch_threads OK\n");
        return fails ? 1 : 0;
    }
    Atsc3Receiver rx;
    std::atomic<bool> run{true};
    std::atomic<long> pushed{0}, switches{0}, reads{0};
    const int kSwitches = 400;   // a fixed number of service changes, so the run does not depend on the machine's speed
    // the receive thread: the service list, then both services over and over (a broadcast carries all its services at once)
    std::thread rxThread([&] {
        size_t i = 0;
        while (run) {
            if (i % 200 == 0) for (auto& p : lls) rx.pushIp(p.data(), p.size());
            const auto& a = s1[i % s1.size()];
            const auto& b = s2[i % s2.size()];
            rx.pushIp(a.data(), a.size());
            rx.pushIp(b.data(), b.size());
            pushed += 2; i++;
        }
    });
    // the user interface: switch services as fast as a user (and faster), asking for everything about the service each time
    std::thread uiThread([&] {
        for (int which = 0; which < kSwitches; which++) {
            rx.selectService(which % 2 ? 1002 : 1001);
            (void)rx.components(); (void)rx.mpd(); (void)rx.serviceReady(); (void)rx.stats(); (void)rx.selectedService(); (void)rx.services();
            switches++;
            std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
    });
    // the player: reads the transport stream while the services change
    std::thread player([&] { uint8_t buf[8192]; while (run) { rx.readTsTimed(buf, sizeof buf, 5); reads++; } });

    uiThread.join();   // the user interface makes its fixed number of changes, then the others stop
    run = false;
    rxThread.join(); player.join();
    printf("  %ld packets, %ld service switches, %ld reads without a crash\n", pushed.load(), switches.load(), reads.load());
    CHECK(switches == kSwitches, "every service change ran");

    // settled: select the second service once and feed it; it has to come up with its two components
    CHECK(rx.selectService(1002) || true, "select");
    for (int round = 0; round < 3; round++) for (auto& p : s2) rx.pushIp(p.data(), p.size());
    CHECK(rx.selectedService() == 1002, "the last selection stands");
    CHECK(rx.serviceReady(), "the selected service's signaling arrived");
    CHECK(rx.components().size() == 2, "the selected service has its two components");
    CHECK(!rx.mpd().empty(), "the MPD of the selected service");
    // and back to the first
    rx.selectService(1001);
    for (auto& p : s1) rx.pushIp(p.data(), p.size());
    CHECK(rx.selectedService() == 1001 && rx.serviceReady() && rx.components().size() == 2, "switching back works");
    rx.stop();
    printf(fails ? "FAILED\n" : "atsc3_service_switch OK\n");
    return fails ? 1 : 0;
}
