// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hunt: the user gives a range, a target mode and a bandwidth; huntSetup() derives the step, dwell and confirm deadline from the mode's raster,
// symbol rate and the radio's usable span. The Hunter hops over the range with short looks (stage 1: a cheap candidate by power and width) and
// holds only on a mode PROOF (stage 2: the mode's own sync word, or carrier plus modulation for AM) found within the confirm deadline. A
// candidate with no proof costs one deadline, never stops the sweep, and is learned after repeats. Pure code; the radio is a sweep::SweepSource.
#pragma once
#include "dect2/fastscan/plan.h"
#include "dect2/scan/trace.h"
#include "dect2/sweep/sweep.h"
#include <functional>
#include "dect2/scan/spur_db.h"
#include <mutex>
#include <string>
#include <vector>

namespace dect2 {
namespace scan { struct ScanLearn; }
}

namespace dect2 {
namespace fastscan {

struct HuntTarget {
    std::string id;          // "pocsag", "dmr", "p25", "nxdn", "am"
    std::string name;
    double rasterHz = 12500; // channel raster (step between channels)
    double bwHz = 12500;     // channel width
    double symRate = 0;      // symbols per second of the first rate (POCSAG also tries 512 and 2400); 0 for AM
    double confirmSec = 0.15;// the proof deadline
    // hold policy once proven: voice = until the carrier drops + the hang; data = until minFrames decoded, or idleSec without a frame
    bool voice = false;
    int minFrames = 3;
    double idleSec = 5;
};
// To add a mode: one row in huntTargets() (hunt.cpp: id, raster, bw, symbol rate, confirm, hold policy) and one proof in proveTarget() (hunt.cpp),
// plus the id -> decoder key in Handoff::decoderKey(); the Scan menu, the sweep and the hand-off need nothing else.
// kHuntAnyId is not a mode: it runs every other registered proof in registry order and holds on the first one that proves.
inline constexpr const char* kHuntAnyId = "any";
inline constexpr const char* kHuntSweepId = "sweep";   // sweep only: nothing is proven, the radio never stops, every signal is listed
const std::vector<HuntTarget>& huntTargets();
const HuntTarget* huntTarget(const std::string& id);   // nullptr when unknown

struct HuntSetup {
    double stepHz = 0;       // hop spacing: the radio's usable span
    double channelHz = 0;    // channel raster
    double dwellSec = 0;     // one look
    double settleSec = 0;    // discarded after a retune
    double confirmSec = 0;   // the proof deadline
    int hops = 0;
    double sweepSec = 0;     // one pass over the range, no candidates
    double hopsPerSec = 0;
};
// userBwHz > 0 overrides the target's channel width (and raster when wider). settleSec < 0: the radio profile's retune time.
HuntSetup huntSetup(const FreqRange& range, const HuntTarget& t, double userBwHz, const RadioProfile& r, double settleSec = -1);

// The hop rate the fast hop path reaches: 1 / (settle + USB block + look). blockBytes: the scan-mode USB transfer (16 KiB; 256 KiB in normal
// streaming), bytesPerSample 2 (8-bit IQ).
double fastHopSec(const RadioProfile& r, double settleSec, double blockBytes, double lookSec);

// ---- stage 2: proof ----
struct Proof { bool ok = false; double score = 0; std::string what; std::string mode; int hits = 0; bool pending = false; };   // mode: the proving target's id (empty unless ok); hits: sync hits over the windows; pending: AM carrier without modulation (yet), retry later, not a failed proof
// iq: a capture at rateHz of the hop; offHz: the channel's offset from the centre. The deadline is the caller's (how much it captured).
Proof proveTarget(const HuntTarget& t, const cf32* iq, size_t n, double rateHz, double offHz);

// ---- stage 1 ----
// peakOffHz: the strongest bin under the peak. offHz is the channel centre, which wanders over a flat top from pass to pass; the learned
// state (spurs, combs, lockouts) is keyed on peakOffHz so a steady carrier keeps one place.
struct HuntCandidate { double offHz = 0, snrDb = 0, bwHz = 0, peakOffHz = 0; };
struct SweepSignal { double offHz = 0, snrDb = 0, bwHz = 0; };   // sweep only: one signal of a hop, any width
std::vector<SweepSignal> sweepSignals(const std::vector<double>& hopPowerSpectrum, double rateHz, double thresholdDb);

// ---- a candidate no proof confirmed: an unknown Found row ----
// guess: the mode id whose partial proof scored at least kHuntGuessMin (empty: no guess); evidence: one line with that proof's numbers
struct HuntUnknown { double freqHz = 0, snrDb = 0, bwHz = 0; std::string guess, evidence; };
inline constexpr double kHuntGuessMin = 0.9;   // a partial proof this close to the full one; weaker evidence stays "unknown" with its numbers
HuntUnknown describeUnknown(const cf32* iq, size_t n, double rateHz, double offHz, double freqHz, const HuntCandidate& c);
constexpr size_t kLookBins = 2048;   // FFT bins of one look
// Learned stage 1 (scan/learnwire.h). With a LookLearn the threshold of each bin is the learned one (once the model has a sweep), not thresholdDb.
struct LookLearn {
    const scan::ScanLearn* L = nullptr;
    size_t binBase = 0;      // this look's first bin in the pass (hop index * kLookBins)
    double centreHz = 0;     // the look's centre: peaks are reported at absolute frequencies
    double raiseDb = 0;      // NoiseGuard rise of the look's band
};
struct LookOut {             // what the look saw, for the learning after the pass
    std::vector<float> specDb;           // kLookBins per-bin power in dB, the look's own layout
    std::vector<scan::SweepPeak> peaks;  // every peak that cleared the threshold, before any gate
    double floorDb = 0;
};
// The averaged power spectrum of a hop (kLookBins linear bins, DC in the middle); empty when the capture is shorter than one frame.
std::vector<double> hopPower(const cf32* iq, size_t n);
// Stage 1 on a hop's power spectrum (the hunt computes it once and also feeds the sweep trace); huntLook is hopPower + this.
std::vector<HuntCandidate> huntLookPower(const std::vector<double>& sp, double rateHz, const HuntTarget& t, double bwHz, double thresholdDb,
                                         const LookLearn* ll = nullptr, LookOut* out = nullptr);
std::vector<HuntCandidate> huntLook(const cf32* iq, size_t n, double rateHz, const HuntTarget& t, double bwHz, double thresholdDb,
                                    const LookLearn* ll = nullptr, LookOut* out = nullptr);

struct HuntConfig {
    FreqRange range;
    std::string target = "dmr";
    double bwHz = 0;
    double thresholdDb = 10;
    int learnAfter = 2;      // failed proofs at one frequency before it is skipped
    bool learnedGate = true;    // stage 1 uses the learned per-bin thresholds of learn; the noise model skips carrier bins (huntLookPower) so steady carriers pass
    double maxSec = 60;      // give up (simulated or real seconds counted from capture and settle)
    double settleSec = -1;
    bool calibrate = false;  // run sweep::calibrateSettle on the path before the first hop
    // called on every candidate that failed its proof (the first one per frequency carries the guess; later ones repeat it)
    std::function<void(const HuntUnknown&)> onUnknown;
    scan::ScanLearn* learn = nullptr;   // the hunt session's learning state (null: plain thresholds, no gates)
    std::mutex* learnMu = nullptr;      // guards *learn against the UI thread
    double epochS = 0;                  // Unix time at the start of the run (the learning clock is epochS + elapsed)
};
struct HuntStats {
    double elapsedSec = 0, lockLatencySec = 0;
    int hops = 0, candidates = 0, falseCandidates = 0, learned = 0, passes = 0;
    double settleSec = 0;
};
struct HuntLock {
    bool locked = false;
    double freqHz = 0;
    std::string mode;
    std::string proof;           // one line: what the proof saw
    std::vector<cf32> preroll;   // the look and the proof capture: the first frame decodes from here
    double rateHz = 0, offHz = 0;
    double snrDb = 0;            // the level of the candidate above the floor (the hit log's level)
};

// Pre-roll ring: keeps the last N samples so the decoder gets the signal from before the decision
class PreRoll {
public:
    explicit PreRoll(size_t cap) : buf_(cap) {}
    void push(const cf32* x, size_t n) { for (size_t i = 0; i < n; i++) { buf_[w_ % buf_.size()] = x[i]; w_++; } }
    std::vector<cf32> take() const {
        const size_t have = w_ < buf_.size() ? w_ : buf_.size();
        std::vector<cf32> o(have);
        for (size_t i = 0; i < have; i++) o[i] = buf_[(w_ - have + i) % buf_.size()];
        return o;
    }
private:
    std::vector<cf32> buf_;
    size_t w_ = 0;
};

class Hunter {
public:
    Hunter(const HuntConfig& c, const RadioProfile& r) : cfg_(c), prof_(r) {}
    // Sweep until a proof or maxSec. The clock is the sum of settle, capture and the proof captures (deterministic).
    bool run(sweep::SweepSource& src, const std::atomic<bool>* cancel, HuntLock& lock, std::string& err);
    const HuntStats& stats() const { return st_; }
    const HuntSetup& setup() const { return su_; }
    // Every hop's power spectrum goes into this trace (the Hunt tab). Not owned: it must outlive run().
    void attachTrace(scan::SpectrumTrace* t) { trace_ = t; }
private:
    HuntConfig cfg_;
    RadioProfile prof_;
    HuntSetup su_;
    HuntStats st_;
    scan::SpectrumTrace* trace_ = nullptr;
};

}  // namespace fastscan
}  // namespace dect2
