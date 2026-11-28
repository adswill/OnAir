// CMMB (GY/T 220.1-2006): the receiver (see cmmb_rx.h).
//
// The samples of the radio in, the transport stream packets out:
//
//   the samples -> the front end (10 MHz, the carrier offset gone, the timing kept) -> the carriers
//   of the slot -> the chain (cmmb_chain.h) -> the packets
//
// The configuration of the signal (the constellation, the LDPC rate and the Reed-Solomon code) is
// not detected: the system information of 4.4 is out of scope, so the receiver runs in the
// configuration it was built for (QPSK, rate 1/2, RS(240,224), the scrambler option 0) and says
// so in the telemetry.
#include "dect2/cmmb/cmmb_rx.h"

#include "dect2/cmmb/cmmb_chain.h"
#include "dect2/cmmb/cmmb_defs.h"
#include "dect2/cmmb/cmmb_ofdm.h"
#include "cmmb_slotinfo.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace dect2::cmmb {

namespace {

// The carrier offset from the continuous pilots (5.5.1): they carry the same value in every symbol
// of the slot, so the phase rotation between two symbols is the rotation of the carrier plus the
// offset. The front end takes the offset out, so this is what is left of it.
double slotCarrierOffset(const cf32* carriers) {
    const Geometry& g = geometry();
    const std::vector<int>& pos = continuousPilotPositions();
    double acc = 0;
    int n = 0;
    for (size_t k = 0; k < pos.size(); k++) {
        const int i = pos[k];
        const cf32 a = carriers[(size_t)i];
        const cf32 b = carriers[(size_t)g.validCarriers + i];
        if (std::abs(a) < 1e-6f) continue;
        // the phase of the carrier of this pilot over the step between two symbols
        const double f = (double)carrierBin(i) * kCarrierSpacing;
        const double step = 2.0 * 3.14159265358979323846 * f * (double)g.ofdmStep / kSampleRate8M;
        double d = std::arg(b / a) - step;
        while (d > 3.14159265358979323846) d -= 2.0 * 3.14159265358979323846;
        while (d < -3.14159265358979323846) d += 2.0 * 3.14159265358979323846;
        acc += d;
        n++;
    }
    if (!n) return 0;
    return acc / (double)n * kSampleRate8M / (2.0 * 3.14159265358979323846 * (double)g.ofdmStep);
}

// The data carriers of a symbol: neither a continuous nor a scattered pilot (5.5.3).
bool isDataCarrier(int symbol, int index) {
    static const std::vector<char> continuous = [] {
        std::vector<char> v((size_t)geometry().validCarriers, 0);
        for (int p : continuousPilotPositions()) v[(size_t)p] = 1;
        return v;
    }();
    if (index < 0 || index >= geometry().validCarriers) return false;
    if (continuous[(size_t)index]) return false;
    return !isScatteredPilot(symbol, index);
}

// Modulation error ratio / C/N of the equalised data carriers (decision error vs unit-power
// constellation of 5.4). The front end already divides data by the channel; pilots are left
// unequalised, so their spread is channel variation across the band — not noise (see cmmb_chain).
// Do not re-scale with slotGain. Every 16th data carrier is enough.
double slotMer(const cf32* carriers, Modulation mod) {
    const Geometry& g = geometry();
    const QamPoint* pts = constellation(mod);
    const int npts = constellationSize(mod);
    if (!pts || npts < 1) return 0;
    double acc = 0;
    int n = 0;
    int p = 0;
    for (int s = 0; s < g.symbols && p < g.payloadCarriers; s++) {
        const cf32* c = carriers + (size_t)s * (size_t)g.validCarriers;
        for (int i = 0; i < g.validCarriers && p < g.payloadCarriers; i++) {
            const bool data = isDataCarrier(s, i);
            if (data && (p & 15) == 0) {
                const cf32 v = c[i];
                float best = 1e30f;
                for (int k = 0; k < npts; k++) {
                    const float dr = v.real() - pts[k].re, di = v.imag() - pts[k].im;
                    const float d = dr * dr + di * di;
                    if (d < best) best = d;
                }
                acc += best;
                n++;
            }
            if (data) p++;
        }
    }
    if (!n) return 0;
    return 10.0 * std::log10(1.0 / std::max(acc / (double)n, 1e-12));
}


// Equalised data carriers for the constellation display: already unit-power from the front end.
void fillCells(const cf32* carriers, std::vector<cf32>& cells) {
    cells.clear();
    const Geometry& g = geometry();
    constexpr size_t kMax = 2048;
    const int stride = std::max(1, g.payloadCarriers / (int)kMax);
    cells.reserve(kMax);
    int p = 0;
    for (int s = 0; s < g.symbols && cells.size() < kMax && p < g.payloadCarriers; s++) {
        const cf32* c = carriers + (size_t)s * (size_t)g.validCarriers;
        for (int i = 0; i < g.validCarriers && p < g.payloadCarriers && cells.size() < kMax; i++) {
            if (!isDataCarrier(s, i)) continue;
            if ((p % stride) == 0) cells.push_back(c[i]);
            p++;
        }
    }
}

// The net bit rate of the configuration (Annex E): the payload of one slot times the slots of a frame.
double netMbps(const TxConfig& cfg) {
    for (const Payload& p : payloadTable())
        if (p.mod == cfg.mod && p.rate == cfg.rate && p.rs == cfg.rs)
            return p.kbpsPerSlot * (double)geometry().frameSlots / 1000.0;
    return 0;
}

// The name of a configuration, for the log and the telemetry.
const char* cmmbConfigName(const TxConfig& cfg) {
    static thread_local char buf[64];
    const char* mod = cfg.mod == Modulation::Bpsk ? "BPSK" : cfg.mod == Modulation::Qpsk ? "QPSK" : "16QAM";
    const char* rate = cfg.rate == LdpcRate::Half ? "1/2" : "3/4";
    const int info = rsInfoBytes(cfg.rs);
    snprintf(buf, sizeof buf, "%s %s RS(240,%d) scrambler %d", mod, rate, info, cfg.scramblerOption);
    return buf;
}

} // namespace

