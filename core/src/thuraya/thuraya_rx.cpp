// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thuraya (GMR-1) downlink receiver. See thuraya_rx.h.
#include "dect2/thuraya/thuraya_rx.h"
#include "dect2/thuraya/gmr1_l1.h"
#include "dect2/thuraya/gmr1_phy.h"
#include "dect2/thuraya/nb_ntn.h"
#include "dect2/thuraya/blind.h"
#include "dect2/nr/nr_phy.h"
#include "dect2/dsp/exact_resampler.h"
#include "dect2/dsp/fftutil.h"
#include "dect2/results/results_io.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <map>
#include <set>
#include <mutex>

namespace dect2 {

using namespace gmr1;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kFrameSamples = kFrameSyms * kSps;   // 3744
constexpr int kSlotSamples = kSlotSyms * kSps;     // 156
constexpr double kPublishSec = 0.25;
constexpr double kScanSec = 0.5;

int64_t wallNow() { return (int64_t)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

// how well soft bits agree with a re-encoded block (0.5 = not at all): a combined decode must agree with each burst on its own
double agreement(const Soft& soft, const Bits& bits) {
    if (soft.size() != bits.size() || soft.empty()) return 0;
    size_t a = 0;
    for (size_t i = 0; i < soft.size(); i++) a += ((soft[i] > 0) == (bits[i] == 0));
    return (double)a / (double)soft.size();
}

constexpr int kFcchPeriod = 8 * kFrameSamples;   // the FCCH repeats every 8 frames
constexpr int kAcqPeriods = 3;                   // acquisition folds this many repeats (about 1 s of signal)

// FCCH acquisition over a whole buffer: FFT correlations with the up and the down chirp, folded over kAcqPeriods repeats (the chirp
// comes back every 8 frames), the two peaks paired (their spacing is the frequency error), and a detection threshold taken from the
// noise of the folded correlation itself (median + 10 x MAD) rather than a fixed level: weak beams are found as long as the chirp
// stands above its own background.
FcchHit fcchSearchFast(const std::vector<cf>& x, int periods) {
    static std::vector<cf> up, dn;
    static int n0 = 0;
    static std::once_flag once;
    std::call_once(once, [] {
        n0 = (int)std::ceil(2.5 * kSps);
        const int n1 = (int)std::floor(114.5 * kSps);
        for (int i = n0; i <= n1; i++) {
            const double t = (double)i / kSps - 58.5;
            const double p = 2 * kPi * 0.32 * t * t / 117.0;
            up.push_back(cf((float)std::cos(p), (float)std::sin(p)));
            dn.push_back(cf((float)std::cos(p), (float)-std::sin(p)));
        }
    });
    FcchHit h;
    const size_t L = up.size();
    const size_t T = (size_t)kFcchPeriod;
    if (x.size() < (size_t)periods * T + L + 512) return h;
    int N = 1;
    while ((size_t)N < x.size() + L) N <<= 1;
    Fft fft(N);
    std::vector<cf> X(x.begin(), x.end()); X.resize((size_t)N);
    fft.forward(X.data());
    auto corr = [&](const std::vector<cf>& ref) {
        std::vector<cf> R((size_t)N);
        for (size_t i = 0; i < L; i++) R[i] = ref[i];
        fft.forward(R.data());
        for (int i = 0; i < N; i++) R[(size_t)i] = X[(size_t)i] * std::conj(R[(size_t)i]);
        fft.inverse(R.data());
        return R;   // R[s] = N * sum x[s + i] conj(ref[i])
    };
    const auto cu = corr(up), cd = corr(dn);
    const size_t n = x.size() - L;
    // normalise by the mean power of the whole buffer (at low SNR that is the noise: the folded statistic is then a plain SNR)
    double pw = 0;
    for (const cf& v : x) pw += std::norm(v);
    pw = std::max(pw / (double)x.size(), 1e-30);
    const double sc = 1.0 / ((double)N * std::sqrt((double)L * pw));
    // fold: index j in [0, T + 256) collects positions j + p T
    constexpr size_t kPair = 400;
    const size_t W = T + kPair + 8;
    std::vector<float> fu(W, 0.f), fd(W, 0.f);
    for (int p = 0; p < periods; p++)
        for (size_t j = 0; j < W; j++) {
            const size_t s = j + (size_t)p * T;
            if (s >= n) break;
            fu[j] += (float)(std::abs(cu[s]) * sc); fd[j] += (float)(std::abs(cd[s]) * sc);
        }
    // pair: the up peak at j with the strongest down peak within +-kPair samples (sliding maximum): +-6.2 kHz of frequency error
    std::vector<float> score(T, 0.f);
    std::vector<int> partner(T, 0);
    {
        std::deque<size_t> dq;
        size_t hi = 0;
        for (size_t j = 0; j < T; j++) {
            const size_t lo = j >= kPair ? j - kPair : 0;
            while (hi < W && hi <= j + kPair) { while (!dq.empty() && fd[dq.back()] <= fd[hi]) dq.pop_back(); dq.push_back(hi); hi++; }
            while (!dq.empty() && dq.front() < lo) dq.pop_front();
            score[j] = fu[j] + fd[dq.front()];
            partner[j] = (int)dq.front();
        }
    }
    std::vector<float> tmp(score);
    std::nth_element(tmp.begin(), tmp.begin() + (long)tmp.size() / 2, tmp.end());
    const float med = tmp[tmp.size() / 2];
    for (auto& v : tmp) v = std::fabs(v - med);
    std::nth_element(tmp.begin(), tmp.begin() + (long)tmp.size() / 2, tmp.end());
    const float mad = std::max(tmp[tmp.size() / 2], 1e-9f);
    size_t bj = 0;
    for (size_t j = 1; j < T; j++) if (score[j] > score[bj]) bj = j;
    h.peak = (score[bj] - med) / (1.4826f * mad);
    if (h.peak < 10.f) return h;
    const size_t bd = (size_t)partner[bj];
    auto refine = [&](const std::vector<float>& c, size_t i) {
        if (i == 0 || i + 1 >= c.size()) return (double)i;
        const double a = c[i - 1], b = c[i], dd = c[i + 1], den = a - 2 * b + dd;
        return den < 0 ? (double)i + std::clamp(0.5 * (a - dd) / den, -0.5, 0.5) : (double)i;
    };
    const double su = refine(fu, bj), sd = refine(fd, bd);
    // the newest repeat that lies wholly inside the buffer
    int p = periods - 1;
    while (p > 0 && (size_t)(0.5 * (su + sd)) + (size_t)p * T + L >= x.size()) p--;
    h.start = 0.5 * (su + sd) - n0 + (double)p * T;
    h.cfoHz = 0.5 * (sd - su) / kChanRate * (0.64 / 117.0 * kSymRate * kSymRate);
    h.found = true;
    return h;
}

// GMR-1 3G FCCH3 (TS 101 376-5-4 V3.2.1 clause 8.2.1): the same real chirp over +-7.488 kHz, but spanning twelve slots (468 symbols), four
// times slower. One burst carries four times the energy of the GMR-1 FCCH, so one is enough: the up and the down chirp correlations,
// paired within +-1.5 kHz of frequency error, against the median + MAD of the pairing score over the whole buffer. Returns the peak in
// units of the noise spread (0 when the buffer is too short).
float fcch3Search(const std::vector<cf>& x) {
    static std::vector<cf> up, dn;
    static std::once_flag once;
    std::call_once(once, [] {
        for (int i = (int)std::ceil(2.5 * kSps); i <= (int)std::floor(465.5 * kSps); i++) {
            const double t = (double)i / kSps - 234.0;
            const double p = 2 * kPi * 0.32 * t * t / 468.0;
            up.push_back(cf((float)std::cos(p), (float)std::sin(p)));
            dn.push_back(cf((float)std::cos(p), (float)-std::sin(p)));
        }
    });
    const size_t L = up.size();
    if (x.size() < 4 * L) return 0;
    int N = 1;
    while ((size_t)N < x.size() + L) N <<= 1;
    Fft fft(N);
    std::vector<cf> X(x.begin(), x.end()); X.resize((size_t)N);
    fft.forward(X.data());
    auto corr = [&](const std::vector<cf>& ref) {
        std::vector<cf> R((size_t)N);
        for (size_t i = 0; i < L; i++) R[i] = ref[i];
        fft.forward(R.data());
        for (int i = 0; i < N; i++) R[(size_t)i] = X[(size_t)i] * std::conj(R[(size_t)i]);
        fft.inverse(R.data());
        return R;
    };
    const auto cu = corr(up), cd = corr(dn);
    const size_t n = x.size() - L;
    // 1.5 kHz of frequency error moves each peak by 1.5e3 / chirp rate (0.749 MHz/s) = 2 ms = 187 samples
    const size_t kPair = (size_t)std::ceil(1500.0 / (0.64 / 468.0 * kSymRate * kSymRate) * kChanRate);
    std::vector<float> fd(n), score(n);
    for (size_t j = 0; j < n; j++) fd[j] = (float)std::abs(cd[j]);
    std::deque<size_t> dq;
    size_t hi = 0;
    for (size_t j = 0; j < n; j++) {
        const size_t lo = j >= kPair ? j - kPair : 0;
        while (hi < n && hi <= j + kPair) { while (!dq.empty() && fd[dq.back()] <= fd[hi]) dq.pop_back(); dq.push_back(hi); hi++; }
        while (!dq.empty() && dq.front() < lo) dq.pop_front();
        score[j] = (float)std::abs(cu[j]) + fd[dq.front()];
    }
    std::vector<float> tmp(score);
    std::nth_element(tmp.begin(), tmp.begin() + (long)tmp.size() / 2, tmp.end());
    const float med = tmp[tmp.size() / 2];
    for (auto& v : tmp) v = std::fabs(v - med);
    std::nth_element(tmp.begin(), tmp.begin() + (long)tmp.size() / 2, tmp.end());
    const float mad = std::max(tmp[tmp.size() / 2], 1e-12f);
    return (*std::max_element(score.begin(), score.end()) - med) / (1.4826f * mad);
}

// burst types tried in the slot scan, the strongest unique words first
const BurstType kScanTypes[] = {BurstType::Nt9Facch, BurstType::Nt9Data, BurstType::Nt6Facch, BurstType::Nt6Data, BurstType::Dc6,
                                BurstType::Sdcch0, BurstType::Sdcch1, BurstType::Sdcch2, BurstType::Sdcch3, BurstType::Dc2,
                                BurstType::Nt3Facch0, BurstType::Nt3Facch1, BurstType::Nt3Speech};

float scanThreshold(BurstType t) {
    switch (t) {
    case BurstType::Nt3Speech: return 0.86f;   // 6 symbols: a high bar
    case BurstType::Nt3Facch0: case BurstType::Nt3Facch1: return 0.86f;
    case BurstType::Dc2: return 0.82f;
    default: return 0.72f;
    }
}

// a LAPSat frame that parsed into a known message or a named unnumbered frame (a block that passed its CRC by chance rarely does)
bool namedDcch(const std::string& d) {
    for (const char* k : {": CC ", ": MM ", ": RR ", ": SS ", "(SABM)", "(UA)", "(DISC)", "(DM)", "(UI)", "short message"}) if (d.find(k) != std::string::npos) return true;
    return false;
}

constexpr int kListSize = 16;   // CRC-aided list decoding where a burst is clearly there (about 0.6 dB, gmr1_l1.h)
constexpr int kGbchTn = 8;      // the GBCH's first timeslot, counted from the BCCH's

// bursts whose blocks are decoded (the rest are only counted: speech, data)
bool decodedType(BurstType t) { return t != BurstType::Nt3Speech && t != BurstType::Nt6Data && t != BurstType::Nt9Data; }

// burst families a busy timeslot keeps (a call stays on NT3, a data channel on NT6 / NT9); 0 = not tracked
int slotFamily(BurstType t) {
    switch (t) {
    case BurstType::Nt3Speech: case BurstType::Nt3Facch0: case BurstType::Nt3Facch1: return 1;
    case BurstType::Nt6Data: case BurstType::Nt6Facch: case BurstType::Nt9Data: case BurstType::Nt9Facch: return 2;
    default: return 0;
    }
}
// on a timeslot that carries a call the question is which burst type, not whether there is one: the unique word scores of the right type sit
// well above these down to about 0 dB Es/N0 (noise alone: median 0.41 - 0.56)
// The error vector against hard decisions reads high at low SNR (a wrong decision lands nearer the noisy symbol). Measured on this receiver
// chain in white noise: the BCCH bursts' average (in dB) against the true Es/N0, inverted here
float esN0FromEvmDb(double m) {
    static const double tab[][2] = {{-0.67, -3}, {0.13, -2}, {0.95, -1}, {1.69, 0}, {2.41, 1}, {3.13, 2}, {3.83, 3}, {5.35, 5},
                                     {7.94, 8}, {11.86, 12}, {19.85, 20}};
    const int n = (int)(sizeof tab / sizeof tab[0]);
    if (m <= tab[0][0]) return (float)(tab[0][1] + (m - tab[0][0]));
    if (m >= tab[n - 1][0]) return (float)(tab[n - 1][1] + (m - tab[n - 1][0]));
    int k = 1;
    while (tab[k][0] < m) k++;
    const double f = (m - tab[k - 1][0]) / (tab[k][0] - tab[k - 1][0]);
    return (float)(tab[k - 1][1] + f * (tab[k][1] - tab[k - 1][1]));
}
float trackedThreshold(BurstType t) { return slotFamily(t) == 1 ? 0.62f : 0.64f; }

struct SlotState {               // per carrier and timeslot: blocks waiting for their partners
    std::vector<Soft> facch;     // FACCH3 blocks (96 bits each), same unique word type
    int facchType = -1;
    int64_t lastFrame = -10;
    Soft sd[4]; int64_t sdFrame[4] = {-10, -10, -10, -10};   // SDCCH first halves per subchannel
    Soft dc2; int64_t dc2Frame = -10; float dc2Uw = 0, dc2Tim = 0;
    double lastTraffic = -100;
    double hits = 0;             // bursts seen lately (decays by half a second): a slot is busy only with a steady stream of them
    double hitsAt = 0;
    int kind = 0;                // 1 voice, 2 data, 3 signalling
    // strong bursts (strict threshold, 4 dB or more) lately, decaying by half a second: a slot with a steady stream of them is tracked, and its
    // weaker bursts are taken too. Noise alone passes the strict test too rarely to keep a slot tracked.
    double strong = 0, strongAt = 0;
    int family = 0;              // slotFamily of the strong bursts
    bool lastStrong = false;     // the burst being handled passed the strict test
    bool busy = false;           // the slot is tracked (a steady stream of strong bursts)
    double busySince = -100;     // when it last became busy (a call starting just after its assignment names its carrier)
    bool grpStrong[4] = {};
    Soft grp[4];    // FACCH3 blocks by B = FN mod 4 (when the frame number is known)
    int64_t grpFrame[4] = {-10, -10, -10, -10};
};

struct Chan {
    int idx = 0;                 // grid index (channel k of the capture)
    double snrAvgDb = 0;         // its BCCH bursts' SNR against hard decisions, averaged in dB (every burst found, not only those that decode)
    int snrAvgN = 0;
    int bcchFound = 0, bcchStrong = 0;   // BCCH bursts found, and found 4 dB or more over the noise (for the inverted spectrum check)
    int arfcn = 0;
    double offHz = 0;            // centre against the capture centre
    int bin = 0;
    double residHz = 0;
    ExactResampler rs;
    std::vector<cf> rsOut;
    double ncoPh = 0;
    double cfoHz = 0;            // removed by the NCO on top of residHz
    std::vector<cf> hist;        // matched filter history
    std::vector<cf> buf;         // matched-filtered samples at 93.6 kHz
    int64_t base = 0;            // absolute index of buf[0]
    int64_t t0 = 0;              // absolute index of this carrier's first sample
    int64_t produced = 0;
    // state
    int role = 0;
    bool locked = false;
    double frameRef = 0;         // absolute sample index of the PC6d start of an FCCH frame (BCCH carriers) / a frame start (others)
    double driftPerFrame = 0;    // how far the frames move per frame (samples): the radio's sample clock error, learnt by the timing loop
    int64_t nextFrame = 0;       // next frame (relative to frameRef) to work on
    int fcchMiss = 0, acqTries = 0;
    bool fcch3 = false;
    bool blindDone = false;       // measured blind once (nothing decoded on it)
    std::vector<std::vector<cf32>> blindBlocks;   // stretches collected for it (empty timeslots zeroed)
    int64_t blindNext = 0;
    double next3Sec = 0;          // a GMR-1 3G frequency correction burst (FCCH3) was found on it
    double lastGoodSec = 0;      // the last block that passed its CRC
    int leader = -1;             // traffic carriers: the broadcast carrier (grid index) whose timing, frame number and frequency error they follow
    bool provisional = false;    // FCCH found, not confirmed yet (by more FCCHs or a BCCH block)
    int provHits = 0, provTries = 0;
    double cfoPre = 0;
    std::deque<Soft> bcchHist;   // recent BCCH bursts (soft bits) for combining repeats of the same block
    std::deque<Soft> gbchHist[2];   // recent GBCH block pairs (both bursts' soft bits, newest first), by the parity of block 0's frame
    int gbchPar = -1;               // which parity of our frame counter carries GBCH block 0 (-1: not known yet)
    std::deque<Soft> dc6Hist;    // recent DC6 bursts that failed (cell broadcast and repeated messages come back)
    double nextAcqSec = 0;
    double cfoFixAt = 0;         // samples before this index were mixed with the old offset
    double cfoBefore = 0;
    int64_t fnBase = -1;         // FN of frame 0 (relative to frameRef), from segment 2A
    bool fnDirect = false;       // fnBase came from a 2A block decoded on its own (a combined one may hold an older repeat's number)
    float powerDb = -200, snrDb = 0;
    double lastActiveSec = 0;
    double addedSec = 0;
    double lockedSec = 0;        // when the broadcast lock was confirmed
    double timOff = 0;           // traffic bursts: this carrier's own timing against the frame timing (samples), smoothed over strong bursts
    int timUpdates = 0;
    double lastBusySec = -100;   // a timeslot of this carrier was busy (tracked traffic) or a clear block decoded
    ThurayaCarrier tel;
    SlotState slots[24];
    int beam = -1;               // index into beams (BCCH carriers)
};

} // namespace

struct ThurayaReceiver::Impl {
    std::mutex procMu, telMu;
    std::function<void(const std::string&)> log;
    double fs = 0, sigOff = 0, dialHz = 0;
    bool isReady = false, wallClock = false;
    int maxCarriers = 24;
    // channeliser
    int NF = 0, M = 0, H = 0;
    double binHz = 0, fo = 0;
    std::unique_ptr<Fft> fftBig, fftSmall;
    std::vector<cf> inBuf, work, small;
    size_t inFill = 0;
    std::vector<cf> Hf;          // channel filter over M bins (with the delay)
    int64_t blocks = 0;
    double absPos = 0;           // absolute 93.6 kHz sample count of the channel streams
    // spectrum
    std::vector<double> psd;
    int psdN = 0;
    double gridShift = 0;        // measured offset of the carrier grid (receiver frequency error), Hz
    bool gridKnown = false;
    double gridCand = 1e9;       // a better grid offset seen in the last scan (it is taken when the next scan agrees)
    float addDb = 0.6f;          // a carrier is this far over the floor: from the spread of the empty channels
    // carrier numbers against the network's own: a receiver error over half a channel (15.6 kHz, 10 ppm) puts every carrier one or more
    // numbers off. An assignment names a carrier and a timeslot; the carrier near that number whose timeslot is busy says how far off we are.
    struct PendingAssign { int arfcn, tn; double t; int family; };   // family: the burst family the channel type sends (0: not tracked, SDCCH)
    std::deque<PendingAssign> pendingAssign;
    std::map<int, int> shiftVotes;
    int chanShift = 0;           // our grid index minus the network's carrier number
    // I and Q swapped (some radios and file settings): the spectrum is a mirror image. The FCCH chirps still lock, but no block passes its CRC.
    bool invert = false;
    int invertFlips = 0;
    bool mirrorProven = false;   // a broadcast block decoded from the mirror image of the input: flip at the next publish
    std::map<int, double> noLockUntil;   // grid index -> time: tried, never locked, too weak to be traffic (not tried again until then)
    double now = 0, nextScan = kScanSec, nextPublish = kPublishSec;
    std::vector<std::unique_ptr<Chan>> chans;
    std::vector<ThurayaBeam> beams;
    std::deque<ThurayaEvent> events;
    std::deque<std::string> cbchTexts;
    CbchAssembler cbch;
    ThurayaTelemetry tel;        // counters live here
    std::vector<cf> lastSyms;
    double lastBcchOk = -100;
    std::vector<float> spectrumDb;
    double spectrumStart = 0;
    uint64_t seq = 0;
    ThurayaTelemetry pub;
    bool gpsWarned[33] = {};

