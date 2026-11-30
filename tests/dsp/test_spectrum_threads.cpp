// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The spectrum thread feeds while another thread takes frames and changes the settings (resize, reset, sample rate, fast rows, blocks per
// frame): no crash, no frame of a wrong size or a torn value, every setting applied in the order it was asked. Run it under ThreadSanitizer
// to check the locking (DECT2_SANITIZE_THREAD).
//
// Deterministic: the work is counted, never timed. The feeder makes a fixed number of batches of feed() calls; the settings schedule is
// generated from a fixed seed before the threads start. The two threads hand over through an atomic counter, and every wait has a 20 s
// deadline, so only a real stall fails. The consumer takes exactly one frame per batch (it waits for it), so at least kBatches frames
// must come out, whatever the scheduling.
#include "dect2/dsp/spectrum.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>
using namespace dect2;
static int fails = 0;
static void check(bool ok, const char* w) { if (!ok) { printf("FAIL: %s\n", w); fails++; } }

namespace {
constexpr int kOps = 40;               // settings changes, applied in this order
constexpr int kBatches = kOps + 1;     // batch 0 before the first change, then one batch after each change
constexpr int kFeedsPerBatch = 25;     // feed() calls per batch
constexpr size_t kChunk = size_t(1) << 15;
constexpr auto kDeadline = std::chrono::seconds(20);

enum class Kind { Resize, Reset, SampleRate, FastRowsOn, FastRowsOff, BlocksPerFrame };
struct Step { Kind kind; size_t n; double fs; double rps; };

// Waits until pred() holds, or the deadline passes; returns whether it held.
template <class Pred> bool waitUntil(Pred pred) {
    const auto t = std::chrono::steady_clock::now();
    while (!pred()) {
        if (std::chrono::steady_clock::now() - t > kDeadline) return false;
        std::this_thread::yield();
    }
    return true;
}
} // namespace

int main() {
    SpectrumAnalyzer an(4096);
    an.setSampleRate(2.4e6);
    std::vector<cf32> chunk(kChunk);
    std::mt19937 rng(9);
    std::uniform_real_distribution<float> u(-0.1f, 0.1f);
    for (auto& c : chunk) c = cf32(u(rng), u(rng));

    // The settings schedule, fixed before the threads start.
    std::mt19937 q(3);
    std::vector<Step> steps;
    for (int i = 0; i < kOps; i++) {
        switch (q() % 6) {
            case 0: steps.push_back({Kind::Resize, size_t(1024) << (q() % 5), 0, 0}); break;
            case 1: steps.push_back({Kind::Reset, 0, 0, 0}); break;
            case 2: steps.push_back({Kind::SampleRate, 0, (q() % 2) ? 2.4e6 : 48000.0, 0}); break;
            case 3: steps.push_back({Kind::FastRowsOn, 0, (q() % 2) ? 2.4e6 : 48000.0, 50.0 + (q() % 450)}); break;
            case 4: steps.push_back({Kind::FastRowsOff, 0, 0, 0}); break;
            default: steps.push_back({Kind::BlocksPerFrame, 1 + q() % 4, 0, 0}); break;
        }
    }

    // The feeder may run feed() calls with index below `allowed` only: the consumer opens batch b when it is ready for it.
    std::atomic<int> allowed{kFeedsPerBatch};
    std::atomic<int> fed{0};
    std::thread prod([&] {
        for (int i = 0; i < kBatches * kFeedsPerBatch; i++) {
            if (!waitUntil([&] { return i < allowed.load(std::memory_order_acquire); })) return;
            an.feed(chunk.data(), chunk.size());
            fed.store(i + 1, std::memory_order_release);
        }
    });

    int frames = 0, rows = 0, badFrames = 0, applied = 0;
    size_t expectN = 4096;       // the transform size in force (the consumer is the only thread that changes it)
    size_t expectBlocks = 2;     // blocks per frame in force (kDefaultBlocks)
    uint64_t lastSeq = 0;
    SpectrumFrame f;
    std::vector<float> r;
    size_t bins = 0;
    double dt = 0;
    uint64_t dropped = 0;
    bool waitedOk = true;

    for (int b = 0; b < kBatches; b++) {
        waitedOk = waitUntil([&] { return fed.load(std::memory_order_acquire) >= (b + 1) * kFeedsPerBatch; }) && waitedOk;
        // batch b is fed: take its frame (only once the feeder has put it out), then check the fast rows
        bool got = waitUntil([&] { return an.takeFrame(f); });
        check(got, "batch produced a frame");
        if (got) {
            frames++;
            const size_t n = f.dbfs.size();
            bool ok = n == expectN && n >= 1024 && n <= SpectrumAnalyzer::kMaxFft && (n & (n - 1)) == 0;
            ok = ok && f.seq > lastSeq;   // frames come out in order, none twice
            lastSeq = f.seq;
            for (float v : f.dbfs) if (!std::isfinite(v) || v < -141.0f || v > 20.0f) { ok = false; break; }   // a torn or garbage value
            ok = ok && std::isfinite(f.stats.rmsDbfs) && f.stats.clipFraction >= 0.0f && f.stats.clipFraction <= 1.0f;
            if (!ok) badFrames++;
        }
        rows += (int)an.takeFastRows(r, bins, dt, dropped);
        if (!r.empty()) {
            check(bins >= 1024 && r.size() % bins == 0 && dt > 0, "fast rows have whole, sized rows");
        }
        if (b == kOps) break;

        // the change for the next batch, applied while the feeder waits for it
        const Step& s = steps[b];
        switch (s.kind) {
            case Kind::Resize: an.resize(s.n); expectN = s.n; check(an.fftSize() == s.n, "resize applied"); break;
            case Kind::Reset: an.reset(); break;
            case Kind::SampleRate: an.setSampleRate(s.fs); break;
            case Kind::FastRowsOn: an.setFastRows(s.rps, s.fs); break;
            case Kind::FastRowsOff: an.setFastRows(0, 0); break;
            case Kind::BlocksPerFrame: an.setBlocksPerFrame(s.n); expectBlocks = s.n; check(an.blocksPerFrame() == s.n, "blocks per frame applied"); break;
        }
        applied++;
        allowed.store((b + 2) * kFeedsPerBatch, std::memory_order_release);
    }

    prod.join();
    check(waitedOk, "feeder kept up with the consumer (no stall)");
    check(applied == kOps, "every settings change was applied");
    // the last value of each setting is the one in force
    size_t lastN = 4096, lastBlocks = 2;
    for (const Step& s : steps) {
        if (s.kind == Kind::Resize) lastN = s.n;
        if (s.kind == Kind::BlocksPerFrame) lastBlocks = s.n;
    }
    check(an.fftSize() == lastN, "final transform size is the last one asked for");
    check(an.blocksPerFrame() == lastBlocks, "final blocks per frame is the last one asked for");
    check(expectBlocks == lastBlocks, "blocks per frame tracked in order");
    check(badFrames == 0, "every frame has a valid size and no torn value");
    check(frames >= kBatches, "a frame came out of every batch");
    check(frames > 40, "frames kept coming while the settings changed");

    if (fails) printf("%d FAILED\n", fails);
    else printf("spectrum_threads: all passed (%d frames, %d fast-row rows)\n", frames, rows);
    return fails ? 1 : 0;
}