// The state of the receiver: the front end, the chain, the callbacks and the telemetry.
struct ReceiverState {
    FrontEnd front;
    TxConfig cfg;                       // the configuration the chain runs in
    std::shared_ptr<Chain> chain;
    int chainThreads = -1;              // the number of worker threads the chain was built with
    std::atomic<int> decThreads{std::max(1, std::min(4, (int)std::thread::hardware_concurrency() / 2))};

    double inRate = 0;
    double bwMhz = 8;
    bool rateOk = false;

    std::mutex mu;
    std::function<void(const uint8_t*, size_t, double)> pktCb;
    std::function<void(const std::string&)> logCb;

    // the front end output
    std::vector<cf32> symbols;
    std::vector<uint8_t> pilotBits;
    size_t symPos = 0;
    // the samples waiting to be handed over to the front end
    std::vector<cf32> inBuf;

    // the telemetry
    Telemetry tel;
    uint64_t seq = 0;
    int slotNumber = -1;
    bool locked = false;
    double cfoHz = 0, snrDb = 0, merDb = 0;
    uint64_t slots = 0;

    void rebuildChain();
    void report(const Chain::Stats& st);
    void log(const std::string& s) { if (logCb) logCb(s); }
};

void ReceiverState::rebuildChain() {
    const int n = std::max(0, std::min(16, decThreads.load()));
    chain = std::make_shared<Chain>(cfg, n);
    chainThreads = n;
}

void ReceiverState::report(const Chain::Stats& st) {
    tel.seq = ++seq;
    tel.state = locked ? (st.packets > 0 ? 2 : 1) : 0;
    tel.cfoHz = cfoHz;
    tel.snrDb = snrDb;
    tel.dataValid = st.packets > 0;
    tel.blocksOk = st.codewordsOk;
    tel.blocksBad = st.codewordsBad;
    tel.blocksDropped = st.codewordsDropped;
    tel.locked = locked;
    tel.slotNumber = slotNumber;
    tel.modulation = (int)cfg.mod;
    tel.rate = (int)cfg.rate;
    tel.rsCode = (int)cfg.rs;
    tel.merDb = merDb;
    tel.ldpcIterations = st.iterations;
    tel.packets = st.packets;
    tel.rsErrors = st.rsBlocksBad;
    tel.netMbps = netMbps(cfg);
    tel.scramblerOption = cfg.scramblerOption;
}

// The receiver.
CmmbReceiver::CmmbReceiver() : state_(std::make_shared<ReceiverState>()) {}

CmmbReceiver::~CmmbReceiver() = default;