    // a message or segment the decoder does not know: counted per kind, the first one announced as an event
    // broadcast segments by carrier and name: every form seen in the first minute (a network may rotate several forms of one segment,
    // neighbour lists for one) is known; after that, a new form seen twice is a change
    struct SegState { std::vector<std::string> known; std::string cand; double firstSec = 0; int changes = 0; };
    std::map<std::pair<int, std::string>, SegState> segSeen;
    std::set<int> accessNoted;   // beams whose access was looked at once (the event above; later changes are in the change list)
    static std::string bitsHex(const uint8_t* b, int start, int len) {
        std::string h;
        for (int i = 0; i < len; i += 4) {
            int v = 0;
            for (int k = 0; k < 4; k++) { const int bit = start + i + k; v = v << 1 | (i + k < len ? (b[bit >> 3] >> (7 - (bit & 7))) & 1 : 0); }
            h += "0123456789ABCDEF"[v];
        }
        return h;
    }
    void noteSegment(int arfcn, const uint8_t* b) {
        bool type1; int start, len;
        const std::string name = gmr1::bcchSegment(b, type1, start, len);
        auto check = [&](const std::string& seg, int form, const std::string& hex) {
            if (seg == "2A") return;                       // holds the frame number
            SegState& st = segSeen[{arfcn * 4 + form, seg}];
            if (st.known.empty()) { st.known.push_back(hex); st.firstSec = now; return; }
            if (std::find(st.known.begin(), st.known.end(), hex) != st.known.end()) return;
            if (now - st.firstSec < 60) { if (st.known.size() < 16) st.known.push_back(hex); return; }
            if (hex != st.cand) { st.cand = hex; return; }  // seen once: wait for a second
            st.cand.clear();
            ThurayaSiChange ch; ch.sec = now; ch.arfcn = arfcn; ch.segment = seg; ch.before = st.known.back(); ch.after = hex;
            if (st.known.size() < 16) st.known.push_back(hex); else st.known.back() = hex;
            // a segment that keeps changing holds something live (a counter, a time): listed five times, then once more as such
            if (++st.changes > 6) return;
            if (st.changes == 6) { ch.segment = seg + " keeps changing (no longer listed)"; ch.after.clear(); }
            tel.siChanges.push_back(ch);
            if (tel.siChanges.size() > 100) tel.siChanges.erase(tel.siChanges.begin());
            if (st.changes < 6) addEvent(arfcn, 0, "the network changed broadcast segment " + seg + " (before and after in the Investigate list)");
        };
        if (type1) check("1A", 0, bitsHex(b, 8, 64));
        check(name, type1 ? 1 : 2, bitsHex(b, start, len));   // a type 1 block holds a shorter form of a segment: kept apart
    }

    // activity minute by minute, and an event when a minute is far above the usual or activity stops
    uint64_t actBase[5] = {};
    int actBusy = 0;
    void noteActivity(int busyNow) {
        auto& A = tel.activity;
        const uint64_t cur[5] = {tel.pages, tel.pagedTerminals, tel.assignments, tel.rejects, tel.alertBursts};
        actBusy = std::max(actBusy, busyNow);
        if (tel.state < 3) { std::copy(cur, cur + 5, actBase); actBusy = 0; return; }   // count from the first system information
        if (A.empty()) { A.push_back({}); A.back().startSec = now; std::copy(cur, cur + 5, actBase); actBusy = 0; return; }
        ThurayaMinute& m = A.back();
        m.pages = (uint32_t)(cur[0] - actBase[0]); m.pagedTerminals = (uint32_t)(cur[1] - actBase[1]);
        m.assignments = (uint32_t)(cur[2] - actBase[2]); m.rejects = (uint32_t)(cur[3] - actBase[3]);
        m.alertBursts = (uint32_t)(cur[4] - actBase[4]);
        m.busySlots = actBusy;
        if (now - m.startSec < 60) return;
        // the minute is over: against the minutes before it (at least 10)
        if (A.size() > 10) {
            std::vector<uint32_t> v;
            for (size_t i = 0; i + 1 < A.size(); i++) v.push_back(A[i].pages + A[i].assignments);
            std::nth_element(v.begin(), v.begin() + (long)v.size() / 2, v.end());
            const uint32_t med = v[v.size() / 2], x = m.pages + m.assignments;
            char w[200];
            if (x > std::max<uint32_t>(3 * med, med + 20)) {
                snprintf(w, sizeof w, "activity surge: %u pages and %u assignments in one minute (usually about %u in all)", m.pages, m.assignments, med);
                addEvent(0, 0, w);
            } else if (med >= 10 && x == 0 && tel.dataValid) {
                snprintf(w, sizeof w, "activity stopped: no pages or assignments for a minute (usually about %u), the broadcast carrier still received", med);
                addEvent(0, 0, w);
            }
        }
        A.push_back({}); A.back().startSec = now;
        std::copy(cur, cur + 5, actBase); actBusy = 0;
        if (A.size() > 1440) A.erase(A.begin());
    }

    void noteUnknown(int arfcn, const std::string& what, const std::string& raw) {
        for (auto& u : tel.unknowns) if (u.what == what) { u.count++; u.lastSec = now; if (!raw.empty()) u.rawHex = raw; return; }
        if (tel.unknowns.size() >= 40) return;
        ThurayaUnknown u; u.what = what; u.count = 1; u.firstSec = u.lastSec = now; u.rawHex = raw; u.arfcn = arfcn;
        tel.unknowns.push_back(u);
        addEvent(arfcn, 0, "not known to the decoder: " + what + (raw.empty() ? "" : " (raw bits kept in the Investigate list)"));
    }

    void addEvent(int arfcn, int kind, const std::string& text) {
        ThurayaEvent e;
        e.utc = wallClock ? wallNow() : 0;
        e.timeSec = now; e.arfcn = arfcn; e.kind = kind; e.text = text;
        events.push_front(e);
        while (events.size() > kThurayaEventsMax) events.pop_back();
        if (log) log("Thuraya " + std::to_string(arfcn) + ": " + text);
    }

    void configure(double rate) {
        fs = rate;
        isReady = fs >= thurayaTuning().minSampleRate - 1;
        if (!isReady) return;
        NF = 512;
        while (NF < (1 << 18) && fs / NF > 1000.0) NF <<= 1;
        binHz = fs / NF;
        M = 64;
        while (M < NF && binHz * M < 100e3) M <<= 1;
        H = NF / 2;
        fo = binHz * M;
        fftBig = std::make_unique<Fft>(NF);
        fftSmall = std::make_unique<Fft>(M);
        inBuf.assign((size_t)NF, cf());
        work.assign((size_t)NF, cf());
        small.assign((size_t)M, cf());
        // channel filter: flat to 18 kHz, raised-cosine to zero at 36 kHz, delayed by M / 4 output samples (overlap-save validity)
        Hf.assign((size_t)M, cf());
        for (int j = -M / 2; j < M / 2; j++) {
            const double f = std::fabs(j * binHz);
            double g = f <= 18e3 ? 1 : f >= 36e3 ? 0 : 0.5 + 0.5 * std::cos(kPi * (f - 18e3) / 18e3);
            const double ph = -2 * kPi * j * 0.25;
            Hf[(size_t)((j + M) % M)] = cf((float)(g * std::cos(ph) / NF), (float)(g * std::sin(ph) / NF));
        }
        psd.assign((size_t)NF, 0.0);
        resetState();
    }

    void resetState() {
        inFill = 0; blocks = 0; absPos = 0; psdN = 0;
        std::fill(psd.begin(), psd.end(), 0.0);
        chans.clear();
        now = 0; nextScan = kScanSec; nextPublish = kPublishSec;
        gridKnown = false; gridShift = 0; gridCand = 1e9; addDb = 0.6f;
        noLockUntil.clear();
        pendingAssign.clear(); shiftVotes.clear(); chanShift = 0; invert = false; invertFlips = 0; mirrorProven = false;
        otherSeen.clear(); wideRanges.clear(); std::fill(std::begin(gpsWarned), std::end(gpsWarned), false); segSeen.clear(); accessNoted.clear(); nb.active = false; nb.buf.clear(); nbTried.clear(); nbQueue.clear(); nrp.active = false; nrp.buf.clear(); nrTried.clear(); bp.active = false; bp.buf.clear(); bp.pre.clear(); bpTried.clear();
    }

    // a new frequency: the averaged spectrum, the carriers, the grid, the other signals and the probes (and which offsets were probed)
    // belonged to the old one. Results (beams, events, satellite tracks) stay.
    void dialChanged() {
        std::fill(psd.begin(), psd.end(), 0.0); psdN = 0;
        chans.clear();
        gridKnown = false; gridShift = 0; gridCand = 1e9;
        noLockUntil.clear(); pendingAssign.clear(); shiftVotes.clear(); chanShift = 0;
        otherSeen.clear(); wideRanges.clear();
        nb.active = false; nb.buf.clear(); nbTried.clear(); nbQueue.clear();
        nrp.active = false; nrp.buf.clear(); nrTried.clear();
        bp.active = false; bp.buf.clear(); bp.pre.clear(); bpTried.clear();
        nextScan = now + kScanSec;
    }

    void clearResults() {
        beams.clear(); events.clear(); cbchTexts.clear();
        ThurayaTelemetry z; tel = z;
        otherSeen.clear(); std::fill(std::begin(gpsWarned), std::end(gpsWarned), false); segSeen.clear(); accessNoted.clear(); nb.active = false; nb.buf.clear(); nbTried.clear(); nbQueue.clear(); nrp.active = false; nrp.buf.clear(); nrTried.clear(); bp.active = false; bp.buf.clear(); bp.pre.clear(); bpTried.clear();
        for (auto& c : chans) {
            ThurayaCarrier z2; z2.role = c->tel.role; c->tel = z2;
            c->beam = -1;
            if (c->locked && c->role == 1 && !c->provisional) {   // a beam still received starts again with empty system information
                ThurayaBeam bm; bm.arfcn = c->arfcn;
                beams.push_back(bm);
                c->beam = (int)beams.size() - 1;
            }
        }
        publish();
    }

    // ---- channel grid ----
    double chanCentre(int k) const {
        // with a dial frequency: carrier N sits at 1525 MHz + 31.25 kHz N; the grid index k is the carrier number then
        if (dialHz > 0) return arfcnToHz(k) - dialHz + gridShift + sigOff;
        return k * kChanSpacing + gridShift + sigOff;
    }
    int arfcnOf(int k) const { return dialHz > 0 && k >= 1 && k <= 1087 ? k : 0; }

    void gridRange(int& k0, int& k1) const {
        const double half = fs / 2 - 40e3;
        if (dialHz > 0) {
            k0 = (int)std::ceil((dialHz - sigOff - half - gridShift - kDownlinkBaseHz) / kChanSpacing);
            k1 = (int)std::floor((dialHz - sigOff + half - gridShift - kDownlinkBaseHz) / kChanSpacing);
            k0 = std::max(k0, 1); k1 = std::min(k1, 1087);
        } else {
            k0 = (int)std::ceil((-sigOff - half - gridShift) / kChanSpacing);
            k1 = (int)std::floor((-sigOff + half - gridShift) / kChanSpacing);
        }
    }

    double binPower(double centreHz, double halfW) const {
        double p = 0;
        const int b0 = (int)std::ceil((centreHz - halfW) / binHz), b1 = (int)std::floor((centreHz + halfW) / binHz);
        for (int b = b0; b <= b1; b++) p += psd[(size_t)(((b % NF) + NF) % NF)];
        return p / std::max(1, b1 - b0 + 1);
    }

    // ---- signals that are not single GMR-1 carriers (wider carriers of the IP terminals, NB-NTN, jammers, spurs) ----
    // On the averaged spectrum: runs of bins 3 dB or more over the floor. Two GMR-1 carriers side by side leave a deep notch at the channel
    // edge (RRC 0.35 at 23.4 ksym/s ends at 15.8 kHz, the grid step is 31.25 kHz): a run is cut there when the edge sits 5 dB under both
    // channel centres. What is left and is not one carrier on the grid is reported, once it has been there for three scans.
    std::vector<ThurayaOtherSignal> otherSeen;          // every candidate, shown once seen in three scans
    // the NB-NTN sync search on one candidate: its signal moved to 0 Hz (less the receiver's measured error) and resampled to 1.92 Msps
    struct NbProbe { bool active = false; double offHz = 0, ph = 0; ExactResampler rs; std::vector<cf> buf; } nb;
    // the 5G NR search on a wide signal: 0.1 s of the raw input, then every point of the global sync raster (N x 1.2 MHz + 50, 150 or
    // 250 kHz, 38.104 5.4.3.1; NR-NTN band n255 lies on it) whose SS block fits inside the signal, 15 and 30 kHz subcarriers
    struct NrProbe { bool active = false; double lo = 0, hi = 0; std::vector<cf32> buf; } nrp;
    std::vector<double> nrTried;
    void nrFeed(const cf32* x, size_t n) {
        for (size_t i = 0; i < n && nrp.buf.size() < (size_t)(0.1 * fs); i++) nrp.buf.push_back(invert ? std::conj(x[i]) : x[i]);
        if (nrp.buf.size() < (size_t)(0.1 * fs)) return;
        nrp.active = false;
        const double absLo = dialHz + nrp.lo - sigOff, absHi = dialHz + nrp.hi - sigOff;
        std::string found;
        std::set<int> pcis;
        for (int scs : {15, 30}) {
            const double half = 120 * scs * 1e3;
            for (long N = (long)std::floor(absLo / 1.2e6); N <= (long)std::ceil(absHi / 1.2e6); N++)
                for (int M : {1, 3, 5}) {
                    const double f = (double)N * 1.2e6 + M * 50e3;
                    if (f - half < absLo - 150e3 || f + half > absHi + 150e3) continue;
                    nr::SearchOpts o;
                    o.scsKhz = scs; o.maxCfoHz = 20e3;
                    for (const auto& cr : nr::searchDecode(nrp.buf.data(), nrp.buf.size(), fs, f - dialHz + sigOff, o)) {
                        if (cr.pci < 0 || !pcis.insert(cr.pci).second) continue;
                        char t[320];
                        if (cr.hasMib)
                            snprintf(t, sizeof t, "a 5G NR cell (as NR-NTN would be): PCI %d, SS block at %.3f MHz, %d kHz subcarriers; MIB: frame %d, cell %s, "
                                     "%s", cr.pci, (f + cr.cfoHz) / 1e6, scs, cr.mib.sfn, cr.mib.barred ? "BARRED" : "open",
                                     cr.mib.kSsb >= 24 ? "no SIB1 here (a cell for data only, or one that points elsewhere)" : "SIB1 announced");
                        else snprintf(t, sizeof t, "a 5G NR cell (as NR-NTN would be): PCI %d, SS block at %.3f MHz, %d kHz subcarriers", cr.pci,
                                      (f + cr.cfoHz) / 1e6, scs);
                        found += (found.empty() ? "" : " | ") + std::string(t);
                    }
                }
        }
        nrp.buf.clear(); nrp.buf.shrink_to_fit();
        if (found.empty()) return;
        for (auto& e : otherSeen)
            if (std::fabs(e.offsetHz - 0.5 * (nrp.lo + nrp.hi)) < 100e3 && e.widthKhz > 1000) {
                e.confirmed = found; e.fit = found;
                addEvent(0, 0, found.substr(0, 600));
            }
    }
    std::vector<double> nbTried, nbQueue;
    // the blind measurement of one unknown carrier (symbol rate and modulation order, nothing of its content): moved to 0 Hz and resampled
    // to about 4 x its width, 2^16 samples or more
    // (first a triangle-window decimation by d to 8 x that rate or more, so the resampler's filter stays short)
    struct BlindProbe { bool active = false; double offHz = 0, ph = 0, rate = 0, widthHz = 0; size_t need = 0; int d = 1; ExactResampler rs;
                        std::vector<cf32> pre, buf; } bp;
    std::vector<double> bpTried;
    void bpFeed(const cf32* x, size_t n) {
        const double w = -2 * kPi * bp.offHz / fs;
        std::vector<cf32> m(n);
        // a rotating phasor (one complex multiply per sample, not a sine and a cosine), restarted from the exact phase every call
        const std::complex<double> step(std::cos(w), std::sin(w));
        std::complex<double> rot(std::cos(bp.ph), std::sin(bp.ph));
        for (size_t i = 0; i < n; i++) {
            const cf32 v = invert ? std::conj(x[i]) : x[i];
            m[i] = v * cf32((float)rot.real(), (float)rot.imag());
            rot *= step;
        }
        bp.ph = std::remainder(bp.ph + w * (double)n, 2 * kPi);
        if (bp.d > 1) {
            bp.pre.insert(bp.pre.end(), m.begin(), m.end());
            const size_t d = (size_t)bp.d, len = 2 * d - 1;
            std::vector<cf32> dec;
            size_t i = 0;
            for (; i + len <= bp.pre.size(); i += d) {
                cf32 a(0.f, 0.f);
                for (size_t j = 0; j < len; j++) a += bp.pre[i + j] * (float)(j < d ? j + 1 : len - j);
                dec.push_back(a / (float)(d * d));
            }
            bp.pre.erase(bp.pre.begin(), bp.pre.begin() + (long)i);
            m.swap(dec);
        }
        if (bp.rs.passthrough()) bp.buf.insert(bp.buf.end(), m.begin(), m.end());
        else bp.rs.process(m.data(), m.size(), bp.buf);
        if (bp.buf.size() < bp.need) return;
        bp.active = false;
        const blind::Result r = blind::measure(bp.buf, bp.rate, bp.widthHz);
        bp.buf.clear(); bp.buf.shrink_to_fit();
        std::string t = blind::text(r);
        // forms worth naming: a GMR-1 carrier off the grid, an Inmarsat-C carrier
        if (r.rateFound && std::fabs(r.symRate / kSymRate - 1) < 0.015) t += " (the GMR-1 symbol rate)";
        else if (r.order == 2 && !r.msk && !r.pi2 && std::fabs(r.symRate / 1200 - 1) < 0.02) t += " (the form of an Inmarsat-C carrier)";
        for (auto& e : otherSeen)
            if (std::fabs(e.offsetHz - bp.offHz) < 0.25 * bp.widthHz + 2e3 && e.confirmed.empty()) {
                e.confirmed = e.fit + "; " + t;
                e.fit = e.confirmed;
                char b[400];
                snprintf(b, sizeof b, "unknown signal at %.4f MHz, %s", ((dialHz > 0 ? dialHz : 0) + bp.offHz + r.offHz - sigOff) / 1e6, t.c_str());
                addEvent(0, 0, b);
                break;
            }
    }
    // n carriers of 180 kHz side by side, 180 kHz (in-band grid) or 200 kHz (standalone channels) apart: their width at half power
    static bool nbSideBySide(double w, int& n, int& spacing) {
        for (int nn = 2; nn <= 8; nn++)
            for (int sp : {180000, 200000})
                if (std::fabs(w - ((nn - 1) * sp + 180e3)) < 0.03 * w + 5e3) { n = nn; spacing = sp; return true; }
        return false;
    }
    void nbFeed(const cf32* x, size_t n) {
        const double f = nb.offHz;   // where it is in the raw input (its offset holds the receiver error already)
        const double w = -2 * kPi * f / fs;
        std::vector<cf32> m(n);
        // a rotating phasor (one complex multiply per sample, not a sine and a cosine), restarted from the exact phase every call
        const std::complex<double> step(std::cos(w), std::sin(w));
        std::complex<double> rot(std::cos(nb.ph), std::sin(nb.ph));
        for (size_t i = 0; i < n; i++) {
            const cf32 v = invert ? std::conj(x[i]) : x[i];
            m[i] = v * cf32((float)rot.real(), (float)rot.imag());
            rot *= step;
        }
        nb.ph = std::remainder(nb.ph + w * (double)n, 2 * kPi);
        std::vector<cf32> out;
        nb.rs.process(m.data(), n, out);
        nb.buf.insert(nb.buf.end(), out.begin(), out.end());
        if (nb.buf.size() < (size_t)(0.8 * 1.92e6)) return;   // the sync search on the first 0.2 s, MIB-NB and SIB1-NB on all of it
        nb.active = false;
        const nbntn::CellRead cr = nbntn::readCell(nb.buf);
        const float pk = cr.npss;
        const int pci = cr.pci, ports = cr.ports, sfn = cr.sfn;
        const bool haveMib = cr.mibOk, haveSib1 = cr.sib1Ok;
        const nbntn::MibNb& mib = cr.mib;
        const nbntn::Sib1Nb& sib1 = cr.sib1;
        nb.buf.clear(); nb.buf.shrink_to_fit();
        if (pk < 14.f) return;
        for (auto& e : otherSeen)
            if (std::fabs(e.offsetHz - nb.offHz) < e.widthKhz * 500 + 20e3 && e.widthKhz > 100) {
                const double cMhz = ((dialHz > 0 ? dialHz : 0) + nb.offHz + cr.cfoHz - sigOff) / 1e6;
                char t[1024];
                if (haveMib)
                    snprintf(t, sizeof t, "a 3GPP NB-IoT / NB-NTN carrier: physical cell ID %d, master block read (%d antenna port%s, frame %d): %s%s%s", pci,
                             ports, ports == 1 ? "" : "s", sfn, nbntn::mibNbText(mib).c_str(), haveSib1 ? "; SIB1: " : "",
                             haveSib1 ? nbntn::sib1NbText(sib1).c_str() : "");
                else if (pci >= 0) snprintf(t, sizeof t, "a 3GPP NB-IoT / NB-NTN carrier: its sync signals (NPSS, NSSS) found, physical cell ID %d", pci);
                else snprintf(t, sizeof t, "a 3GPP NB-IoT / NB-NTN carrier: its sync signal (NPSS) found, every 10 ms");
                if (e.widthKhz <= 200) e.confirmed = t;
                else {   // one of several side by side: each carrier's result, by frequency
                    char at[48];
                    snprintf(at, sizeof at, "at %.4f MHz: ", cMhz);
                    e.confirmed += (e.confirmed.empty() ? "" : " | ") + std::string(at) + t;
                }
                e.fit = e.confirmed;
                char w2[1024];
                if (haveMib) snprintf(w2, sizeof w2, "3GPP narrowband carrier (NB-IoT / NB-NTN, as Skylo uses) at %.4f MHz: physical cell ID %d, %s%s%s", cMhz, pci,
                                      nbntn::mibNbText(mib).c_str(), haveSib1 ? "; " : "", haveSib1 ? nbntn::sib1NbText(sib1).c_str() : "");
                else if (pci >= 0) snprintf(w2, sizeof w2, "3GPP narrowband carrier (NB-IoT / NB-NTN, as Skylo uses) at %.4f MHz: sync signals found, physical cell ID %d", cMhz, pci);
                else snprintf(w2, sizeof w2, "3GPP narrowband carrier (NB-IoT / NB-NTN, as Skylo uses) at %.4f MHz: its sync signal found", cMhz);
                addEvent(0, 0, w2);
            }
    }
    std::vector<std::pair<double, double>> wideRanges;   // offsets (Hz) covered by wide signals: no GMR-1 carrier is tried there
    double psdAt(double offHz) const { return psd[(size_t)((((long)std::lround(offHz / binHz)) % NF + NF) % NF)]; }
    void detectOther() {
        wideRanges.clear();
        if (!gridKnown || psdN < 20) return;
        double floorBin;
        {
            std::vector<double> b(psd.begin(), psd.end());
            std::nth_element(b.begin(), b.begin() + (long)b.size() / 2, b.end());
            floorBin = std::max(b[b.size() / 2], 1e-30);
        }
        const double half = fs / 2 - 40e3;
        const int b0 = (int)std::ceil(-half / binHz), b1 = (int)std::floor(half / binHz);
        // the excess over the floor, smoothed over 2 kHz (notches, tones, widths) and over 8 kHz (finding weak wide signals)
        auto smooth = [&](double hz) {
            const int nb = std::max(1, (int)std::lround(hz / binHz));
            std::vector<double> e((size_t)(b1 - b0 + 1));
            for (int b = b0; b <= b1; b++) {
                double a = 0; int n = 0;
                for (int j = -nb / 2; j <= nb / 2; j++) { a += psd[(size_t)(((b + j) % NF + NF) % NF)]; n++; }
                e[(size_t)(b - b0)] = a / n / floorBin - 1;
            }
            return e;
        };
        const std::vector<double> ex = smooth(2000), ex8 = smooth(8000);
        auto exAt = [&](double f) { const long b = std::lround(f / binHz) - b0; return b >= 0 && b < (long)ex.size() ? ex[(size_t)b] : 0.0; };
        // a run starts 6 x the spread of the 8 kHz excess on empty spectrum over the floor (at least 0.5 dB, at most 3 dB)
        double runBar;
        {
            std::vector<double> lo;
            for (double v : ex8) if (v < 0) lo.push_back(-v);
            std::sort(lo.begin(), lo.end());
            const double sigma = lo.empty() ? 0.1 : 1.4826 * lo[lo.size() / 2];
            runBar = std::clamp(6 * sigma, 0.12, 1.0);
        }
        // the grid edge near a frequency, and the channel centre on each side of it
        auto nearestCentre = [&](double f) { const double c0 = chanCentre(0); return c0 + std::round((f - c0) / kChanSpacing) * kChanSpacing; };
        std::vector<std::pair<double, double>> segs;   // start, end (Hz)
        for (size_t i = 0; i < ex.size();) {
            if (ex8[i] <= runBar) { i++; continue; }
            size_t j = i;
            while (j + 1 < ex8.size() && ex8[j + 1] > runBar) j++;
            double s0 = (b0 + (double)i) * binHz;
            const double s1 = (b0 + (double)j) * binHz;
            for (double e = nearestCentre(s0) + kChanSpacing / 2; e < s1; e += kChanSpacing) {
                if (e <= s0) continue;
                const double l = exAt(e - kChanSpacing / 2), r = exAt(e + kChanSpacing / 2), m = exAt(e);
                if (m < 0.3 * std::min(l, r)) { segs.push_back({s0, e}); s0 = e; }
            }
            segs.push_back({s0, s1});
            i = j + 1;
        }
        std::vector<ThurayaOtherSignal> found;
        for (auto [a, b] : segs) {
            // the width where the excess is half its peak: for a root raised cosine signal that is its symbol rate, at any SNR (the 8 kHz
            // smoothing finds the peak of a weak wide signal, the 2 kHz one keeps a tone narrow)
            auto ex8At = [&](double f) { const long k = std::lround(f / binHz) - b0; return k >= 0 && k < (long)ex8.size() ? ex8[(size_t)k] : 0.0; };
            // narrow peaks (a tone next to a carrier) first: 7 dB or more and twice the 8 kHz average; reported on their own and left out below
            std::vector<double> tones;
            for (double f = a; f <= b; f += binHz) {
                const double v = exAt(f);
                if (v > 4 && v > 2 * ex8At(f) && v >= exAt(f - binHz) && v > exAt(f + binHz) && (tones.empty() || f - tones.back() > 6e3)) tones.push_back(f);
            }
            auto nearTone = [&](double f) { for (double t : tones) if (std::fabs(f - t) < 5e3) return true; return false; };
            for (double t : tones) {
                if (std::fabs(t - sigOff) < 3000) continue;                     // the radio's own DC spike
                ThurayaOtherSignal o;
                o.offsetHz = t; o.widthKhz = (float)(2 * binHz / 1000); o.snrDb = (float)(10 * std::log10(exAt(t) + 1));
                o.freqMhz = ((dialHz > 0 ? dialHz : 0) + t - sigOff) / 1e6;
                o.fit = "narrow (a tone, a beacon or a spur)";
                found.push_back(o);
            }
            double pk0 = 0, pk20 = 0;
            for (double f = a; f <= b; f += binHz) if (!nearTone(f)) { pk0 = std::max(pk0, ex8At(f)); pk20 = std::max(pk20, exAt(f)); }
            // the strongest thing in the run (its width at half its peak) and, when the run is much wider than that, its plateau: a wide
            // flat signal (an LTE or NR carrier) touching a stronger narrow one (a GMR-1 carrier beside it) was lost below the half-peak bar
            struct Cand { double lo, hi, pk, pk2; };
            std::vector<Cand> cands;
            {
                double lo = b, hi = a;
                for (double f = a; f <= b; f += binHz) if (!nearTone(f) && exAt(f) > 0.5 * pk0 && ex8At(f) > 0.5 * pk0) { lo = std::min(lo, f); hi = std::max(hi, f); }
                cands.push_back({lo, hi, pk0, pk20});
                if (hi >= lo && b - a > 150e3 && b - a > 3 * (hi - lo + binHz)) {
                    std::vector<double> lv;
                    for (double f = a; f <= b; f += binHz) if (!nearTone(f)) lv.push_back(ex8At(f));
                    std::nth_element(lv.begin(), lv.begin() + (long)lv.size() / 2, lv.end());
                    const double plateau = lv[lv.size() / 2];
                    double lo2 = b, hi2 = a;
                    for (double f = a; f <= b; f += binHz) if (!nearTone(f) && ex8At(f) > 0.5 * plateau) { lo2 = std::min(lo2, f); hi2 = std::max(hi2, f); }
                    if (plateau > runBar && hi2 - lo2 > 3 * (hi - lo + binHz)) cands.push_back({lo2, hi2, plateau, plateau});
                }
            }
            for (const Cand& cd : cands) {
            const double lo = cd.lo, hi = cd.hi, pk = cd.pk, pk2 = cd.pk2;
            if (hi < lo || pk < runBar) continue;
            const double w = hi - lo + binHz, mid = 0.5 * (lo + hi);
            if (std::fabs(mid - sigOff) < 3000 && w < 8000) continue;          // the radio's own DC spike
            const double offGrid = std::fabs(mid - nearestCentre(mid));
            if (w >= 12e3 && w <= 32e3 && offGrid < 4000) continue;             // one GMR-1 carrier (23.4 kHz at half power)
            if (w < 12e3 && pk2 < 4) continue;                                  // narrow: 7 dB or more (noise peaks on a raised floor reach 3 dB)
            ThurayaOtherSignal o;
            o.offsetHz = mid; o.widthKhz = w / 1000; o.snrDb = (float)(10 * std::log10(std::max(pk, pk2) + 1));
            o.freqMhz = ((dialHz > 0 ? dialHz : 0) + mid - sigOff) / 1e6;
            char t[120];
            if (w < 8000) snprintf(t, sizeof t, "narrow (a tone, a beacon or a spur)");
            else if (w <= 32e3) snprintf(t, sizeof t, "carrier-sized but %.1f kHz off the 31.25 kHz grid", offGrid / 1000);
            else {
                // GMR-1 3G packet carriers (TS 101 376-5-5 table 4.3): m x 23.4 ksymbol/s in m x 31.25 kHz, m = 2, 4, 5 or 10. The width at half
                // power is the symbol rate. A carrier of an even m sits 15.625 kHz above the grid.
                int m3g = 0;
                for (int m : {2, 4, 5, 10}) if (std::fabs(w / (kSymRate * m) - 1) < 0.12) m3g = m;
                const double gridOff = std::fabs(mid - (m3g % 2 ? 0.0 : 15625.0) - nearestCentre(mid - (m3g % 2 ? 0.0 : 15625.0)));
                if (m3g && gridOff < 4000)
                    snprintf(t, sizeof t, "a GMR-1 3G packet carrier: %.1f kHz, %.1f ksymbol/s", m3g * kChanSpacing / 1000, m3g * kSymRate / 1000);
                else if (w >= 160e3 && w <= 200e3) snprintf(t, sizeof t, "the width of an NB-IoT / NB-NTN carrier (180 kHz)");
                else if (int nc = 0, sp = 0; nbSideBySide(w, nc, sp))
                    snprintf(t, sizeof t, "the width of %d NB-IoT / NB-NTN carriers side by side (%d kHz apart)", nc, sp / 1000);
                else if (m3g) snprintf(t, sizeof t, "the width of a GMR-1 3G packet carrier (%d channels), but %.1f kHz off its grid", m3g, gridOff / 1000);
                else if (w >= 3.0e6) snprintf(t, sizeof t, "unknown, the size of an LTE or 5G NR carrier (searched for 5G sync blocks)");
                else snprintf(t, sizeof t, "unknown");
            }
            o.fit = t;
            found.push_back(o);
            if (w > 40e3) wideRanges.push_back({lo - 8e3, hi + 8e3});
            }
        }
        auto& list = otherSeen;
        for (const auto& o : found) {
            ThurayaOtherSignal* m = nullptr;
            for (auto& e : list) if (std::fabs(e.offsetHz - o.offsetHz) < std::max(5000.0, 0.4 * o.widthKhz * 1000)) { m = &e; break; }
            if (!m) { list.push_back(o); m = &list.back(); m->firstSec = now; m->scans = 0; }
            else {
                const double f = m->firstSec; const int sc = m->scans; const bool rep = m->reported; const std::string cf3 = m->confirmed;
                *m = o; m->firstSec = f; m->scans = sc; m->reported = rep; m->confirmed = cf3;
            }
            m->scans++; m->lastSec = now;
            if (!m->confirmed.empty()) m->fit = m->confirmed;
            // a signal of NB-IoT / NB-NTN width (or several side by side): look for each carrier's sync signal once, one at a time
            if (m->scans >= 3 && m->fit.find("NB-IoT") != std::string::npos && fs >= 1.92e6) {
                std::vector<double> centres{m->offsetHz};
                int nc = 0, sp = 0;
                if (m->widthKhz > 200 && nbSideBySide(m->widthKhz * 1000, nc, sp)) {
                    centres.clear();
                    for (int i = 0; i < nc; i++) centres.push_back(m->offsetHz + (i - (nc - 1) / 2.0) * sp);
                }
                for (double c : centres) {
                    bool tried = false;
                    for (double f : nbTried) if (std::fabs(f - c) < 20e3) tried = true;
                    if (!tried) { nbTried.push_back(c); nbQueue.push_back(c); }
                }
            }
            // a signal the size of an LTE or 5G NR carrier: look for 5G SS blocks once
            if (m->scans >= 3 && m->widthKhz >= 3000 && m->confirmed.empty() && dialHz > 0 && !nrp.active) {
                bool tried = false;
                for (double f : nrTried) if (std::fabs(f - m->offsetHz) < 1e6) tried = true;
                if (!tried) {
                    nrTried.push_back(m->offsetHz);
                    nrp.active = true; nrp.lo = m->offsetHz - m->widthKhz * 500; nrp.hi = m->offsetHz + m->widthKhz * 500; nrp.buf.clear();
                }
            }
            // anything else not yet known (and not a tone): measure its symbol rate and modulation once, one at a time
            if (m->scans >= 3 && m->confirmed.empty() && !bp.active && m->widthKhz >= 1.5 && m->widthKhz < 3000 &&
                m->fit.find("a tone") == std::string::npos && m->fit.find("NB-IoT") == std::string::npos &&
                m->fit.rfind("a GMR-1 3G packet carrier", 0) != 0) {
                bool tried = false;
                for (double f : bpTried) if (std::fabs(f - m->offsetHz) < std::max(3e3, 0.3 * m->widthKhz * 1000)) tried = true;
                if (!tried) {
                    bpTried.push_back(m->offsetHz);
                    bp.active = true; bp.offHz = m->offsetHz; bp.ph = 0; bp.buf.clear();
                    bp.widthHz = m->widthKhz * 1000;
                    bp.rate = std::min(fs, std::max(4 * bp.widthHz, 8000.0));
                    bp.need = (size_t)std::clamp(4 * bp.rate, 65536.0, 262144.0);
                    bp.d = std::max(1, (int)std::floor(fs / (8 * bp.rate)));
                    bp.pre.clear();
                    bp.rs.configure(fs / bp.d, bp.rate, 8);
                }
            }
            if (!nb.active && !nbQueue.empty()) {
                nb.active = true; nb.offHz = nbQueue.front(); nb.ph = 0; nb.buf.clear();
                nbQueue.erase(nbQueue.begin());
                nb.rs.configure(fs, 1.92e6, 8);
            }
            if (m->scans == 3 && !m->reported) {
                m->reported = true;
                char b[240];
                snprintf(b, sizeof b, "a signal that is not a GMR-1 carrier: %.4f MHz, %.1f kHz wide, %.1f dB over the floor (%s)",
                         m->freqMhz, m->widthKhz, m->snrDb, m->fit.c_str());
                addEvent(0, 0, b);
            }
        }
        list.erase(std::remove_if(list.begin(), list.end(), [&](const ThurayaOtherSignal& e) { return now - e.lastSec > 60; }), list.end());
        while (list.size() > 40) list.erase(list.begin());
        tel.otherSignals.clear();   // shown once seen in three scans
        for (const auto& e : list) if (e.scans >= 3) tel.otherSignals.push_back(e);
    }
    bool inWide(int k) const { const double f = chanCentre(k); for (auto [a, b] : wideRanges) if (f > a && f < b) return true; return false; }
    // on the skirt of a wide signal: within a tenth of its width outside it (its roll-off is still over the floor there)
    bool nearWide(int k) const {
        const double f = chanCentre(k);
        for (auto [a, b] : wideRanges) { const double m = 0.1 * (b - a); if (f > a - m && f < b + m) return true; }
        return false;
    }