void CmmbReceiver::configure(double inputRateHz, double bwMhz) {
    ReceiverState& s = *state_;
    std::lock_guard<std::mutex> lk(s.mu);
    s.inRate = inputRateHz;
    s.bwMhz = bwMhz;
    // the 8 MHz channel is sampled at 10 MHz; below 8 Msps the front end cannot work
    s.rateOk = inputRateHz >= 8e6;
    s.front.configure(inputRateHz);
    s.rebuildChain();
    s.locked = false;
    s.slotNumber = -1;
    s.cfoHz = 0;
    s.snrDb = 0;
    s.merDb = 0;
    s.slots = 0;
    s.symbols.clear();
    s.symPos = 0;
    if (s.rateOk) {
        char b[160];
        snprintf(b, sizeof b, "CMMB: %.0f Msps, %d decoder threads, %s", inputRateHz / 1e6, s.chainThreads,
                 cmmbConfigName(s.cfg));
        s.log(b);
    } else {
        char b[160];
        snprintf(b, sizeof b, "CMMB: %.2f Msps is too low, the 8 MHz channel needs 8 Msps", inputRateHz / 1e6);
        s.log(b);
    }
}

bool CmmbReceiver::ready() const {
    std::lock_guard<std::mutex> lk(state_->mu);
    return state_->rateOk;
}

void CmmbReceiver::setConfig(const TxConfig& cfg) {
    ReceiverState& s = *state_;
    std::lock_guard<std::mutex> lk(s.mu);
    s.cfg = cfg;
    // the front end divides out the scrambler of 5.6, so it needs the option of the configuration
    s.front.setScramblerOption(cfg.scramblerOption);
    s.rebuildChain();
    s.locked = false;
    s.slotNumber = -1;
    s.snrDb = 0;
    s.merDb = 0;
}

const TxConfig& CmmbReceiver::config() const {
    return state_->cfg;
}

void CmmbReceiver::reset() {
    ReceiverState& s = *state_;
    std::lock_guard<std::mutex> lk(s.mu);
    s.front.reset();
    s.rebuildChain();
    s.locked = false;
    s.slotNumber = -1;
    s.cfoHz = 0;
    s.snrDb = 0;
    s.merDb = 0;
    s.slots = 0;
    s.symbols.clear();
    s.symPos = 0;
}

void CmmbReceiver::feed(const cf32* x, size_t n) {
    ReceiverState& s = *state_;
    std::shared_ptr<Chain> chain;
    std::function<void(const uint8_t*, size_t, double)> pktCb;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.rateOk || !s.chain) return;
        chain = s.chain;
        pktCb = s.pktCb;
        // the number of worker threads may have changed since the chain was built
        if (s.chainThreads != std::max(0, std::min(16, s.decThreads.load()))) {
            s.rebuildChain();
            chain = s.chain;
        }

        const Geometry& g = geometry();
        const size_t slotCarriers = (size_t)g.symbols * (size_t)g.validCarriers;
        // The beacon search of the front end looks for the sync in the samples it holds and wants
        // the window of a whole slot, so the samples are kept here and handed over a slot at a time.
        s.inBuf.insert(s.inBuf.end(), x, x + n);
        const size_t slotLen = (size_t)g.slotSamples;
        while (s.inBuf.size() >= slotLen) {
            s.symbols.clear();
            s.symPos = 0;
            s.pilotBits.clear();
            s.front.process(s.inBuf.data(), slotLen, s.symbols, s.pilotBits);
            s.inBuf.erase(s.inBuf.begin(), s.inBuf.begin() + (long)slotLen);
            while (s.symbols.size() - s.symPos >= slotCarriers) {
                const cf32* carriers = &s.symbols[s.symPos];
                // the telemetry of the slot: the indication information and the signal quality
                TxInfo info;
                if (slotTxInfo(carriers, info)) s.slotNumber = info.slotNumber;
                s.cfoHz = slotCarrierOffset(carriers);
                // C/N and MER from equalised data (same decision error). Pilot slotNoiseVariance is
                // channel spread across the band — the chain refuses it for soft bits for that reason.
                s.merDb = slotMer(carriers, s.cfg.mod);
                if (s.slots < 3) {   // DIAG-TEMP
                    for (int sy : {0, 1, 2, 10, 26, 52}) {   // DIAG-TEMP
                        double mg = 0, er = 0, er1 = 0, er2 = 0; int n = 0, n1 = 0, n2 = 0;   // DIAG-TEMP
                        const cf32* c = carriers + (size_t)sy * (size_t)geometry().validCarriers;   // DIAG-TEMP
                        for (int i = 0; i < geometry().validCarriers; i++) {   // DIAG-TEMP
                            if (!isDataCarrier(sy, i)) continue;   // DIAG-TEMP
                            const double a = std::abs(c[i]);   // DIAG-TEMP
                            const double e = std::hypot(std::fabs(c[i].real()) - 0.70710678, std::fabs(c[i].imag()) - 0.70710678);   // DIAG-TEMP
                            mg += a; er += e; n++;   // DIAG-TEMP
                            if (i < geometry().validCarriers / 2) { er1 += e; n1++; } else { er2 += e; n2++; }   // DIAG-TEMP
                        }   // DIAG-TEMP
                        fprintf(stderr, "DIAG-TEMP slot %d sym %d n %d |v| %.3f err %.3f lo %.3f hi %.3f\n", (int)s.slots, sy, n, n ? mg / n : 0, n ? er / n : 0, n1 ? er1 / n1 : 0, n2 ? er2 / n2 : 0);   // DIAG-TEMP
                    }   // DIAG-TEMP
                }   // DIAG-TEMP
                s.snrDb = s.merDb;
                fillCells(carriers, s.tel.cells);
                s.slots++;
                chain->pushSlot(carriers, slotCarriers);
                s.symPos += slotCarriers;
                if (s.symPos == s.symbols.size()) {
                    s.symbols.clear();
                    s.symPos = 0;
                }
                const Chain::Stats st = chain->stats();
                // the lock is the decoding, not the beacon: a slot of noise is not a signal
                if (st.codewordsOk > 0 && !s.locked) {
                    char b[128];
                    snprintf(b, sizeof b, "CMMB: locked, slot %d", s.slotNumber);
                    s.log(b);
                    s.locked = true;
                }
                s.report(st);
            }
        }
    }
    if (chain)
        chain->poll([&](const uint8_t* p, size_t c, double secs) {
            if (pktCb) pktCb(p, c, secs);
        });
}