    void scanChannels() {
        if (psdN == 0) return;
        // the grid offset (the receiver's frequency error): the shift that puts the most power into the channel centres
        bool locked = false;
        for (auto& c : chans) if (c->locked && c->role == 1) locked = true;
        if (!locked) {
            double best = -1e30, bestShift = 0, cur = -1e30, sum = 0;
            int nsh = 0;
            const double saved = gridShift;
            const double step = std::max(binHz, 250.0);
            // each channel weighted by how far its whole width stands over the floor: in a wide capture most channels are empty, and their
            // noise would swamp the few carriers (equal for every shift on average, so no shift is favoured)
            double floorBin = 0;
            {
                std::vector<double> b(psd.begin(), psd.end());
                std::nth_element(b.begin(), b.begin() + (long)b.size() / 2, b.end());
                floorBin = std::max(b[b.size() / 2], 1e-30);
            }
            for (double s = -15625; s < 15625; s += step) {
                gridShift = s;
                int k0, k1; gridRange(k0, k1);
                std::vector<double> pw;
                // a carrier's power sits in its middle (RRC, 0.35 roll-off: 15.8 kHz each side), the gaps between carriers are low: the centre
                // against the higher of its two edges (symmetric, so no shift is favoured). A channel on the edge of a wide flat signal (an
                // NB-NTN carrier) has one edge low and one high: against the higher one it counts for nothing, where against their mean it
                // pulled the grid half a channel off. Each carrier votes about equally (its weight stops growing at 3 dB over the floor, its
                // contrast is taken relative to its own power; under 0.4 dB over the floor it has no vote): weighted by power, one strong carrier off the grid (a 36 kHz one 11.7 kHz off)
                // outvoted the broadcast carrier and pulled the grid with it
                for (int k = k0; k <= k1; k++) {
                    const double cc = chanCentre(k);
                    const double w = std::clamp((binPower(cc, 12e3) / floorBin - 1.1) / 0.9, 0.0, 1.0);   // empty channels (the max of two noisy edges is biased high) get no vote
                    const double c8 = binPower(cc, 8e3), e = std::max(binPower(cc + 15625, 2.5e3), binPower(cc - 15625, 2.5e3));
                    pw.push_back(w * (c8 - e) / std::max(c8 + e, 1e-30));
                }
                double sh = 0;
                for (double v : pw) sh += v;   // not clipped: a linear high-pass of the spectrum, zero on noise and on slow ripple
                sum += sh; nsh++;
                if (sh > best) { best = sh; bestShift = s; }
                if (std::fabs(s - saved) < step / 2) cur = sh;
            }
            // weak carriers make the best offset wander; every change empties the unlocked channels, so a new offset has to win clearly in two
            // scans running (the FCCH search covers a few kHz of error anyway)
            gridShift = saved;
            // each centred carrier adds up to about 1: the grid is known once the best offset stands a third of a carrier over the average
            // offset, and a new one has to beat the current one by a tenth of a carrier (or 15 %)
            const bool clear = nsh > 0 && best - sum / nsh > 0.3;
            if (clear && (!gridKnown || best > cur + std::max(0.1, 0.15 * std::fabs(cur)))) {
                if (!gridKnown || std::fabs(bestShift - gridCand) < 1.5 * step) { gridShift = bestShift; gridCand = 1e9; }
                else gridCand = bestShift;
            } else gridCand = 1e9;
            gridKnown = gridKnown || clear;
            if (std::fabs(gridShift - saved) > 1.0)
                for (auto& c : chans) if (!c->locked) { retune(*c); c->base += (int64_t)c->buf.size(); c->buf.clear(); }   // old samples were mixed elsewhere
        }
        int k0, k1; gridRange(k0, k1);
        std::vector<std::pair<double, int>> pw;
        std::vector<double> all;
        spectrumDb.clear();
        spectrumStart = (dialHz > 0 ? dialHz : 0) + chanCentre(k0) - sigOff;
        for (int k = k0; k <= k1; k++) {
            const double p = binPower(chanCentre(k), 12e3);
            pw.push_back({p, k});
            all.push_back(p);
            spectrumDb.push_back((float)(10 * std::log10(p + 1e-30)));
        }
        if (all.empty()) return;
        std::vector<double> sorted = all;
        std::sort(sorted.begin(), sorted.end());
        const double floor = sorted[sorted.size() / 5];
        // the detection bar: 6 x the spread of the lower half of the channels (empty ones; the spectrum is averaged over about 2 s, so the spread
        // is a few hundredths of a dB) and at least 0.15 dB
        {
            std::vector<double> low;
            for (size_t i = 0; i < (sorted.size() + 1) / 2; i++) low.push_back(10 * std::log10(std::max(sorted[i] / std::max(floor, 1e-30), 1e-6)));
            std::vector<double> dev;
            const double med = low[low.size() / 2];
            for (double v : low) dev.push_back(std::fabs(v - med));
            std::sort(dev.begin(), dev.end());
            const double sigma = 1.4826 * dev[dev.size() / 2];
            addDb = (float)std::clamp(6 * sigma, 0.15, 0.6);
        }
        // a strong carrier leaks about -26 dB of its excess power into the next channels: a neighbour counts only above -17 dB of that
        for (size_t i = 0; i < pw.size(); i++) {
            const double ex = pw[i].first / std::max(floor, 1e-30) - 1;
            double nb = 0;
            if (i > 0) nb = std::max(nb, all[i - 1] / std::max(floor, 1e-30) - 1);
            if (i + 1 < pw.size()) nb = std::max(nb, all[i + 1] / std::max(floor, 1e-30) - 1);
            if (ex < 0.02 * nb) pw[i].first = std::min(pw[i].first, floor);
        }
        int active = 0;
        for (auto& [p, k] : pw) {
            const double snr = 10 * std::log10(std::max(p / std::max(floor, 1e-30), 1e-6));
            Chan* c = find(k);
            // the spectrum is averaged over about 2 s (thousands of FFTs): a carrier 0.5 dB above the floor is already certain
            if (snr > 1) active++;
            if (c) { c->powerDb = (float)(10 * std::log10(p + 1e-30)); c->snrDb = (float)snr; if (snr > addDb) c->lastActiveSec = now; }
        }
        tel.carriersSeen = (int)pw.size();
        tel.carriersActive = active;
        detectOther();
        // add the strongest active carriers not watched yet (not inside a wider signal: no GMR-1 carrier there)
        std::sort(pw.begin(), pw.end(), [](auto& a, auto& b) { return a.first > b.first; });
        for (auto& [p, k] : pw) {
            if ((int)chans.size() >= maxCarriers) break;
            const double snr = 10 * std::log10(std::max(p / std::max(floor, 1e-30), 1e-6));
            if (snr < addDb) break;
            if (find(k) || inWide(k)) continue;
            { auto it = noLockUntil.find(k); if (it != noLockUntil.end() && now < it->second) continue; }
            addChan(k, (float)snr);
        }
        // drop carriers quiet for 15 s (not broadcast carriers); a weak one with no busy timeslot for 20 s waits a minute before another try
        chans.erase(std::remove_if(chans.begin(), chans.end(), [&](const std::unique_ptr<Chan>& c) {
            if (c->role != 1 && c->snrDb < 0.6f && now - c->addedSec > 20 && now - c->lastBusySec > 20) { noLockUntil[c->idx] = now + 60; return true; }
            if (c->role != 1 && c->lastGoodSec == 0 && c->lastBusySec < 0 && inWide(c->idx)) return true;   // part of a wider signal
            // on a wide signal's skirt and no block or traffic burst in 20 s: its roll-off, not a carrier (a real one there shows bursts and stays)
            if (c->role != 1 && c->lastGoodSec == 0 && now - c->addedSec > 20 && nearWide(c->idx) && c->tel.voiceBursts + c->tel.keepAlive + c->tel.facchClear
                + c->tel.facchCiphered + c->tel.sdcch + c->tel.data6 + c->tel.data9 == 0) { noLockUntil[c->idx] = now + 300; return true; }
            return c->role != 1 && now - c->lastActiveSec > 15;
        }), chans.end());
    }

    Chan* find(int k) { for (auto& c : chans) if (c->idx == k) return c.get(); return nullptr; }

    void addChan(int k, float snr) {
        auto c = std::make_unique<Chan>();
        c->idx = k; c->arfcn = arfcnOf(k); c->addedSec = now;
        retune(*c);
        c->rs.configure(fo, kChanRate, 8);
        c->t0 = (int64_t)std::llround(absPos);
        c->base = c->t0;
        c->snrDb = snr; c->lastActiveSec = now;
        c->nextAcqSec = now + 0.4;
        chans.push_back(std::move(c));
    }

    void retune(Chan& c) {
        c.offHz = chanCentre(c.idx);
        c.bin = (int)std::lround(c.offHz / binHz);
        c.residHz = c.offHz - c.bin * binHz;
    }

    // ---- input ----
    void feed(const cf32* x, size_t n) {
        if (!isReady) return;
        if (nb.active) nbFeed(x, n);
        if (nrp.active) nrFeed(x, n);
        if (bp.active) bpFeed(x, n);
        while (n > 0) {
            const size_t need = (size_t)NF - inFill;
            const size_t take = std::min(need, n);
            if (invert) for (size_t i = 0; i < take; i++) inBuf[inFill + i] = std::conj(x[i]);
            else std::copy(x, x + take, inBuf.begin() + (long)inFill);
            inFill += take; x += take; n -= take;
            if (inFill == (size_t)NF) {
                block();
                std::copy(inBuf.begin() + H, inBuf.end(), inBuf.begin());
                inFill = (size_t)(NF - H);
            }
        }
    }

    void block() {
        std::copy(inBuf.begin(), inBuf.end(), work.begin());
        fftBig->forward(work.data());
        psdN++;
        const double a = std::max(1.0 / psdN, (H / fs) / 2.0);   // a running mean, then an average over about 2 s
        for (int i = 0; i < NF; i++) psd[(size_t)i] += a * (std::norm(work[(size_t)i]) / ((double)NF * NF) - psd[(size_t)i]);
        const double dt = H / fs;
        now += dt;
        for (auto& cp : chans) extract(*cp);
        absPos += H / fs * kChanRate;
        blocks++;
        for (auto& cp : chans) process(*cp);
        if (now >= nextScan) { scanChannels(); nextScan = now + kScanSec; }
        if (now >= nextPublish) { publish(); nextPublish = now + kPublishSec; }
    }

    void extract(Chan& c) {
        for (int j = -M / 2; j < M / 2; j++) {
            const int b = ((c.bin + j) % NF + NF) % NF;
            small[(size_t)((j + M) % M)] = work[(size_t)b] * Hf[(size_t)((j + M) % M)];
        }
        fftSmall->inverse(small.data());
        const float sgn = ((int64_t)c.bin * blocks) & 1 ? -1.f : 1.f;
        for (int i = M / 2; i < M; i++) small[(size_t)i] *= sgn;
        c.rsOut.clear();
        c.rs.process(small.data() + M / 2, (size_t)(M / 2), c.rsOut);
        // fine mix (grid remainder + measured offset), then the matched filter
        const auto& h = rrcTaps();
        const size_t L = h.size();
        const double w = -2 * kPi * (c.residHz + c.cfoHz) / kChanRate;
        if (c.hist.size() != L) c.hist.assign(L, cf());
        for (const cf& v0 : c.rsOut) {
            const cf v = v0 * cf((float)std::cos(c.ncoPh), (float)std::sin(c.ncoPh));
            c.ncoPh += w;
            if (c.ncoPh > kPi) c.ncoPh -= 2 * kPi; else if (c.ncoPh < -kPi) c.ncoPh += 2 * kPi;
            std::rotate(c.hist.begin(), c.hist.begin() + 1, c.hist.end());
            c.hist.back() = v;
            cf a;
            for (size_t i = 0; i < L; i++) a += c.hist[i] * h[L - 1 - i];
            c.buf.push_back(a);
        }
        c.produced += (int64_t)c.rsOut.size();
    }

    // ---- per carrier ----
    double bufIdx(const Chan& c, double absIdx) const { return absIdx - (double)c.base; }

    void process(Chan& c) {
        const int64_t end = c.base + (int64_t)c.buf.size();
        if (!c.locked) {
            // a broadcast carrier from another beam's frame lock? try the FCCH on our own data first
            const size_t acqLen = (size_t)(kAcqPeriods * kFcchPeriod + 1024);
            if (now >= c.nextAcqSec && c.buf.size() >= acqLen) {
                std::vector<cf> seg(c.buf.end() - (long)acqLen, c.buf.end());
                const FcchHit h = fcchSearchFast(seg, kAcqPeriods);
                c.acqTries++;
                if (h.found) {
                    const double abs = (double)(end - (int64_t)seg.size()) + h.start;
                    lockBroadcast(c, abs, h.cfoHz);
                } else {
                    c.nextAcqSec = now + (c.acqTries < 4 ? 0.5 : 10.0);
                    if (c.acqTries >= 2 && c.role == 0) c.role = 2;
                }
            }
            if (!c.locked && c.role == 2) followBeamTiming(c);
        }
        // a carrier with nothing decoded for a while: is it a GMR-1 3G broadcast carrier (FCCH3)? Tried every 10 s, on the last second.
        if (c.role != 1 && !c.fcch3 && c.lastGoodSec == 0 && c.lastBusySec < 0 && now - c.addedSec > 3 && now >= c.next3Sec) {
            const size_t len = (size_t)(kAcqPeriods * kFcchPeriod + 1024);
            if (c.buf.size() >= len) {
                c.next3Sec = now + 10;
                const float pk = fcch3Search(std::vector<cf>(c.buf.end() - (long)len, c.buf.end()));
                if (pk > 14.f) {
                    c.fcch3 = true;
                    noteUnknown(c.arfcn, "a GMR-1 3G broadcast carrier (FCCH3 chirp) on carrier " + std::to_string(c.arfcn), "");
                }
            }
        }
        // nothing decoded on it (no block, under 20 traffic bursts: APSK bursts now and then pass as voice): measure what it is (symbol
        // rate, modulation; nothing of its content). GMR-1 3G and GmPRS packet bursts share the channel grid and can be 16APSK or 32APSK,
        // which GMR-1 circuit bursts never are. 24 stretches of 8192 samples (about 2 s of signal) are collected, spectra averaged
        const uint64_t trafficSeen = c.tel.voiceBursts + c.tel.keepAlive + c.tel.facchClear + c.tel.facchCiphered + c.tel.sdcch + c.tel.data6 + c.tel.data9;
        if (c.role != 1 && !c.fcch3 && !c.blindDone && c.lastGoodSec == 0 && trafficSeen < 20 && now - c.addedSec > 2) {
            const int64_t endAt = c.base + (int64_t)c.buf.size();
            constexpr size_t kLen = 8192;
            if (c.buf.size() >= kLen && endAt >= c.blindNext) {
                c.blindNext = endAt + (int64_t)kLen;
                // TDMA: the empty timeslots hold only noise, which x^12 raises far above the line; they are set to zero (slots under a
                // third of the busy ones' typical power)
                std::vector<cf32> x(c.buf.end() - (long)kLen, c.buf.end());
                std::vector<double> sp;
                for (size_t i = 0; i + kSlotSamples <= x.size(); i += kSlotSamples) {
                    double e = 0;
                    for (size_t j = i; j < i + kSlotSamples; j++) e += std::norm(x[j]);
                    sp.push_back(e);
                }
                std::vector<double> v = sp;
                std::nth_element(v.begin(), v.begin() + (long)(v.size() * 8 / 10), v.end());
                const double bar = v[v.size() * 8 / 10] / 3;
                for (size_t q = 0; q < sp.size(); q++)
                    if (sp[q] < bar) std::fill(x.begin() + (long)(q * kSlotSamples), x.begin() + (long)((q + 1) * kSlotSamples), cf32());
                c.blindBlocks.push_back(std::move(x));
            }
            if (c.blindBlocks.size() >= 24) {
                c.blindDone = true;
                const blind::Result r = blind::measure(c.blindBlocks, kSymRate * kSps, kSymRate);
                c.blindBlocks.clear(); c.blindBlocks.shrink_to_fit();
                // reported unless it looks like GMR-1's own bursts (pi/4-QPSK at 23.4 ksymbol/s, or its unique words' comb: a quiet traffic carrier)
                const bool gmrRate = r.rateFound && std::fabs(r.symRate / kSymRate - 1) < 0.015;
                const bool gmrLike = gmrRate && (r.pi4 || r.order == 8 || r.order == 4 || r.frameHz > 0);   // a comb: unique words
                if ((r.rateFound || r.order) && !gmrLike) {
                    std::string w = "a carrier on the grid with no GMR-1 bursts, " + blind::text(r);
                    if (r.apsk || (gmrRate && r.order == 0))
                        w += " (GMR-1 bursts would show a pi/4-QPSK line: likely packet bursts in 16APSK or 32APSK, GMR-1 3G or GmPRS)";
                    noteUnknown(c.arfcn, w, "");
                }
            }
        } else if (!c.blindBlocks.empty()) { c.blindBlocks.clear(); c.blindBlocks.shrink_to_fit(); }
        if (c.locked && c.leader >= 0) {
            // follow the broadcast carrier: its timing (the sample clock drifts), its frame number and its frequency error
            const Chan* L = find(c.leader);
            if (L && L->locked && !L->provisional) {
                c.frameRef = L->frameRef;
                c.fnBase = L->fnBase;
                if (std::fabs(L->cfoHz - c.cfoHz) > 2) {
                    c.cfoBefore = L->cfoHz - c.cfoHz; c.cfoFixAt = (double)end; c.cfoHz = L->cfoHz;
                }
            } else { c.locked = false; c.leader = -1; c.tel.role = 0; }
        }
        if (c.locked) runFrames(c, end);
        // keep about nine frames
        const size_t keep = (size_t)(kAcqPeriods * kFcchPeriod + 2 * kFrameSamples);
        if (c.buf.size() > keep + (size_t)kFrameSamples) {
            const size_t drop = c.buf.size() - keep;
            c.buf.erase(c.buf.begin(), c.buf.begin() + (long)drop);
            c.base += (int64_t)drop;
        }
    }

    void followBeamTiming(Chan& c) {
        // traffic carriers take the frame timing of a locked broadcast carrier (frames are aligned across a beam's carriers)
        for (auto& o : chans) {
            if (o.get() == &c || !o->locked || o->role != 1 || o->provisional) continue;
            c.locked = true;
            c.leader = o->idx;
            c.frameRef = o->frameRef;
            c.cfoBefore = o->cfoHz - c.cfoHz;   // what the samples already buffered still carry
            c.cfoHz = o->cfoHz;   // the same receiver error
            c.cfoFixAt = (double)(c.base + (int64_t)c.buf.size());
            c.nextFrame = (int64_t)std::floor(((double)c.base - c.frameRef) / kFrameSamples) + 1;   // from the oldest whole frame buffered
            c.fnBase = o->fnBase;
            c.tel.role = 2;
            return;
        }
    }

    void lockBroadcast(Chan& c, double absStart, double cfo) {
        c.locked = true;
        c.role = 1;
        c.provisional = true; c.provHits = 0; c.provTries = 0; c.cfoPre = c.cfoHz;
        c.frameRef = absStart;
        c.cfoBefore = cfo;
        c.cfoFixAt = (double)(c.base + (int64_t)c.buf.size());
        c.cfoHz += cfo;
        const int64_t endIdx = c.base + (int64_t)c.buf.size();
        // start with the frames still in the buffer (the BCCH two frames after this FCCH)
        c.nextFrame = std::max<int64_t>(0, (int64_t)std::floor(((double)c.base - c.frameRef) / kFrameSamples) + 1);
        (void)endIdx;
        c.fcchMiss = 0;
        c.lastGoodSec = now;
        c.bcchHist.clear(); c.gbchHist[0].clear(); c.gbchHist[1].clear(); c.gbchPar = -1;
        c.fnBase = -1; c.fnDirect = false;   // frames now count from the new reference
    }

    // a provisional lock is real: the beam, its events, and the carriers waiting for frame timing
    void confirmBroadcast(Chan& c) {
        if (!c.provisional) return;
        c.provisional = false;
        c.lockedSec = now;
        c.tel.role = 1;
        tel.fcchBursts++;
        // the grid now follows the measured offset: every other carrier is placed again (unlocked ones start their buffers afresh); locked ones
        // keep the same total mix (their bin moves, their fine offset goes back by as much). Only the first beam moves the grid: a second
        // beam's FCCH measures the same receiver error again, with its own noise, and moving the grid for it would pull the first beam off.
        bool otherBeam = false;
        for (auto& o : chans) if (o.get() != &c && o->locked && o->role == 1 && !o->provisional) otherBeam = true;
        const double delta = c.cfoHz;
        if (std::fabs(delta) > 1 && !otherBeam) {
            gridShift += delta;
            gridKnown = true;
            for (auto& o : chans) {
                retune(*o);
                if (o->locked) o->cfoHz -= delta;
                else { o->base += (int64_t)o->buf.size(); o->buf.clear(); }
            }
        }
        // the receiver's offset seen on this carrier: the grid shift plus what the FCCH measured
        const double total = c.cfoHz + gridShift;
        tel.cfoHz = total;
        if (dialHz > 0) tel.ppm = total / dialHz * 1e6;
        char b[160];
        snprintf(b, sizeof b, "FCCH found: frame lock, frequency error %.0f Hz", total);
        addEvent(c.arfcn, 0, b);
        if (c.beam < 0) {
            ThurayaBeam bm; bm.arfcn = c.arfcn;
            beams.push_back(bm);
            c.beam = (int)beams.size() - 1;
        }
        // other carriers waiting for timing
        for (auto& o : chans) if (o.get() != &c && !o->locked && o->role == 2) followBeamTiming(*o);
    }