bool CmmbReceiver::telemetry(Telemetry& out, uint64_t lastSeq) {
    ReceiverState& s = *state_;
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.seq <= lastSeq) return false;
    out = s.tel;
    return true;
}

void CmmbReceiver::setLogCallback(std::function<void(const std::string&)> cb) {
    std::lock_guard<std::mutex> lk(state_->mu);
    state_->logCb = std::move(cb);
}

void CmmbReceiver::setPacketCallback(std::function<void(const uint8_t*, size_t, double)> cb) {
    std::lock_guard<std::mutex> lk(state_->mu);
    state_->pktCb = std::move(cb);
}

void CmmbReceiver::flush() {
    ReceiverState& s = *state_;
    std::shared_ptr<Chain> chain;
    std::function<void(const uint8_t*, size_t, double)> pktCb;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        chain = s.chain;
        pktCb = s.pktCb;
    }
    if (!chain) return;
    chain->flush([&](const uint8_t* p, size_t c, double secs) {
        if (pktCb) pktCb(p, c, secs);
    });
    std::lock_guard<std::mutex> lk(s.mu);
    s.report(chain->stats());
}

void CmmbReceiver::setDecoderThreads(int n) {
    ReceiverState& s = *state_;
    std::lock_guard<std::mutex> lk(s.mu);
    s.decThreads = std::max(0, std::min(16, n));
}

// The mode: the band, the rate and the width of the channel.
ModeTuning cmmbTuning() {
    ModeTuning t;
    t.stdMode = 903;                // the engine standard of the CMMB mode (family 901)
    t.id = "cmmb";
    t.name = "CMMB";
    // GY/T 220.1-2006 fixes the channel (8 MHz and 2 MHz) and the physical layer, not the
    // frequencies: the plan comes from the regulator and the operator, so the band is wide and the
    // default is only a starting point. 530 MHz is where CMMB IQ data has been captured.
    t.minMhz = 30;
    t.maxMhz = 3000;
    t.defMhz = 530;                 // the CMMB channel that was captured at 530 MHz
    t.sampleRate = 10e6;             // the radio's rate: the 8 MHz channel is sampled at 10 MHz
    t.basebandHz = 8000000.0;
    t.bandwidthMhz = 8;
    t.minSampleRate = 8e6;           // the receiver needs at least 8 Msps for the 8 MHz channel
    t.tuneOffsetHz = 0;
    t.carrierAtCentre = true;        // the wanted signal has carriers on the centre of the band
    t.notCircular = false;
    return t;
}

} // namespace dect2::cmmb