    // demodulate at the timing loop's prediction once the loop has settled (a confirmed lock some seconds old): at low SNR one burst's own
    // timing estimate is noisier than the loop's, which averages many
    bool atLoop(const Chan& c) const { return c.role == 1 && !c.provisional && now - c.lockedSec > 3; }
    double hintFor(const Chan& c, double absIdx) const { return absIdx < c.cfoFixAt ? c.cfoBefore : 0.0; }

    void runFrames(Chan& c, int64_t endIdx) {
        for (int guard = 0; guard < 8; guard++) {
            const double fStart = c.frameRef + (double)c.nextFrame * kFrameSamples;
            if (fStart + 34 * kSlotSamples + 64 > (double)endIdx) return;
            if (fStart - 64 < (double)c.base) { c.nextFrame++; continue; }
            if (c.role == 1) broadcastFrame(c, c.nextFrame, fStart);
            trafficFrame(c, c.nextFrame, fStart);
            c.nextFrame++;
            if (c.role == 1) c.frameRef += std::clamp(c.driftPerFrame, -0.5, 0.5);   // 0.5 samples per frame: about 130 ppm
        }
    }

    int64_t fnOf(const Chan& c, int64_t f) const { return c.fnBase >= 0 ? (c.fnBase + f) % 313344 : -1; }

    void broadcastFrame(Chan& c, int64_t f, double fStart) {
        const double s = fStart - (double)c.base;
        const int m8 = (int)(((f % 8) + 8) % 8);
        if (m8 == 0) {
            // FCCH: follow the timing and the frequency
            // (the window is narrow, so a low threshold is safe; the loops are slow because a weak chirp gives a noisy estimate)
            const FcchHit h = findFcch(c.buf, (size_t)std::max(0.0, s - 16), (size_t)std::max(0.0, s + 17), 0.3f);
            if (h.found) {
                const double err = h.start - s;
                const double w = std::clamp((double)h.peak, 0.3, 1.0);
                c.frameRef += 0.3 * w * std::clamp(err, -4.0, 4.0);
                c.driftPerFrame += 0.004 * w * std::clamp(err, -4.0, 4.0);   // second order: the radio's sample clock error
                const double hint = hintFor(c, fStart);
                const double d = h.cfoHz - hint;
                if (std::fabs(d) < 400) { const double g = 0.4 * w * d; c.cfoHz += g; c.cfoBefore = g; c.cfoFixAt = (double)(c.base + (int64_t)c.buf.size()); }
                c.fcchMiss = 0;
                tel.fcchBursts++;
                if (c.provisional && ++c.provHits >= 3) confirmBroadcast(c);
            }
            if (c.provisional && ++c.provTries >= 5) {
                // not the chirp after all (a data carrier's pattern): back to a traffic carrier, try again much later
                c.locked = false; c.provisional = false; c.role = 2; c.tel.role = 0; c.cfoHz = c.cfoPre; c.nextAcqSec = now + 15;
                return;
            }
            if (h.found) return;
            if (++c.fcchMiss > 25 && now - c.lastGoodSec > 8) {
                c.locked = false; c.role = 0; c.tel.role = 0; c.acqTries = 0; c.nextAcqSec = now;
                addEvent(c.arfcn, 0, "FCCH lost");
            }
            return;
        }
        if (m8 == 2) {
            const BurstResult r = demodBurst(c.buf, s, BurstType::Bcch, 6, 0.2f, hintFor(c, fStart), atLoop(c));
            c.tel.bursts++;
            // nothing decoded yet anywhere: try this burst's mirror image too (I and Q swapped). One clean decode that parses proves it
            const auto tryMirror = [&] {
                if (tel.blocksOk > 0 || invertFlips >= 2 || mirrorProven) return;
                std::vector<cf> m(c.buf.size());
                for (size_t i = 0; i < m.size(); i++) m[i] = std::conj(c.buf[i]);
                const BurstResult rm = demodBurst(m, s, BurstType::Bcch, 6, 0.3f, -hintFor(c, fStart), atLoop(c));
                if (!rm.found) return;
                Decoded dm;
                { ListDecoding ld(1); dm = decodeBcch(rm.soft); }
                gmr1::SystemInfo si;
                if (dm.ok && dm.octets.size() >= 24 && gmr1::parseBcch(dm.octets.data(), si)) mirrorProven = true;
            };
            if (!r.found) { tryMirror(); c.tel.crcBad++; tel.blocksBad++; return; }
            c.bcchFound++; c.bcchStrong += r.snrDb >= 4;
            if (c.bcchFound > 5) {   // (the first few come before the timing loop has settled)
                c.snrAvgN = std::min(c.snrAvgN + 1, 20);   // a running mean, then the last 20 or so
                c.snrAvgDb += (r.snrDb - c.snrAvgDb) / c.snrAvgN;
            }
            Decoded d;
            { ListDecoding ld(r.uwCorr >= 0.5f ? kListSize : 1); d = decodeBcch(r.soft); }   // a BCCH block is always sent: list decoding once a burst shows
            c.tel.burstSnrDb = r.snrDb;
            bool combined = false;
            if (!d.ok) { d = combineBcch(c, r.soft); combined = d.ok; }
            c.bcchHist.push_front(r.soft);
            if (c.bcchHist.size() > 32) c.bcchHist.pop_back();
            if (!d.ok) { tryMirror(); c.tel.crcBad++; tel.blocksBad++; return; }
            confirmBroadcast(c);
            c.tel.crcOk++; tel.blocksOk++; tel.bcchBlocks++;
            c.lastGoodSec = now;
            lastBcchOk = now;
            lastSyms = r.syms;
            c.frameRef += 0.2 * r.timingSyms * kSps;
            if (d.ok) c.driftPerFrame += 0.003 * std::clamp((double)r.timingSyms * kSps, -4.0, 4.0);
            if (c.beam >= 0) {
                ThurayaBeam& bm = beams[(size_t)c.beam];
                const bool had3A = bm.si.has3A;
                const int v2 = bm.si.class2Version, v3 = bm.si.class3Version;
                const bool had2A = bm.si.has2A;
                parseBcch(d.octets.data(), bm.si);
                bm.lastSec = now;
                noteSegment(c.arfcn, d.octets.data());
                // unusual access: a test cell, a barred beam, or ordinary phones (classes 0 - 9) barred while special classes are not
                if (bm.si.has1A && !accessNoted.count(c.arfcn)) {
                    accessNoted.insert(c.arfcn);
                    const int ac = bm.si.accessClasses;
                    std::string w;
                    if (bm.si.testCell) w += "a test cell (only test terminals may use it); ";
                    if (bm.si.cellBarred) w += "barred to all terminals; ";
                    if ((ac & 0x3FF) == 0x3FF && (ac & 0xF800) != 0xF800) {
                        static const char* sp[5] = {"operator use", "security services", "public utilities", "emergency services", "operator staff"};
                        w += "ordinary phones barred, open to:";
                        for (int k = 11; k <= 15; k++) if (!(ac >> k & 1)) { w += " "; w += sp[k - 11]; w += ","; }
                        w.back() = ';'; w += " ";
                    } else if (ac & 0x3FF) {
                        char q[80]; snprintf(q, sizeof q, "%d of the 10 ordinary access classes barred; ", __builtin_popcount((unsigned)(ac & 0x3FF)));
                        w += q;
                    }
                    if (!w.empty()) { w.resize(w.size() - 2); addEvent(c.arfcn, 0, "unusual access on this beam: " + w); }
                }
                if (!bm.si.unknownSegment.empty()) {
                    std::string hex;
                    for (int i = 0; i < 24; i++) { char h[4]; snprintf(h, sizeof h, "%02X", d.octets[(size_t)i]); hex += h; }
                    noteUnknown(c.arfcn, "broadcast " + bm.si.unknownSegment, hex);
                }
                // a combined 2A block may hold an older repeat's frame number: it is used only until a 2A block decodes on its own
                if (bm.si.block2A && (!combined || !c.fnDirect)) { c.fnDirect |= !combined; const int fn = frameNumber(bm.si); bm.fn = fn; c.fnBase = ((int64_t)fn - f % 313344 + 313344 * 4) % 313344; }
                char b[200];
                if (!had3A && bm.si.has3A) {
                    snprintf(b, sizeof b, "system information: network %03d-%02d, location area %d, satellite %d at %.1f E, beam centre %.1f %s %.1f %s",
                             bm.si.mcc, bm.si.mnc, bm.si.lac, bm.si.satId, bm.si.satLonEast, std::fabs(bm.si.beamLat), bm.si.beamLat >= 0 ? "N" : "S",
                             std::fabs(bm.si.beamLonEast), bm.si.beamLonEast >= 0 ? "E" : "W");
                    addEvent(c.arfcn, 0, b);
                }
                if (!had2A && bm.si.has2A) {
                    if (bm.fn >= 0) snprintf(b, sizeof b, "frame number %d, BCCH in timeslot %d, paging config %d", bm.fn, bm.si.bcchStn, bm.si.pchConfig);
                    else snprintf(b, sizeof b, "BCCH in timeslot %d, paging config %d", bm.si.bcchStn, bm.si.pchConfig);
                    addEvent(c.arfcn, 0, b);
                }
                if (had3A && (v2 != bm.si.class2Version || v3 != bm.si.class3Version)) addEvent(c.arfcn, 0, "system information changed");
            }
            return;
        }
        // PCH / AGCH (DC6) in the other frames of the PC6d
        // the timing is known: every slot is decoded and the CRC decides (an empty frame only counts as bad when a burst was clearly there)
        const BurstResult r = demodBurst(c.buf, s, BurstType::Dc6, 4, 0.2f, hintFor(c, fStart), atLoop(c));
        Decoded d;
        if (r.found) { ListDecoding ld(r.uwCorr >= 0.65f ? kListSize : 1); d = decodeDc6(r.soft); }   // frames may be empty: list decoding only with a clear burst
        // BACH: three 2-slot alert bursts (6PSK, 05.004 clause 7) in place of the paging / access block; counted, never read (each
        // carries part of one handset's address). Checked before the repeats are added, so its samples never enter that history
        if (!d.ok) {
            float m = 0;
            for (int j = 0; j < 3; j++) m += bachScore(c.buf, s + j * 2 * kSlotSamples, hintFor(c, fStart), 6) / 3;
            if (m > 0.70f) { tel.alertBursts += 3; return; }
        }
        if (!r.found) return;
        if (!d.ok && r.snrDb > -2) {
            d = combineDc6(c, r.soft);
            c.dc6Hist.push_front(r.soft);
            if (c.dc6Hist.size() > 24) c.dc6Hist.pop_back();
        }
        if (!d.ok) { if (r.uwCorr > 0.6f && r.snrDb > 3) { c.tel.bursts++; c.tel.crcBad++; tel.blocksBad++; } return; }
        c.tel.bursts++;
        c.tel.crcOk++; tel.blocksOk++;
        c.lastGoodSec = now;
        confirmBroadcast(c);
        // a good block's timing feeds the timing loop too (six frames in eight: many more updates than the FCCH and BCCH alone)
        { const double e = std::clamp((double)r.timingSyms * kSps, -4.0, 4.0); c.frameRef += 0.1 * e; c.driftPerFrame += 0.0015 * e; }
        handleCcch(c, d.octets.data(), f);
    }

    // The network repeats its system information blocks in a fixed rotation: a block that failed is added (soft bits) to earlier ones at
    // every lag, and to two earlier ones at a lag and its double; a sum that passes the CRC and parses as system information is taken.
    // Two copies gain 3 dB, three about 4.8 dB.
    static bool agrees(const Bits& e, std::initializer_list<const Soft*> parts) {
        for (const Soft* p : parts) if (agreement(*p, e) < 0.7) return false;
        return true;
    }

    Decoded combineBcch(const Chan& c, const Soft& cur) {
        const size_t n = c.bcchHist.size();
        Soft sum(cur.size());
        auto ok = [](const Decoded& d) { return d.ok && d.octets.size() == 24 && (d.octets[0] >> 4) == 0; };
        for (size_t L = 1; L <= n; L++) {
            const Soft& a = c.bcchHist[L - 1];
            if (a.size() != cur.size()) continue;
            for (size_t i = 0; i < sum.size(); i++) sum[i] = cur[i] + a[i];
            Decoded d = decodeBcch(sum);
            if (ok(d) && agrees(encodeBcch(d.octets.data()), {&cur, &a})) { tel.bcchCombined++; return d; }
            if (2 * L <= n) {
                const Soft& b = c.bcchHist[2 * L - 1];
                if (b.size() != cur.size()) continue;
                for (size_t i = 0; i < sum.size(); i++) sum[i] += b[i];
                d = decodeBcch(sum);
                if (ok(d) && agrees(encodeBcch(d.octets.data()), {&cur, &a, &b})) { tel.bcchCombined++; return d; }
            }
        }
        return Decoded{};
    }

    // The GBCH sends the same visibility list, Dopplers, code phases and orbits in every cycle (at most 64 frames, 32 pairs; only the time
    // changes): a pair that failed is added to earlier ones at every lag up to a cycle, and to two at a lag and its double.
    Decoded combineGbch(const std::deque<Soft>& hist, const Soft& cur) {
        auto dec = [](const Soft& p) { return decodeDc2(Soft(p.begin(), p.begin() + 132), Soft(p.begin() + 132, p.end())); };
        auto enc = [](const Decoded& d) { const auto e = encodeDc2(d.octets.data()); Bits b = e[0]; b.insert(b.end(), e[1].begin(), e[1].end()); return b; };
        auto ok = [](const Decoded& d) { return d.ok && d.octets.size() == 14 && (d.octets[0] >> 7) == 0; };
        const size_t n = hist.size();
        Soft sum(cur.size());
        for (size_t L = 1; L <= std::min<size_t>(n, 32); L++) {
            const Soft& a = hist[L - 1];
            for (size_t i = 0; i < sum.size(); i++) sum[i] = cur[i] + a[i];
            Decoded d = dec(sum);
            if (ok(d) && agrees(enc(d), {&cur, &a})) { tel.gbchCombined++; return d; }
            if (2 * L <= n) {
                const Soft& b = hist[2 * L - 1];
                for (size_t i = 0; i < sum.size(); i++) sum[i] += b[i];
                d = dec(sum);
                if (ok(d) && agrees(enc(d), {&cur, &a, &b})) { tel.gbchCombined++; return d; }
                if (3 * L <= n) {   // four copies (6 dB)
                    const Soft& e = hist[3 * L - 1];
                    for (size_t i = 0; i < sum.size(); i++) sum[i] += e[i];
                    d = dec(sum);
                    if (ok(d) && agrees(enc(d), {&cur, &a, &b, &e})) { tel.gbchCombined++; return d; }
                }
            }
        }
        return Decoded{};
    }

    // The same for the paging / access grant / cell broadcast blocks: a sum must pass the CRC and be a known message or a cell broadcast block.
    Decoded combineDc6(const Chan& c, const Soft& cur) {
        Soft sum(cur.size());
        auto ok = [](const Decoded& d) {
            if (!d.ok || d.octets.size() < 24) return false;
            if (parseCcch(d.octets.data()).valid) return true;
            return ((d.octets[0] >> 5) & 3) == 1 && (d.octets[0] & 0x0F) <= 3;
        };
        for (size_t L = 1; L <= c.dc6Hist.size(); L++) {
            const Soft& a = c.dc6Hist[L - 1];
            if (a.size() != cur.size()) continue;
            for (size_t i = 0; i < sum.size(); i++) sum[i] = cur[i] + a[i];
            const Decoded d = decodeDc6(sum);
            if (ok(d) && agrees(encodeDc6(d.octets.data()), {&cur, &a})) { tel.dc6Combined++; return d; }
        }
        return Decoded{};
    }

    void handleCcch(Chan& c, const uint8_t* o, int64_t f) {
        (void)f;
        const CcchMessage m = parseCcch(o);
        if (!m.valid && o[1] == 0x06 && (o[0] & 3) == 1 && (o[0] >> 2) >= 2 && (o[0] >> 2) <= 23 && !rrMessageName(o[2] & 0x7F)) {
            char k[60]; snprintf(k, sizeof k, "control channel message type 0x%02X", o[2] & 0x7F);
            noteUnknown(c.arfcn, k, "");   // content not kept: it could hold identities
            return;
        }
        if (!m.valid) {
            // the cell broadcast uses its own block format
            CbchPage pg;
            if (cbch.push(o, pg, now)) {
                tel.cbchPages++;
                // a page repeats every few seconds: list each text once (the newest first)
                const auto it = std::find(cbchTexts.begin(), cbchTexts.end(), pg.text);
                if (it != cbchTexts.end()) { cbchTexts.erase(it); cbchTexts.push_front(pg.text); return; }
                cbchTexts.push_front(pg.text);
                while (cbchTexts.size() > 50) cbchTexts.pop_front();
                char b[120];
                snprintf(b, sizeof b, "cell broadcast (message %d, page %d/%d): ", pg.messageId, pg.page, pg.pages);
                addEvent(c.arfcn, 4, b + pg.text);
            }
            return;
        }
        for (const auto& w : m.almanacWords) {
            const int sats = tel.almanac.satellites();
            tel.almanac.push(w.data());
            if (tel.almanac.satellites() > sats && tel.almanac.satellites() % 8 == 1) {
                char b[100];
                snprintf(b, sizeof b, "GPS almanac from the paging channel: %d satellites so far", tel.almanac.satellites());
                addEvent(c.arfcn, 0, b);
            }
        }
        if (m.pagedTerminals > 0 || !m.almanacWords.empty()) { tel.pages++; tel.pagedTerminals += (uint64_t)m.pagedTerminals; addEvent(c.arfcn, 1, m.name + ": " + m.text); return; }
        if ((m.type == 0x3F || m.type == 0x3E) && m.assignArfcn > 0 && m.assignRxTn >= 0 && m.assignRxTn < 24 && dialHz > 0) {
            const int ct = m.assignChanType;
            pendingAssign.push_back({m.assignArfcn, m.assignRxTn, now, ct == 1 || ct == 3 ? 1 : ct >= 4 && ct <= 7 ? 2 : 0});
            while (pendingAssign.size() > 32) pendingAssign.pop_front();
        }
        if (m.type == 0x3F || m.type == 0x3E) { tel.assignments++; addEvent(c.arfcn, 2, m.name + ": " + m.text); return; }
        if (m.type == 0x3A || m.type == 0x3B || m.type == 0x3C || m.type == 0x39) {
            if (m.type == 0x39) tel.positionAccepted++; else tel.rejects++;
            if (m.rejectCause >= 0 && m.type != 0x39) tel.rejectCauses[rejectCauseName(m.rejectCause)]++;
            if (m.regionText) tel.regionTexts++;
            if (m.redirectArfcn > 0) tel.redirects++;
            if (m.posTimerMin >= 0) { tel.rejectPosTimerMin = m.posTimerMin; tel.rejectPosDistKm = m.posDistKm; }
            addEvent(c.arfcn, 3, m.name + ": " + m.text);
            return;
        }
        addEvent(c.arfcn, 0, m.name + (m.text.empty() ? "" : ": " + m.text));
    }

    // every timeslot of the frame: traffic and dedicated signalling bursts
    void trafficFrame(Chan& c, int64_t f, double fStart) {
        int skipUntil = -1;
        // the broadcast carrier's own PC6d (6 slots from the FCCH-relative start) is handled above
        for (int tn = 0; tn < 24; tn++) {
            if (tn <= skipUntil) continue;
            if (c.role == 1 && tn < 6) continue;
            const double s = fStart + tn * kSlotSamples - (double)c.base + c.timOff;
            if (c.role == 1 && tn == kGbchTn && gbchSlot(c, f, s, fStart)) { skipUntil = tn + 1; continue; }
            SlotState& st = c.slots[tn];
            const bool tracked = st.family > 0 && st.strong * std::exp2(-(now - st.strongAt) / 0.5) > 2.5;
            BurstType bestT = BurstType::Count; float best = 0, bestTh = 0;
            for (BurstType t : kScanTypes) {
                if (c.role == 1 && burstFormat(t).slots + tn > 24 + 6) continue;
                const float sc = uwScore(c.buf, s, t, 3);
                const float th = tracked && slotFamily(t) == st.family ? trackedThreshold(t) : scanThreshold(t);
                if (sc >= th && sc - th > best) { best = sc - th; bestT = t; bestTh = th; }
            }
            if (bestT == BurstType::Count) { facchCandidate(c, f, tn, s, fStart); continue; }
            const BurstResult r = demodBurst(c.buf, s, bestT, 3, bestTh, hintFor(c, fStart + tn * kSlotSamples),
                                             c.timUpdates >= 30 && decodedType(bestT));   // blocks that are decoded: at the predicted place
            if (!r.found) { facchCandidate(c, f, tn, s, fStart); continue; }
            // strict: the scan threshold, and an SNR bar where noise passes that threshold often (the long data unique words take 0.72)
            const bool strict = r.snrDb >= (slotFamily(bestT) == 1 ? 0 : 4) && best + bestTh >= scanThreshold(bestT);
            if (!strict && !(tracked && slotFamily(bestT) == st.family)) { facchCandidate(c, f, tn, s, fStart); continue; }
            if (strict) { c.timOff += 0.05 * std::clamp((double)r.timingSyms * kSps, -3.0, 3.0); c.timUpdates++; }
            if (strict && slotFamily(bestT)) {
                st.strong = st.strong * std::exp2(-(now - st.strongAt) / 0.5) + 1; st.strongAt = now; st.family = slotFamily(bestT);
            }
            st.lastStrong = strict;
            // counted as traffic only on a busy slot: noise passes the strict test now and then, alone (a decode with a good CRC counts anywhere)
            const bool wasBusy = st.busy;
            st.busy = st.family > 0 && st.strong * std::exp2(-(now - st.strongAt) / 0.5) > 2.5;
            if (st.busy && !wasBusy) st.busySince = now;
            if (st.busy) c.lastBusySec = now;
            skipUntil = tn + burstFormat(bestT).slots - 1;
            handleTraffic(c, f, tn, bestT, r);
        }
        // calls now: timeslots with traffic in the last 2 s
        int act = 0;
        for (auto& st : c.slots) if (now - st.lastTraffic < 2 && st.hits * std::exp2(-(now - st.hitsAt) / 0.5) > 8) act++;
        c.tel.activeSlots = act;
    }

    // The GPS broadcast channel (04.008 clause 10.1.46, 05.002 clause 9.3): a DC2 pair 8 timeslots after the BCCH, block 0 in a frame with an
    // even number. Its place is known, so a beam that announces it (segment 1A) is demodulated on a low unique word bar; a block counts only
    // when its CRC passes. False when the slot holds no GBCH burst (then it is scanned as traffic).
    bool gbchSlot(Chan& c, int64_t f, double s, double fStart) {
        if (c.beam < 0 || c.provisional) return false;
        ThurayaBeam& bm = beams[(size_t)c.beam];
        const bool known = bm.si.gbchPresent || bm.gps.blocks > 0;
        const float th = known ? 0.4f : scanThreshold(BurstType::Dc2);
        if (uwScore(c.buf, s, BurstType::Dc2, 3) < th) return false;
        const BurstResult r = demodBurst(c.buf, s, BurstType::Dc2, 3, th, hintFor(c, fStart + kGbchTn * kSlotSamples),
                                         atLoop(c) && c.timUpdates >= 30);   // at the predicted place once the slot timing has settled
        if (!r.found) return false;
        SlotState& st = c.slots[kGbchTn];
        // block 0 goes in a frame with an even number. Before segment 2A gives the frame number, both pairings are tried (the CRC decides)
        // and the first good pair sets which of our frames start a pair.
        const int64_t fn = fnOf(c, f);
        const int b0 = fn >= 0 ? (int)((fn - f) & 1) : c.gbchPar;   // the parity of our frame counter that carries block 0
        const bool prev = st.dc2Frame == f - 1;
        const Soft prevSoft = st.dc2;
        const float prevUw = st.dc2Uw, prevTim = st.dc2Tim;
        st.dc2 = r.soft; st.dc2Frame = f; st.dc2Uw = r.uwCorr; st.dc2Tim = r.timingSyms;
        if (!prev || (b0 >= 0 && (int)((f - 1) & 1) != b0)) return true;   // this burst starts a pair (or has no first half)
        st.dc2Frame = -10;
        const int par = (int)((f - 1) & 1);
        Soft pair = prevSoft;
        pair.resize(132);
        pair.insert(pair.end(), r.soft.begin(), r.soft.end());
        pair.resize(264);
        Decoded d;
        {
            ListDecoding ld(std::min(prevUw, r.uwCorr) >= 0.6f ? kListSize : 1);
            d = decodeDc2(prevSoft, r.soft);
        }
        auto& hist = c.gbchHist[par];
        if (!d.ok) d = combineGbch(hist, pair);
        hist.push_front(pair);
        if (hist.size() > 96) hist.pop_back();
        if (b0 < 0) st.dc2Frame = f;   // pairing unknown: this burst may still be the first half of the next pair
        c.tel.bursts++;
        if (!d.ok) { if (b0 >= 0) c.tel.crcBad++; return true; }
        const bool hadTime = bm.gps.hasTime;
        const int seq = bm.gps.sequence;
        if (!gmr1::parseGbch(d.octets.data(), bm.gps)) return true;
        if (c.gbchPar < 0) { c.gbchPar = par; c.gbchHist[par ^ 1].clear(); }
        c.tel.crcOk++; tel.blocksOk++; tel.gbchBlocks++;
        bm.lastSec = now;
        {   // both bursts' timing trains the slot timing offset, as clear traffic bursts do (a broadcast-only carrier has no others)
            const double e = std::clamp((double)(prevTim + r.timingSyms) * 0.5 * kSps, -3.0, 3.0);
            c.timOff += 0.05 * e; c.timUpdates++;
        }
        if ((!hadTime && bm.gps.hasTime) || (seq >= 0 && seq != bm.gps.sequence)) {
            char b[160];
            if (bm.gps.hasTime) snprintf(b, sizeof b, "GPS broadcast: GPS time %s, data set %d", gmr1::gpsWeekTime(bm.gps.towSec).c_str(), bm.gps.sequence);
            else snprintf(b, sizeof b, "GPS broadcast: new data set %d", bm.gps.sequence);
            addEvent(c.arfcn, 0, b);
        }
        return true;
    }

    // A FACCH3 block that did not pass as traffic (a call's first frames, before its timeslot is tracked): kept by B = FN mod 4 and decoded
    // when four are in. Only a block that passes the CRC and parses says anything; nothing is counted otherwise, so noise costs one decode.
    void facchCandidate(Chan& c, int64_t f, int tn, double s, double fStart) {
        const int64_t fn = fnOf(c, f);
        if (fn < 0 || (c.role == 1 && tn < 6)) return;
        const float s0 = uwScore(c.buf, s, BurstType::Nt3Facch0, 3), s1 = uwScore(c.buf, s, BurstType::Nt3Facch1, 3);
        const BurstType t = s0 >= s1 ? BurstType::Nt3Facch0 : BurstType::Nt3Facch1;
        if (std::max(s0, s1) < 0.70f) return;
        const BurstResult r = demodBurst(c.buf, s, t, 3, 0.70f, hintFor(c, fStart + tn * kSlotSamples));
        if (!r.found) return;
        SlotState& st = c.slots[tn];
        const int B = (int)(fn % 4);
        st.grp[B] = nt3FacchStrip(r.soft); st.grpFrame[B] = f; st.grpStrong[B] = false;
        if (B != 3) return;
        for (int i = 0; i < 4; i++) if (st.grpFrame[i] != f - 3 + i) return;
        const Soft* p[4] = {&st.grp[0], &st.grp[1], &st.grp[2], &st.grp[3]};
        const Decoded d = decodeFacch3(p);
        if (!d.ok || !namedDcch(describeDcch(d.octets, 76))) return;
        clearSignalling(c, "FACCH3", d.octets, 76);
        // the slot carries a call: track it from here
        st.strong = st.strong * std::exp2(-(now - st.strongAt) / 0.5) + 2; st.strongAt = now; st.family = 1; st.kind = 3;
        st.lastTraffic = now; c.lastActiveSec = now; c.lastBusySec = now;
    }

    void handleTraffic(Chan& c, int64_t f, int tn, BurstType t, const BurstResult& r) {
        SlotState& st = c.slots[tn];
        ListDecoding ld(st.busy ? kListSize : 1);   // a busy slot certainly carries bursts: list decoding
        st.lastTraffic = now;
        st.hits = st.hits * std::exp2(-(now - st.hitsAt) / 0.5) + 1;
        st.hitsAt = now;
        c.lastActiveSec = now;
        c.tel.burstSnrDb = r.snrDb;
        switch (t) {
        case BurstType::Nt3Speech:
            if (st.busy) { c.tel.voiceBursts++; tel.voiceBursts++; st.kind = 1; }
            return;
        case BurstType::Nt6Data: if (st.busy) { c.tel.data6++; tel.dataBursts++; st.kind = 2; } return;
        case BurstType::Nt9Data: if (st.busy) { c.tel.data9++; tel.dataBursts++; st.kind = 2; } return;
        case BurstType::Nt3Facch0: case BurstType::Nt3Facch1: {
            const int64_t fn = fnOf(c, f);
            if (fn >= 0) {
                // B = FN mod 4 orders the four blocks of a FACCH3 message (05.003 clause 4.5)
                const int B = (int)(fn % 4);
                st.grp[B] = nt3FacchStrip(r.soft); st.grpFrame[B] = f; st.grpStrong[B] = st.lastStrong;
                st.kind = 3;
                if (B != 3) return;
                for (int i = 0; i < 4; i++) if (st.grpFrame[i] != f - 3 + i) return;   // a block is missing: nothing to say
                const Soft* p[4] = {&st.grp[0], &st.grp[1], &st.grp[2], &st.grp[3]};
                const Decoded d = decodeFacch3(p);
                if (d.ok) clearSignalling(c, "FACCH3", d.octets, 76);
                else if (st.busy && st.grpStrong[0] && st.grpStrong[1] && st.grpStrong[2] && st.grpStrong[3]) { c.tel.facchCiphered++; tel.cipheredBlocks++; }   // weak blocks may just be noisy
                return;
            }
            const int ty = t == BurstType::Nt3Facch0 ? 0 : 1;
            if (ty != st.facchType || f != st.lastFrame + 1) st.facch.clear();
            st.facchType = ty; st.lastFrame = f;
            st.facch.push_back(nt3FacchStrip(r.soft));
            if (st.facch.size() < 4) return;
            // B = FN mod 4 orders the blocks; without the frame number every rotation is tried (the CRC decides)
            bool ok = false;
            for (int rot = 0; rot < 4 && !ok; rot++) {
                const Soft* p[4];
                for (int B = 0; B < 4; B++) p[B] = &st.facch[(size_t)((B + rot) % 4)];
                const Decoded d = decodeFacch3(p);
                if (d.ok) { ok = true; clearSignalling(c, "FACCH3", d.octets, 76); }
            }
            if (!ok && st.busy) { c.tel.facchCiphered++; tel.cipheredBlocks++; }
            st.facch.clear();
            st.kind = 3;
            return;
        }
        case BurstType::Nt6Facch: case BurstType::Nt9Facch: {
            const int N = t == BurstType::Nt6Facch ? 6 : 9;
            const Soft x = ntnStrip(r.soft, N);
            const Decoded d = N == 6 ? decodeFacch6(x) : decodeFacch9(x);
            if (d.ok) clearSignalling(c, N == 6 ? "FACCH6" : "FACCH9", d.octets, N == 6 ? 188 : 300);
            else if (st.busy && st.lastStrong) { c.tel.facchCiphered++; tel.cipheredBlocks++; }
            st.kind = 3;
            return;
        }
        case BurstType::Sdcch0: case BurstType::Sdcch1: case BurstType::Sdcch2: case BurstType::Sdcch3: {
            const int sub = (int)t - (int)BurstType::Sdcch0;
            c.tel.sdcch++;
            if (st.sdFrame[sub] == f - 1) {
                Decoded d = decodeSdcch(st.sd[sub], r.soft);
                if (!d.ok) d = decodeSdcch(r.soft, st.sd[sub]);
                if (d.ok) clearSignalling(c, "SDCCH", d.octets, 84);
                else { c.tel.facchCiphered++; tel.cipheredBlocks++; }
                st.sdFrame[sub] = -10;
            } else { st.sd[sub] = r.soft; st.sdFrame[sub] = f; }
            st.kind = 3;
            return;
        }
        case BurstType::Dc2: {
            if (st.dc2Frame == f - 1) {
                Decoded d = decodeDc2(st.dc2, r.soft);
                if (!d.ok) d = decodeDc2(r.soft, st.dc2);
                // off the broadcast carrier a DC2 pair is a TACCH block (terminal-to-terminal call control, 05.003 clause 6.12): LAPSat
                // like the other dedicated channels; one that passed its CRC was sent in the clear
                if (d.ok && namedDcch(describeDcch(d.octets, 108))) clearSignalling(c, "TACCH", d.octets, 108);
                else if (d.ok) { c.tel.crcOk++; tel.blocksOk++; }
                st.dc2Frame = -10;
            } else { st.dc2 = r.soft; st.dc2Frame = f; }
            return;
        }
        case BurstType::Dc6: {
            ListDecoding ld(r.uwCorr >= 0.65f ? kListSize : 1);
            const Decoded d = decodeDc6(r.soft);
            c.tel.bursts++;
            if (d.ok) { c.tel.crcOk++; tel.blocksOk++; handleCcch(c, d.octets.data(), f); c.tel.role = c.tel.role ? c.tel.role : 3; }
            else { c.tel.crcBad++; }
            return;
        }
        default: return;
        }
    }

    void clearSignalling(Chan& c, const char* ch, const std::vector<uint8_t>& o, int bits) {
        c.tel.facchClear++; tel.clearSignalling++; tel.blocksOk++; c.lastBusySec = now;
        const std::string s = describeDcch(o, bits);
        c.tel.lastText = s;
        addEvent(c.arfcn, 5, std::string(ch) + " in the clear: " + s);
    }

    void checkAssignments() {
        while (!pendingAssign.empty()) {
            const PendingAssign a = pendingAssign.front();
            if (now - a.t < 1.5) break;             // give the call a moment to start
            pendingAssign.pop_front();
            if (now - a.t > 8) continue;
            // first near the number (a frequency error of up to three channels), then anywhere in the capture (a dial frequency entered wrongly):
            // the one carrier with that timeslot busy with the assigned kind of channel, or if several are, the one whose timeslot started just after the assignment
            int found = 0, shift = 0;
            for (int wide = 0; wide < 2 && found == 0; wide++) {
                int nStart = 0, sStart = 0;
                for (auto& c : chans) {
                    if (!c->locked || c->role == 1 || c->arfcn <= 0) continue;
                    const int s = c->arfcn - a.arfcn;
                    if ((std::abs(s) > 3) != (wide == 1)) continue;
                    const SlotState& st = c->slots[a.tn];
                    if (!st.busy || st.strongAt <= a.t - 3 || (a.family && st.family != a.family)) continue;   // a voice channel on a voice slot
                    found++; shift = s;
                    if (st.busySince > a.t - 0.3 && st.busySince < a.t + 5) { nStart++; sStart = s; }
                }
                if (found > 1 && nStart == 1) { found = 1; shift = sStart; }
            }
            if (found != 1) continue;               // nothing there, or more than one carrier could be it
            const int v = ++shiftVotes[shift];
            int other = 0;
            for (auto& [k, n] : shiftVotes) if (k != shift) other = std::max(other, n);
            if (shift != chanShift && v >= 3 && v >= 3 * other) {
                chanShift = shift;
                char b[200];
                snprintf(b, sizeof b, "carrier numbers corrected by %+d from the assignments: the receiver is %.1f kHz off (set its LO correction to "
                         "take this out)", -shift, (tel.cfoHz + shift * kChanSpacing) / 1e3);
                addEvent(0, 0, b);
            }
        }
    }

    int netArfcn(int a) const { return a > 0 ? a - chanShift : a; }

    // a broadcast carrier well over the noise whose blocks never pass, and nothing else passing either: the spectrum is mirrored. Start again on
    // the mirror image (once back too, if that fails as well)
    void checkInversion() {
        if (tel.blocksOk > 0 || invertFlips >= 2) return;
        bool bad = mirrorProven;
        for (auto& c : chans) if (c->locked && c->role == 1 && (c->bcchStrong >= 12 || c->bcchFound >= 60)) bad = true;
        if (!bad) return;
        const bool proven = mirrorProven;
        mirrorProven = false;
        invert = !invert; invertFlips++;
        chans.clear(); beams.clear();
        psdN = 0; std::fill(psd.begin(), psd.end(), 0.0);
        gridKnown = false; gridShift = 0; gridCand = 1e9;
        noLockUntil.clear(); pendingAssign.clear(); shiftVotes.clear(); chanShift = 0;
        { ThurayaTelemetry z; tel = z; }   // nothing was decoded: the counts so far were noise
        addEvent(0, 0, proven ? (invert ? "the broadcast carrier decodes from its mirror image: the spectrum is inverted (I and Q swapped), decoding the mirror"
                                        : "the broadcast carrier decodes as received after all: back to the spectrum as received")
                              : invert ? "a clear broadcast carrier but no block passes: the spectrum looks inverted (I and Q swapped), decoding its mirror image"
                                       : "the mirror image does not decode either: back to the spectrum as received");
    }

    void publish() {
        checkAssignments();
        checkInversion();
        ThurayaTelemetry& t = tel;
        t.timeSec = now; t.inputRate = fs; t.dialMhz = dialHz / 1e6;
        t.dataValid = now - lastBcchOk < 5;
        t.snrDb = 0;
        for (auto& c : chans)   // Es/N0 of the broadcast carrier: every burst's error vector averaged, its decision bias at low SNR taken out
            if (c->locked && c->role == 1 && !c->provisional && c->snrAvgN > 0) { t.snrDb = esN0FromEvmDb(c->snrAvgDb); break; }
        for (auto& c : chans)   // the receiver's error as it is now (a radio warming up drifts; the carriers' loops follow it)
            if (c->locked && c->role == 1 && !c->provisional) { t.cfoHz = c->cfoHz + gridShift; if (dialHz > 0) t.ppm = t.cfoHz / dialHz * 1e6; break; }
        int st = chans.empty() ? 0 : 1;
        int calls = 0;
        t.carriers.clear();
        for (auto& c : chans) {
            if (c->locked && c->role == 1) st = std::max(st, 2);
            ThurayaCarrier tc = c->tel;
            tc.arfcn = netArfcn(c->arfcn);
            tc.offsetHz = c->offHz;
            tc.freqMhz = ((dialHz > 0 ? dialHz : 0) + c->offHz - sigOff) / 1e6;
            tc.snrDb = c->snrDb;
            tc.locked = c->locked;
            tc.role = c->tel.role ? c->tel.role : (c->role == 1 ? 1 : 0);
            tc.cfoHz = c->cfoHz + gridShift + chanShift * kChanSpacing;
            tc.lastSeenSec = c->lastActiveSec;
            calls += tc.activeSlots;
            t.carriers.push_back(tc);
        }
        for (auto& b : beams) if (b.si.has1A || b.si.has3A) st = 3;
        // the GBCH orbit polynomials against the almanac from the paging channel, satellite by satellite
        t.gpsChecks.clear();
        for (auto& b : beams) {
            if (!b.gps.hasTime) continue;
            for (const auto& gs : b.gps.sats) {
                if (gs.prn < 1 || gs.prn > 32) continue;
                double dk;
                if (!gpsCrossCheck(gs, tel.almanac.sats[gs.prn - 1], b.gps.fitTowSec, dk)) continue;
                bool dup = false;
                for (auto& e : t.gpsChecks) if (e.prn == gs.prn) dup = true;
                if (dup) continue;
                ThurayaGpsCheck e; e.prn = gs.prn; e.diffKm = dk; e.fitTowSec = b.gps.fitTowSec; e.arfcn = b.arfcn;
                t.gpsChecks.push_back(e);
                if (dk > 100 && !gpsWarned[gs.prn]) {
                    gpsWarned[gs.prn] = true;
                    char w[200];
                    snprintf(w, sizeof w, "GPS check: satellite %d is %.0f km from where the almanac puts it (the broadcast orbit and the almanac disagree)", gs.prn, dk);
                    addEvent(b.arfcn, 0, w);
                }
            }
        }
        // each satellite's broadcast position and frequency over time
        for (auto& b : beams) {
            if (!b.si.has3A) continue;
            ThurayaSatTrack* tr = nullptr;
            for (auto& e : t.satTracks) if (e.satId == b.si.satId) tr = &e;
            if (!tr) { t.satTracks.emplace_back(); tr = &t.satTracks.back(); tr->satId = b.si.satId; tr->firstSec = now; }
            tr->lastSec = now;
            tr->latMin = std::min(tr->latMin, b.si.satLat); tr->latMax = std::max(tr->latMax, b.si.satLat);
            tr->lonMin = std::min(tr->lonMin, b.si.satLonEast); tr->lonMax = std::max(tr->lonMax, b.si.satLonEast);
            tr->radMin = std::min(tr->radMin, b.si.satRadiusKm); tr->radMax = std::max(tr->radMax, b.si.satRadiusKm);
            if (tr->latMax - tr->latMin > 0.15 && !tr->movedNoted) {
                tr->movedNoted = true;
                char w[200];
                snprintf(w, sizeof w, "satellite %d's broadcast position moves: %.1f to %.1f N so far (an inclined orbit; Thuraya-4 stays at 0)", tr->satId,
                         tr->latMin, tr->latMax);
                addEvent(b.arfcn, 0, w);
            }
            if (!tr->cfo.empty() && now - tr->cfo.back().first < 30) continue;
            for (auto& c : chans)
                if (c->arfcn == b.arfcn && c->locked && c->role == 1 && !c->provisional) {
                    tr->cfo.push_back({now, (float)(c->cfoHz + gridShift + chanShift * kChanSpacing)});
                    if (tr->cfo.size() > 2880) tr->cfo.erase(tr->cfo.begin());
                    break;
                }
        }
        noteActivity(calls);
        t.state = st;
        t.activeCalls = calls;
        double lvl = 0; int nl = 0;
        for (auto& c : chans) { lvl += std::pow(10.0, c->powerDb / 10); nl++; }
        t.levelDb = nl ? (float)(10 * std::log10(lvl / nl + 1e-30)) : -200.f;
        std::lock_guard<std::mutex> lk(telMu);
        pub = t;
        pub.beams = beams;
        for (auto& b : pub.beams) b.arfcn = netArfcn(b.arfcn);
        pub.events.assign(events.begin(), events.end());
        for (auto& e : pub.events) e.arfcn = netArfcn(e.arfcn);
        if (chanShift && dialHz > 0) { pub.cfoHz = tel.cfoHz + chanShift * kChanSpacing; pub.ppm = pub.cfoHz / dialHz * 1e6; }
        pub.cbchTexts.assign(cbchTexts.begin(), cbchTexts.end());
        pub.symbols.assign(lastSyms.begin(), lastSyms.begin() + (long)std::min(lastSyms.size(), kThurayaSymbolPts));
        pub.spectrum = spectrumDb;
        pub.spectrumStartMhz = spectrumStart / 1e6;
        pub.seq = ++seq;
    }
};

ThurayaReceiver::ThurayaReceiver() : p_(std::make_unique<Impl>()) {}
ThurayaReceiver::~ThurayaReceiver() = default;
void ThurayaReceiver::configure(double r) { std::lock_guard<std::mutex> lk(p_->procMu); p_->configure(r); }
void ThurayaReceiver::setSignalOffset(double hz) { std::lock_guard<std::mutex> lk(p_->procMu); if (hz != p_->sigOff) { p_->sigOff = hz; p_->chans.clear(); p_->gridKnown = false; } }
void ThurayaReceiver::setDialFreqHz(double hz) { std::lock_guard<std::mutex> lk(p_->procMu); if (hz != p_->dialHz) { p_->dialHz = hz; p_->dialChanged(); } }
void ThurayaReceiver::setWallClock(bool on) { std::lock_guard<std::mutex> lk(p_->procMu); p_->wallClock = on; }
void ThurayaReceiver::setMaxCarriers(int n) { std::lock_guard<std::mutex> lk(p_->procMu); p_->maxCarriers = std::clamp(n, 1, 128); }
bool ThurayaReceiver::ready() const { return p_->isReady; }
void ThurayaReceiver::reset() { std::lock_guard<std::mutex> lk(p_->procMu); if (p_->isReady) p_->resetState(); }
void ThurayaReceiver::feed(const cf32* x, size_t n) { std::lock_guard<std::mutex> lk(p_->procMu); p_->feed(x, n); }
bool ThurayaReceiver::telemetry(ThurayaTelemetry& out, uint64_t lastSeq) {
    std::lock_guard<std::mutex> lk(p_->telMu);
    if (p_->pub.seq == lastSeq) return false;
    out = p_->pub;
    return true;
}
void ThurayaReceiver::clearResults() { std::lock_guard<std::mutex> lk(p_->procMu); p_->clearResults(); }
std::string ThurayaReceiver::saveResults() const {
    std::lock_guard<std::mutex> lk(p_->procMu);
    const auto& t = p_->tel;
    std::vector<ThurayaEvent> ev(p_->events.begin(), p_->events.end());
    for (auto& e : ev) e.arfcn = p_->netArfcn(e.arfcn);
    std::vector<std::string> cb(p_->cbchTexts.begin(), p_->cbchTexts.end());
    return results::pack(ev, cb, t.blocksOk, t.blocksBad, t.bcchBlocks, t.pages, t.pagedTerminals, t.assignments, t.rejects, t.cbchPages,
                         t.clearSignalling, t.cipheredBlocks);
}
bool ThurayaReceiver::loadResults(const std::string& blob) {
    std::vector<ThurayaEvent> ev; std::vector<std::string> cb;
    uint64_t c[10] = {};
    if (!results::unpack(blob, ev, cb, c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], c[9])) return false;
    std::lock_guard<std::mutex> lk(p_->procMu);
    auto& t = p_->tel;
    p_->events.assign(ev.begin(), ev.end());
    while (p_->events.size() > kThurayaEventsMax) p_->events.pop_back();
    p_->cbchTexts.assign(cb.begin(), cb.end());
    t.blocksOk = c[0]; t.blocksBad = c[1]; t.bcchBlocks = c[2]; t.pages = c[3]; t.pagedTerminals = c[4]; t.assignments = c[5]; t.rejects = c[6];
    t.cbchPages = c[7]; t.clearSignalling = c[8]; t.cipheredBlocks = c[9];
    p_->publish();
    return true;
}
void ThurayaReceiver::setLogCallback(std::function<void(const std::string&)> cb) { std::lock_guard<std::mutex> lk(p_->procMu); p_->log = std::move(cb); }

ModeTuning thurayaTuning() {
    ModeTuning t;
    t.stdMode = 913; t.id = "thuraya"; t.name = "Thuraya";
    t.minMhz = 1525; t.maxMhz = 1559; t.defMhz = 1540;
    t.sampleRate = 4000000;
    t.basebandHz = 0;
    t.bandwidthMhz = 4;
    t.minSampleRate = 250000;
    t.tuneOffsetHz = 0;
    return t;
}

} // namespace dect2
