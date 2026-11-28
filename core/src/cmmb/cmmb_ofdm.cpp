// CMMB (GY/T 220.1-2006): the physical layer front end. The transform of 5.7, the beacon of 4.3.2, the
// soft demapper of 5.4 and the receiver front end.
//
// The numbers come from docs/cmmb-chain.md (the frame in samples at 10 MHz) and from cmmb_defs.h (the
// tables): the sync waveform, the scrambler and the carrier map are taken from there, not rebuilt here.
#include "dect2/cmmb/cmmb_ofdm.h"

#include "dect2/dsp/resampler.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <complex>
#include <cstdlib>
#include <memory>
#include <vector>

namespace dect2::cmmb {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kFftSize = 4096;      // the transform of 5.7
constexpr int kSyncLen = 2048;      // the sync waveform: the 2048 point IFFT of X_b (4.3.2.2)
constexpr int kSyncShort = 256;     // the short reference of the coarse search
constexpr int kSyncDelay = 2048;    // the distance between the two copies of the sync
constexpr int kCfoGrid = 8;         // the coarse carrier offset grid: +-8 * 39.0625 kHz
// The fine grid around the coarse point: 1.2207 kHz a step. It has to cover a whole coarse cell
// (the coarse point is up to 19.531 kHz away from the true offset, and the peak of the correlation
// falls at the same distance), so 20 steps give some margin on both sides.
constexpr int kFineGrid = 20;
constexpr double kChannelRate = kSampleRate8M;
// The coherence of the two copies of the sync at the beacon: the two copies are the same waveform, so
// it is nearly one there, while the noise of the captured IQ stays around 0.02.
constexpr double kRhoFloor = 0.3;
// How far the position of the beacon is searched around the one of the delay-and-multiply. The coherence
// of the delay-and-multiply is flat over a few samples, so its own position is only good to one or two
// samples; the correlation with the carrier offset taken out sharpens it.
constexpr int kTauSearchSpan = 8;
// How far the position is searched around the one of the delay-and-multiply when the carrier offset is
// looked for as well: the correlation of a few samples of the waveform needs them to line up, so the
// position cannot be taken from the delay-and-multiply alone.
constexpr int kPosSearchSpan = 32;
// How many teeth of the comb of the sync are tried around the point of the search. The fine grid of
// the search reaches five teeth either way, and the coarse point can be four teeth off, so the tooth
// of the beacon can be up to nine teeth away from the point of the search.
constexpr int kToothSpan = 10;
// How many taps of the impulse response of the channel are kept when the channel is taken into the
// time domain (see the front end). Zero leaves the channel as the interpolation of the pilots gives
// it.
//
// Measured on the captured IQ: the truncation makes the equalisation worse (the distance of the
// equalised carriers to the constellation goes from 0.255 to 0.28 with 768 taps and to 0.49 with 64).
// The reason is the hole in the middle of the band: the impulse response is the one of the channel
// spread by the kernel of the hole, so the taps around the peak do not carry the channel alone.
constexpr int kTdTaps = 0;
// How many samples before the end of a slot the buffer is cut (see the end of FrontEnd::process).
constexpr int kSlotMargin = 96;

// The scratch of the transform: one pair of split buffers per thread, so that two threads may use the
// same Fft object. The tables themselves are shared and read only.
struct FftScratch {
    std::vector<float> re, im;
};
FftScratch& fftScratch() {
    static thread_local FftScratch s;
    if (s.re.size() != (size_t)kFftSize) {
        s.re.resize((size_t)kFftSize);
        s.im.resize((size_t)kFftSize);
    }
    return s;
}

// The complex multiply without the NaN check of std::complex (the compiler does not always drop it).
inline cf32 mul(cf32 a, cf32 b) {
    return cf32(a.real() * b.real() - a.imag() * b.imag(), a.real() * b.imag() + a.imag() * b.real());
}

// The noise of the equalised carriers, carrier by carrier.
//
// The soft demapper is called by the chain with the carriers of the slot in the order of 5.5.3, so the
// front end hands the noise of every one of those carriers over with them: the demapper has no
// channel estimate of its own, and one noise variance over the whole band would make the receiver
// believe the carriers of a deep fade as much as the strong ones.
struct CarrierNoise {
    size_t count = 0;
    std::vector<float> scale;   // the multiplier of the soft bits of every carrier
};
CarrierNoise& carrierNoise() {
    static thread_local CarrierNoise s;
    return s;
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// The transform: a radix-2 decimation in time on split arrays. The twiddles of every stage sit in one
// table (the stage with the half length h uses the entries [h-1, 2h-1)), so the butterfly loops
// vectorise. The tables are built once; nothing is allocated in the call.
struct FftData {
    int n = kFftSize;
    std::vector<uint16_t> rev;   // the bit reversal
    std::vector<float> wr, wi;   // the twiddles of the stages
    FftData() {
        rev.resize((size_t)n);
        wr.resize((size_t)n);
        wi.resize((size_t)n);
        int bits = 0;
        while ((1 << bits) < n) bits++;
        for (int i = 0; i < n; i++) {
            uint16_t r = 0;
            for (int b = 0; b < bits; b++) if (i & (1 << b)) r |= (uint16_t)(1u << (bits - 1 - b));
            rev[(size_t)i] = r;
        }
        for (int h = 1; h < n; h <<= 1)
            for (int k = 0; k < h; k++) {
                const double a = -kPi * (double)k / (double)h;
                wr[(size_t)(h - 1 + k)] = (float)std::cos(a);
                wi[(size_t)(h - 1 + k)] = (float)std::sin(a);
            }
    }
};

namespace {

// The transform itself. The inverse uses the conjugated twiddles and is scaled by 1/n afterwards.
void fftRun(const FftData& d, const cf32* in, cf32* out, bool inverse) {
    FftScratch& s = fftScratch();
    float* __restrict re = s.re.data();
    float* __restrict im = s.im.data();
    const int n = d.n;
    for (int i = 0; i < n; i++) {
        const int r = d.rev[(size_t)i];
        re[r] = in[i].real();
        im[r] = in[i].imag();
    }
    const float sgn = inverse ? -1.f : 1.f;
    for (int h = 1; h < n; h <<= 1) {
        const float* __restrict wr = d.wr.data() + (h - 1);
        const float* __restrict wi = d.wi.data() + (h - 1);
        for (int i = 0; i < n; i += 2 * h) {
            float* __restrict ar = re + i;
            float* __restrict br = re + i + h;
            float* __restrict ai = im + i;
            float* __restrict bi = im + i + h;
            for (int j = 0; j < h; j++) {
                const float w_r = wr[j], w_i = wi[j] * sgn;
                const float xr = ar[j], xi = ai[j];
                const float yr = br[j], yi = bi[j];
                const float tr = w_r * yr - w_i * yi;
                const float ti = w_r * yi + w_i * yr;
                ar[j] = xr + tr; ai[j] = xi + ti;
                br[j] = xr - tr; bi[j] = xi - ti;
            }
        }
    }
    for (int i = 0; i < n; i++) out[i] = cf32(re[i], im[i]);
}

} // namespace

void Fft::forward(const cf32* in, cf32* out) {
    if (!data_) data_ = std::make_shared<FftData>();
    fftRun(*data_, in, out, false);
}

void Fft::inverse(const cf32* in, cf32* out) {
    if (!data_) data_ = std::make_shared<FftData>();
    fftRun(*data_, in, out, true);
    const float k = 1.f / (float)kFftSize;
    for (int i = 0; i < kFftSize; i++) out[i] = cf32(out[i].real() * k, out[i].imag() * k);
}

// ---------------------------------------------------------------------------------------------------
// The beacon: the sync waveform and the buffers of the search.
struct SyncState {
    std::vector<cf32> wave;      // the 2048 sample sync waveform
    std::vector<cf32> ref;       // its first 256 samples
    std::vector<double> rho;      // the coherence of the delay-and-multiply over the buffer
    Fft fft;

    SyncState() {
        // The sync signal (4.3.2.2, (5)-(7)): the 2048 point inverse transform of X_b. On the 4096 point
        // grid it sits on the even bins, so the inverse transform of that spectrum is the waveform twice
        // over (the 1/4096 of the long transform makes it half of the waveform: the factor 2 puts it right).
        const std::vector<int8_t>& chips = syncSequence();
        std::vector<cf32> z((size_t)kFftSize, cf32(0, 0));
        for (int i = 0; i < kSyncLen; i++) z[(size_t)(2 * i)] = cf32((float)chips[(size_t)i], 0.f);
        std::vector<cf32> body((size_t)kFftSize);
        fft.inverse(z.data(), body.data());
        wave.assign(body.begin(), body.begin() + kSyncLen);
        for (auto& v : wave) v *= 2.f;
        ref.assign(wave.begin(), wave.begin() + kSyncShort);
    }
};

// The normalised delay-and-multiply of the two copies of the sync.
//
// The product of a sample with the one 2048 samples earlier is the same complex value over the second
// copy of the sync (the carrier offset turns both by the same amount), so the sliding sum of those
// products peaks where the second copy sits. The magnitude of that sum is not a good statistic on its
// own: the energy of the signal sets its scale and the noise floor of the captured IQ comes close to
// the beacon. The coherence of the two windows is: the sum over the energy of both of them, so that
// the two copies of the sync - the same waveform - give nearly one at the beacon and the noise stays
// where it belongs.
void delayMultiply(const cf32* x, size_t count, std::vector<double>& rho) {
    rho.assign(count, 0.0);
    if (count < (size_t)(2 * kSyncLen)) return;
    cf32 acc(0, 0);
    double e1 = 0, e2 = 0;
    for (int i = 0; i < kSyncLen; i++) {
        acc += mul(x[(size_t)(kSyncLen + i)], std::conj(x[(size_t)i]));
        e1 += std::norm(x[(size_t)(kSyncLen + i)]);
        e2 += std::norm(x[(size_t)i]);
    }
    for (size_t u = (size_t)kSyncLen; u + kSyncLen <= count; u++) {
        const double den = std::sqrt(e1 * e2);
        rho[u] = den > 0.0 ? std::abs(acc) / den : 0.0;
        if (u + kSyncLen >= count) break;
        // the window slides by one sample: the sample that leaves, the one that comes in
        acc += mul(x[u + kSyncLen], std::conj(x[u])) - mul(x[u], std::conj(x[u - kSyncLen]));
        e1 += std::norm(x[u + kSyncLen]) - std::norm(x[u]);
        e2 += std::norm(x[u]) - std::norm(x[u - kSyncLen]);
    }
}

// The search for the beacon: it gives the start of the slot and the carrier offset. Both the public
// Sync::find and the front end use it (the front end has to take the carrier offset out, and the frozen
// interface of Sync::find has no room for it).
bool searchBeacon(SyncState& st, const cf32* x, size_t count, int& slotStart, double& cfoHz) {
    slotStart = -1;
    cfoHz = 0;
    if (count < (size_t)(kSyncLen + kFftSize)) return false;

    // ---- 1. where the sync is: the normalised delay-and-multiply.
    // The profile of the delay-and-multiply is a triangle: it rises as the window covers more of the
    // second copy of the sync and falls after its top, so only the top of the triangle is the beacon.
    //
    // The slot that comes first is the one to take: the search stops at the first top that stands out
    // of the noise, not at the strongest one of the buffer (a strong beacon several slots later would
    // win otherwise, and the slots would be skipped).
    delayMultiply(x, count, st.rho);
    long u = -1;
    for (size_t t = (size_t)kSyncLen; t < st.rho.size(); t++) {
        if (st.rho[t] < kRhoFloor) continue;
        // the top of the triangle: the strongest point of its whole width, on both sides
        double best = st.rho[t];
        const size_t lo = t > (size_t)kSyncLen ? t - kSyncLen : 0;
        const size_t hi = std::min(st.rho.size(), t + kSyncLen);
        for (size_t v = lo; v < hi; v++) best = std::max(best, st.rho[v]);
        if (st.rho[t] < best) continue;
        u = (long)t;
        break;
    }
    if (u < 0) return false;
    long tau = u - (long)kSyncDelay;    // the start of the sync body
    if (tau < 0) return false;
    if (tau + kSyncLen > (long)count) return false;
    // The position is not sharpened here: the correlation of the buffer with the sync waveform has a comb
    // with a tooth every fs/2048, and between the teeth its peak is an order of magnitude lower - as low
    // as the bump that the transmitter identification signal leaves in it. The delay-and-multiply does not
    // care about the carrier offset, so it is the one that finds the beacon; the correlation is used below,
    // with the offset taken out, to sharpen the position.

    // ---- 2. the position and the coarse carrier offset, together.
    //
    // The correlation of the buffer with the first 256 samples of the waveform has a tooth every
    // fs/256 = 39 kHz (the first null), and its peak in the position is one sample wide. Both are
    // needed at once: the delay-and-multiply gives the position to within a few samples only - its
    // coherence is flat over a few samples, because the two copies of the sync are the same waveform -
    // and the correlation needs the samples to line up, or it is only the noise that is left. So the
    // two are looked for together: the offset on its grid, the position over a few samples around the
    // one of the delay-and-multiply.
    const double gridStep = kChannelRate / (double)kSyncShort;
    double coarseF = 0.0, coarseVal = -1.0;
    {
        const long lo = std::max(0L, tau - kPosSearchSpan);
        const long hi = std::min((long)count - kSyncShort, tau + kPosSearchSpan);
        for (int k = -kCfoGrid; k <= kCfoGrid; k++) {
            const double f = (double)k * gridStep;
            const double dw = -2.0 * kPi * f / kChannelRate;
            const cf32 step((float)std::cos(dw), (float)std::sin(dw));
            for (long t = lo; t <= hi; t++) {
                cf32 rot(1, 0), acc(0, 0);
                for (int i = 0; i < kSyncShort; i++) {
                    acc += mul(mul(x[(size_t)(t + i)], std::conj(st.ref[(size_t)i])), rot);
                    rot = mul(rot, step);
                }
                const double v = std::abs(acc);
                if (v > coarseVal) { coarseVal = v; coarseF = f; tau = t; }
            }
        }
    }

    // ---- 3. the fine carrier offset: the whole waveform correlates over a comb of fs/2048, so the grid
    // around the coarse one is finer, and the peak is interpolated.
    const double fineStep = kChannelRate / (4.0 * (double)kSyncLen);
    double fineF = coarseF, fineVal = 0.0;
    double mag[2 * kFineGrid + 1];
    for (int j = -kFineGrid; j <= kFineGrid; j++) {
        const double f = coarseF + (double)j * fineStep;
        const double dw = -2.0 * kPi * f / kChannelRate;
        cf32 rot(1, 0), acc(0, 0);
        const cf32 step((float)std::cos(dw), (float)std::sin(dw));
        for (int i = 0; i < kSyncLen; i++) {
            acc += mul(mul(x[(size_t)(tau + i)], std::conj(st.wave[(size_t)i])), rot);
            rot = mul(rot, step);
            if ((i & 255) == 255) rot /= std::abs(rot);
        }
        mag[j + kFineGrid] = std::abs(acc);
        if (mag[j + kFineGrid] > fineVal) { fineVal = mag[j + kFineGrid]; fineF = f; }
    }
    // the peak of the correlation is a parabola in the log of the magnitude: fit it through the neighbours
    {
        // The peak can be on either side of the coarse point, so the whole range is searched: looking at
        // the right side only left the estimate on the coarse point whenever the peak was on the left,
        // and the error was then a whole fine step (1.2 kHz), which is enough to pull the lone pilots down.
        int best = 0;
        for (int j = -kFineGrid + 1; j <= kFineGrid; j++)
            if (mag[j + kFineGrid] > mag[best + kFineGrid]) best = j;
        if (best > -kFineGrid && best < kFineGrid && mag[best - 1 + kFineGrid] > 0 && mag[best + 1 + kFineGrid] > 0) {
            const double a = std::log(mag[best - 1 + kFineGrid]), b = std::log(mag[best + kFineGrid]);
            const double c = std::log(mag[best + 1 + kFineGrid]);
            const double den = a - 2.0 * b + c;
            if (den < -1e-12) {
                const double off = std::max(-0.5, std::min(0.5, 0.5 * (a - c) / den));
                fineF += off * fineStep;
            }
        }
    }

    // ---- 4. the position: the correlation of the whole waveform with the carrier offset taken out. The
    // peak is sharp - the waveform is noise like, so its autocorrelation falls off within a sample - and
    // it is the only one that is exact whatever the offset is.
    //
    // The delay-and-multiply gives the position within a sample or two (its coherence is flat over a few
    // samples, because the two copies of the sync are the same waveform), so the search runs over a few
    // samples around it. The next peak of the correlation is the second copy of the sync, 2048 samples
    // further on, so the search cannot run into it.
    {
        const long lo = tau - kTauSearchSpan, hi = tau + kTauSearchSpan;
        double tauVal = 0.0;
        long best = tau;
        for (long t = lo; t <= hi; t++) {
            if (t < 0 || t + kSyncLen > (long)count) continue;
            const double dw = -2.0 * kPi * fineF / kChannelRate;
            cf32 rot(1, 0), acc(0, 0);
            const cf32 step((float)std::cos(dw), (float)std::sin(dw));
            for (int i = 0; i < kSyncLen; i++) {
                acc += mul(mul(x[(size_t)(t + i)], std::conj(st.wave[(size_t)i])), rot);
                rot = mul(rot, step);
                if ((i & 255) == 255) rot /= std::abs(rot);
            }
            const double v = std::abs(acc);
            if (v > tauVal) { tauVal = v; best = t; }
        }
        tau = best;
    }
    const long syncTau = tau;
    if (syncTau < 0) return false;

    // ---- 5. the slot. The sync window starts 24 samples before the first OFDM symbol (they overlap by
    // the guard interval) and the sync body is one guard interval into that window: the body of the sync
    // therefore starts 408 samples into the slot.
    const Geometry& g = geometry();
    const int syncWindowAt = g.firstSymbol - g.syncWindow + g.ofdmGi;
    slotStart = (int)(syncTau - (syncWindowAt + g.syncGi));
    if (slotStart < 0) return false;
    cfoHz = fineF;
    return true;
}

bool Sync::find(const cf32* samples, size_t count, double sampleRate, std::vector<int>& symbolStart, int& slotStart) {
    if (!state_) state_ = std::make_shared<SyncState>();
    SyncState& st = *state_;
    symbolStart.clear();
    slotStart = -1;
    // The search works on the channel's sample rate: the geometry, the carrier spacing and the sync
    // waveform are all defined there.
    if (std::fabs(sampleRate - kChannelRate) > 1.0) return false;
    double cfoHz = 0;
    if (!searchBeacon(st, samples, count, slotStart, cfoHz)) return false;
    const Geometry& g = geometry();
    symbolStart.resize((size_t)g.symbols);
    for (int n = 0; n < g.symbols; n++) symbolStart[(size_t)n] = slotStart + g.firstSymbol + g.ofdmStep * n;
    return true;
}

// ---------------------------------------------------------------------------------------------------
// The front end.
struct FrontEndState {
    double inRate = 0;
    RationalResampler rs;
    bool rsOk = false;
    std::vector<cf32> buf;      // the stream at 10 MHz
    long base = 0;               // the index of buf[0] in the stream
    Fft fft;
    std::shared_ptr<SyncState> sync;   // the beacon search (the same one Sync::find uses)
    std::vector<cf32> work;
    std::vector<cf32> spec;
    std::vector<cf32> rot;      // the slot with the carrier offset taken out (the time domain)
    double cfoHz = 0;
    int scramblerOption = 0;     // the option of 5.6 that the front end divides out
    long lastSync = -1;          // the index of the last sync in the stream
    double clockPpm = 0;         // the measured drift of the radio's clock (not fed back)
    void reset() {
        rs.reset();
        buf.clear();
        base = 0;
        lastSync = -1;
        clockPpm = 0;
        cfoHz = 0;
    }
};

namespace {

// The continuous pilots (5.5.1): the same carriers in every symbol.
const std::vector<char>& continuousPilotMap() {
    static const std::vector<char> map = [] {
        std::vector<char> c((size_t)geometry().validCarriers, 0);
        for (int p : continuousPilotPositions()) c[(size_t)p] = 1;
        return c;
    }();
    return map;
}

// The carriers of one symbol: the body of the symbol taken out of the buffer, the transform and the
// descrambling (the scrambler touches the pilots too, 5.6).
void descrambleSymbol(FrontEndState& st, const cf32* window, int symbol, int scramblerOption, cf32* out) {
    const Geometry& g = geometry();
    st.fft.forward(window, st.spec.data());
    const std::vector<cf32>& pc = scramblerSequence(scramblerOption);
    const cf32* pn = &pc[(size_t)symbol * (size_t)g.validCarriers];
    for (int i = 0; i < g.validCarriers; i++)
        out[i] = mul(st.spec[(size_t)carrierBin(i)], std::conj(pn[i]));
}

// The carriers of one symbol with the carrier offset taken out of the window itself. This is the
// search of the tooth of the comb of the sync: it has to try several offsets, and each of them is
// taken out of the time domain, before the transform.
void demodSymbol(FrontEndState& st, int bodyAt, int symbol, double cfoHz, int scramblerOption, cf32* out) {
    const double ph0 = -2.0 * kPi * cfoHz * (double)bodyAt / kChannelRate;
    const double dw = -2.0 * kPi * cfoHz / kChannelRate;
    cf32 rot((float)std::cos(ph0), (float)std::sin(ph0));
    const cf32 step((float)std::cos(dw), (float)std::sin(dw));
    for (int i = 0; i < kFftSize; i++) {
        st.work[(size_t)i] = mul(st.buf[(size_t)(bodyAt + i)], rot);
        rot = mul(rot, step);
        if ((i & 1023) == 1023) rot /= std::abs(rot);
    }
    descrambleSymbol(st, st.work.data(), symbol, scramblerOption, out);
}

// The carrier offset out of the time domain.
//
// The offset has to be taken out before the transform: a small offset mixes every carrier with its
// neighbours - the inter carrier interference - and a rotation after the transform cannot take that
// mixing away. So the samples of the slot are multiplied by exp(-j 2 pi f n / fs), with n the index
// of the sample in the stream, and the transform then sees a signal without an offset.
//
// The index is the one of the stream and not the one of the buffer: the buffer is emptied from the
// front as the slots are done with, so the index of the buffer would jump from one slot to the next.
void deRotateSlot(FrontEndState& st, int slotStart, size_t len, double cfoHz) {
    const size_t need = (size_t)slotStart + len + (size_t)kFftSize;
    if (st.rot.size() < need) st.rot.resize(need, cf32(0, 0));
    const double dw = -2.0 * kPi * cfoHz / kChannelRate;
    const cf32 step((float)std::cos(dw), (float)std::sin(dw));
    const double ph0 = -2.0 * kPi * cfoHz * (double)st.base / kChannelRate;
    cf32 rot((float)std::cos(ph0), (float)std::sin(ph0));
    // the buffer holds the slot but not always the 4096 samples after it: read only what is there
    // (the rest of st.rot stays zero), or the loop reads past the end of the heap block
    const size_t stop = std::min(need, st.buf.size());
    for (size_t j = (size_t)slotStart; j < stop; j++) {
        st.rot[j] = mul(st.buf[j], rot);
        rot = mul(rot, step);
        if ((j & 1023) == 1023) rot /= std::abs(rot);
    }
}

// The advance of the phase of a symbol over the symbol of the same parity before it.
//
// The scattered pilots of two symbols of the same parity sit on the same carriers, and they carry the
// same thing: the channel at that carrier times the phase of the symbol. Their ratio therefore drops
// the channel, the ramp of the timing (the same carrier in both symbols) and the scrambler (the
// carriers are descrambled). What is left is the advance of the carrier offset over the two symbols,
// and that is the same on every carrier, so the sum of the ratios is coherent.
//
// Taking the turn of a symbol from the sum of its pilots instead does not work: the pilots of a symbol
// do not have the same phase - the phase of the channel across the band is not flat - so the sum is
// small and its argument is noisy by tens of degrees.
struct Advance {
    double angle = 0;     // the advance of the phase over the two symbols, in radians
    double score = 0;     // the coherence of the ratios, 0..1
};

Advance turnAdvance(const cf32* cur, const cf32* prev, int symbol) {
    const Geometry& g = geometry();
    Advance out;
    cf32 acc(0, 0);
    double mag = 0;
    for (int i = 0; i < g.validCarriers; i++) {
        if (!isScatteredPilot(symbol, i)) continue;
        const cf32 a = cur[i], b = prev[i];
        const float n2 = std::norm(b);
        if (n2 < 1e-12f) continue;
        const cf32 r = mul(a, std::conj(b)) * (1.0f / n2);   // the ratio of the two pilots
        acc += r;
        mag += (double)std::abs(r);
    }
    if (mag <= 0) return out;
    out.angle = std::arg(acc);
    out.score = std::abs(acc) / mag;
    return out;
}

} // namespace

void FrontEnd::configure(double inputRateHz) {
    if (!state_) state_ = std::make_shared<FrontEndState>();
    FrontEndState& st = *state_;
    st.inRate = inputRateHz;
    st.rsOk = st.rs.configure(inputRateHz, kChannelRate, nullptr, 0.0);
    st.work.assign((size_t)kFftSize, cf32(0, 0));
    st.spec.assign((size_t)kFftSize, cf32(0, 0));
    st.reset();
}

void FrontEnd::reset() {
    if (!state_) return;
    state_->reset();
}

// The scrambler option of 5.6 that the front end divides out. The receiver sets it whenever the
// configuration changes; option 0 (the control logical channel) is the default.
void FrontEnd::setScramblerOption(int option) {
    if (!state_) state_ = std::make_shared<FrontEndState>();
    FrontEndState& st = *state_;
    if (option < 0) option = 0;
    if (option >= kScramblerOptions) option = kScramblerOptions - 1;
    st.scramblerOption = option;
}

void FrontEnd::process(const cf32* samples, size_t count, std::vector<cf32>& symbols, std::vector<uint8_t>& pilotBits) {
    symbols.clear();
    pilotBits.clear();
    if (!state_) return;
    FrontEndState& st = *state_;
    if (!st.rsOk || !count || !samples) return;
    st.rs.process(samples, count, st.buf);

    const Geometry& g = geometry();
    const size_t slotLen = (size_t)g.slotSamples;
    if (!st.sync) st.sync = std::make_shared<SyncState>();
    int slotStart = -1;
    double cfoHz = 0;
    if (!searchBeacon(*st.sync, st.buf.data(), st.buf.size(), slotStart, cfoHz)) {
        // no beacon: keep only what is still worth searching
        if (st.buf.size() > 2 * slotLen) {
            const size_t drop = st.buf.size() - slotLen;
            st.buf.erase(st.buf.begin(), st.buf.begin() + (long)drop);
            st.base += (long)drop;
        }
        return;
    }
    if (slotStart < 0 || (size_t)slotStart + slotLen > st.buf.size()) return;   // the slot is not complete yet
    st.cfoHz = cfoHz;

    // The clock of the radio is not exact: the slot moves in the stream from one slot to the next. The
    // drift is measured (the telemetry can show it) but not fed back: the beacon is in every slot, so the
    // search finds the slot afresh each time and the drift inside a slot stays far below a sample.
    const long syncAbs = st.base + slotStart;
    if (st.lastSync >= 0) {
        const long drift = syncAbs - st.lastSync - (long)slotLen;
        if (std::labs(drift) < 2000) st.clockPpm = (double)drift * 1e6 / (double)slotLen;
    }
    st.lastSync = syncAbs;

    // ---- the carriers of the slot
    const int V = g.validCarriers;
    const int N = g.symbols;
    const std::vector<char>& continuous = continuousPilotMap();
    symbols.assign((size_t)N * (size_t)V, cf32(0, 0));
    pilotBits.assign(16, 0);

    // ---- the tooth of the comb of the sync.
    // The sync is 2048 periodic, so its correlation has a tooth every fs/2048 and the search can land
    // on the wrong one. The demodulation needs the right tooth: a residual offset of a whole tooth
    // smears the spectrum over two bins, and the scattered pilots - lone carriers - lose their energy.
    //
    // The tooth is resolved on two symbols of the same parity: the ratio of their pilots drops the
    // channel, the ramp and the scrambler, so on the right tooth every ratio is the same and their sum
    // is coherent, while on a wrong one the pilots hold the data carriers and their ratios are noise.
    // The energy of the pilots does not tell the teeth apart: the pilots and the data carriers carry
    // the same magnitude.
    double cfoFinal = st.cfoHz;
    double pilotScore = 0.0;
    {
        const double tooth = kChannelRate / (double)kSyncLen;
        const int bodyAt0 = slotStart + g.firstSymbol + g.ofdmGi + g.ofdmCp;
        const int bodyAt2 = bodyAt0 + 2 * g.ofdmStep;
        double best = -1;
        for (int k = -kToothSpan; k <= kToothSpan; k++) {
            const double f = st.cfoHz + (double)k * tooth;
            if (bodyAt2 + kFftSize > (int)st.buf.size()) break;
            demodSymbol(st, bodyAt0, 0, f, st.scramblerOption, &symbols[0]);
            demodSymbol(st, bodyAt2, 2, f, st.scramblerOption, &symbols[(size_t)2 * (size_t)V]);
            const Advance a = turnAdvance(&symbols[(size_t)2 * (size_t)V], &symbols[0], 0);
            if (a.score > best) { best = a.score; cfoFinal = f; }
        }
    }

    // ---- the turn of every symbol, and the carrier offset they give.
    //
    // The scattered pilots carry 1+0j, so their descrambled value is the channel times the phase of the
    // symbol. The ratio of the pilot of a carrier in two symbols of the same parity drops the channel,
    // the ramp of the timing and the scrambler, so it gives the advance of the carrier offset over the
    // two symbols. The sync cannot do that: it is 2048 periodic, so its correlation has a comb of
    // fs/2048 and leaves the offset a multiple of it wrong.
    //
    // The advance is the same for every symbol of the slot - the carrier offset does not change over
    // 25 ms - so it is measured over all the pilots of the slot at once, and the turn of a symbol is
    // that advance times its distance from the first one.
    //
    // The offset itself is taken out of the time domain (see deRotateSlot), so what is left here is
    // only the residual: the turn of a symbol is a few hundredths of a degree, and it is applied to
    // the data carriers as well as to the pilots.
    std::vector<double> turn((size_t)N, 0.0);
    double advanceDeg = 0.0;
    for (int pass = 0; pass < 3; pass++) {
        // the slot is demodulated with the offset of this pass
        deRotateSlot(st, slotStart, slotLen, cfoFinal);
        for (int s = 0; s < N; s++) {
            const int bodyAt = slotStart + g.firstSymbol + g.ofdmGi + g.ofdmCp + g.ofdmStep * s;
            if (bodyAt + kFftSize > (int)st.rot.size()) break;
            descrambleSymbol(st, st.rot.data() + bodyAt, s, st.scramblerOption, &symbols[(size_t)s * (size_t)V]);
        }
        // the advance of the phase from one symbol to the one of the same parity before it, over every
        // pair of symbols of the slot
        cf32 acc(0, 0);
        double mag = 0;
        for (int s = 2; s < N; s++) {
            const cf32* cur = &symbols[(size_t)s * (size_t)V];
            const cf32* prev = &symbols[(size_t)(s - 2) * (size_t)V];
            for (int i = 0; i < V; i++) {
                if (!isScatteredPilot(s, i)) continue;
                const cf32 a = cur[i], b = prev[i];
                const float n2 = std::norm(b);
                if (n2 < 1e-12f) continue;
                const cf32 r = mul(a, std::conj(b)) * (1.0f / n2);   // the ratio of the two pilots
                acc += r;
                mag += (double)std::abs(r);
            }
        }
        if (mag <= 0) break;
        const double meanAdv = std::arg(acc);
        pilotScore = std::abs(acc) / mag;
        advanceDeg = meanAdv * 0.5 * 180.0 / kPi;
        // the turn of a symbol is the phase of the carrier offset at its position, and the advance over
        // two symbols is the same on every carrier, so the turn grows by half of it from one symbol to
        // the next
        for (int s = 0; s < N; s++) turn[(size_t)s] = 0.5 * (double)s * meanAdv;
        // the advance over two symbols is the offset over the two steps between them
        const double corr = meanAdv * kChannelRate / (2.0 * kPi * 2.0 * (double)g.ofdmStep);
        if (pass == 2 || pilotScore <= 0.3 || std::fabs(corr) > 1000.0) break;
        if (std::fabs(corr) < 0.5) break;   // the offset is as good as it gets
        cfoFinal += corr;
    }

    // ---- the channel of the slot: the scattered pilots with the turn of the symbol taken off,
    // averaged over the symbols of the slot. The turn of a symbol is the phase of the carrier offset
    // at the position of the symbol, so only its change from one symbol to the next (the carrier
    // offset) is taken off; what is left is the channel itself. The ramp of the timing is a phase on
    // every carrier, so it is in the pilots, so it is in the channel estimate, and dividing the data
    // carriers by that estimate takes it off. The pilots of the two parities interleave, so the channel
    // is known every four carriers.
    std::vector<cf32> channel((size_t)V, cf32(0, 0));
    std::vector<int> channelN((size_t)V, 0);
    std::vector<double> pilotE((size_t)V, 0.0);   // the energy of the pilots of the carrier
    {
        double meanTurn = 0;
        for (int s = 0; s < N; s++) meanTurn += turn[(size_t)s];
        meanTurn /= (double)N;
        for (int s = 0; s < N; s++) {
            const cf32* car = &symbols[(size_t)s * (size_t)V];
            const cf32 rot((float)std::cos(-(turn[(size_t)s] - meanTurn)), (float)std::sin(-(turn[(size_t)s] - meanTurn)));
            for (int i = 0; i < V; i++) {
                if (!isScatteredPilot(s, i)) continue;
                const cf32 p = mul(car[i], rot);
                channel[(size_t)i] += p;
                pilotE[(size_t)i] += (double)std::norm(p);
                channelN[(size_t)i]++;
            }
        }
    }
    for (int i = 0; i < V; i++)
        if (channelN[(size_t)i]) channel[(size_t)i] *= 1.0f / (float)channelN[(size_t)i];
    // the channel at the carriers that carry no pilot: the magnitude and the phase (unwrapped over
    // the band) are interpolated between the two pilots around them
    {
        std::vector<int> known;
        for (int i = 0; i < V; i++) if (channelN[(size_t)i]) known.push_back(i);
        if (known.size() >= 2) {
            std::vector<double> ph(known.size());
            for (size_t k = 0; k < known.size(); k++) ph[k] = std::arg(channel[(size_t)known[k]]);
            for (size_t k = 1; k < known.size(); k++) {
                double d = ph[k] - ph[k - 1];
                while (d > kPi) d -= 2.0 * kPi;
                while (d < -kPi) d += 2.0 * kPi;
                ph[k] = ph[k - 1] + d;
            }
            size_t k = 0;
            for (int i = 0; i < V; i++) {
                while (k + 1 < known.size() && known[k + 1] <= i) k++;
                if (channelN[(size_t)i] || k + 1 >= known.size()) continue;
                const int a = known[k], b = known[k + 1];
                const double t = (double)(i - a) / (double)(b - a);
                const double mag = std::abs(channel[(size_t)a]) * (1.0 - t) + std::abs(channel[(size_t)b]) * t;
                const double p = ph[k] * (1.0 - t) + ph[k + 1] * t;
                channel[(size_t)i] = cf32((float)(mag * std::cos(p)), (float)(mag * std::sin(p)));
            }
        }
    }
    // ---- the channel in the time domain.
    //
    // The pilots are every fourth carrier, so what is known between them is an interpolation, and an
    // interpolation is wrong where the channel bends - and the channel of a link bends in its deep
    // fades. A channel of a link is a few paths, so its impulse response is short, and the time domain
    // says more about it than the interpolation does.
    //
    // The N_V carriers of 5.7 are one evenly spaced sequence of 3076 known values. In the transform of
    // (19) they sit with the virtual bins of 5.7 between them, so a transform over those positions is
    // the response of the channel convolved with the kernel of the 1020 empty bins, and no truncation
    // of it is the channel. The carriers are therefore put on a grid of their own, one position each:
    // that is only a relabelling of the index, it does not touch the values. The guard interval of
    // 4.3.4 bounds the spread of the delays the receiver has to represent - 51.2 us, 512 taps of the
    // grid - so the taps outside it carry nothing and are left out.
    {
        if (kTdTaps > 0) {
            std::vector<cf32> grid((size_t)kFftSize, cf32(0, 0));
            std::vector<cf32> h((size_t)kFftSize, cf32(0, 0));
            for (int i = 0; i < V; i++) grid[(size_t)i] = channel[(size_t)i];
            st.fft.inverse(grid.data(), h.data());
            int peak = 0;
            double best = 0;
            for (int i = 0; i < kFftSize; i++) {
                const double m = (double)std::norm(h[(size_t)i]);
                if (m > best) { best = m; peak = i; }
            }
            std::fill(grid.begin(), grid.end(), cf32(0, 0));
            for (int i = 0; i < kTdTaps; i++) {
                int j = peak - kTdTaps / 2 + i;
                if (j < 0) j += kFftSize;
                if (j >= kFftSize) j -= kFftSize;
                grid[(size_t)j] = h[(size_t)j];
            }
            st.fft.forward(grid.data(), h.data());
            for (int i = 0; i < V; i++) channel[(size_t)i] = h[(size_t)i];
        }
    }

    // the data carriers are divided by the channel; the pilots stay as they are (the receiver reads
    // them for the indication information and for the gain)
    {
        double meanTurn = 0;
        for (int s = 0; s < N; s++) meanTurn += turn[(size_t)s];
        meanTurn /= (double)N;
        for (int s = 0; s < N; s++) {
            cf32* car = &symbols[(size_t)s * (size_t)V];
            // the residual turn of the symbol is taken off the data carriers as well: the channel
            // estimate was built with it, so without it the data would keep it
            const cf32 rot((float)std::cos(-(turn[(size_t)s] - meanTurn)), (float)std::sin(-(turn[(size_t)s] - meanTurn)));
            for (int i = 0; i < V; i++) {
                if (continuous[(size_t)i] || isScatteredPilot(s, i)) continue;
                const cf32 h = channel[(size_t)i];
                const float n2 = std::norm(h);
                if (n2 < 1e-12f) continue;
                car[i] = mul(mul(car[i], rot), cf32(h.real() / n2, -h.imag() / n2));
            }
        }
    }

    // ---- the noise of the equalised carriers, carrier by carrier.
    //
    // The noise of the receiver is the same on every carrier, but the noise of an equalised carrier is
    // the noise of the receiver divided by the square of the magnitude of the channel: the carriers of
    // a deep fade carry much less than the strong ones. One noise variance over the whole band would
    // make the receiver believe them all the same, and the soft bits of the carriers of the fades
    // would then be far too sure of themselves.
    //
    // The noise of the receiver is measured on the pilots: they carry the channel and nothing else, so
    // their spread over the symbols of the slot is the noise. The error of the channel estimate is
    // added to it: the carriers between the pilots are divided by an estimate and not by the channel
    // itself, and that error is amplified by the same division.
    {
        double sig2 = 0;
        int nCar = 0;
        for (int i = 0; i < V; i++) {
            if (!channelN[(size_t)i]) continue;
            const double n = (double)channelN[(size_t)i];
            const double var = pilotE[(size_t)i] / n - (double)std::norm(channel[(size_t)i]);
            if (var <= 0) continue;
            sig2 += var;
            nCar++;
        }
        sig2 = nCar ? sig2 / (double)nCar : 0.0;

        // the error of the channel estimate: the second difference of the channel over the pilots tells
        // how much the channel bends between two of them, and a linear interpolation is off by a
        // twelfth of that
        double est2 = 0;
        {
            std::vector<int> known;
            for (int i = 0; i < V; i++) if (channelN[(size_t)i]) known.push_back(i);
            double acc = 0;
            int n = 0;
            for (size_t k = 1; k + 1 < known.size(); k++) {
                const cf32 d = channel[(size_t)known[k - 1]] - channel[(size_t)known[k]] * 2.0f +
                               channel[(size_t)known[k + 1]];
                acc += (double)std::norm(d);
                n++;
            }
            if (n > 0) est2 = acc / (double)n / 64.0;
            // the noise of the pilots is in the second difference as well
            const double np = nCar ? (double)channelN[(size_t)known[0]] : 1.0;
            est2 = std::max(0.0, est2 - 6.0 * sig2 / (np * 64.0));
        }

        // the carriers of the payload, in the order of 5.5.3: the data carriers of every symbol, the
        // pilots left out
        const size_t payload = (size_t)g.payloadCarriers;
        std::vector<double> noise((size_t)payload, 0.0);
        size_t p = 0;
        for (int s = 0; s < N && p < payload; s++) {
            for (int i = 0; i < V && p < payload; i++) {
                if (continuous[(size_t)i]) continue;
                if (isScatteredPilot(s, i)) continue;
                const double h2 = (double)std::norm(channel[(size_t)i]);
                // a carrier without a channel estimate carries nothing: its soft bits are worth nothing
                noise[p] = h2 > 1e-12 ? (sig2 + est2) / h2 : 0.0;
                p++;
            }
        }
        CarrierNoise& cn = carrierNoise();
        cn.scale.assign(p, 0.f);
        for (size_t k = 0; k < p; k++) cn.scale[k] = (float)(noise[k] > 0.0 ? 1.0 / noise[k] : 0.0);
        cn.count = p;
    }


    // ---- the transmission indication information (5.5.1, Table 6): sixteen bits, four pilots each.
    // The scattered pilots carry 1+0j, so their value is the channel: the pilots are derotated with it
    // before their sign is read. The gain is taken from the scattered pilots of the same symbol, so
    // that the phase of the channel and the phase of the offset of the symbol cancel each other.
    {
        const std::vector<int>& txInfo = txInfoPilotPositions();
        double acc[16] = {0.0};
        int agree[16] = {0};
        for (int s = 0; s < N; s++) {
            const cf32* car = &symbols[(size_t)s * (size_t)V];
            // the scattered pilots of this symbol and the channel they carry
            int spIdx[512];
            cf32 spGain[512];
            int nsp = 0;
            for (int i = 0; i < V && nsp < 512; i++)
                if (isScatteredPilot(s, i)) { spIdx[nsp] = i; spGain[nsp] = car[i]; nsp++; }
            if (nsp < 2) continue;
            for (int b = 0; b < 16; b++) {
                int votes = 0;
                for (int k = 0; k < 4; k++) {
                    const int m = txInfo[(size_t)(b * 4 + k)];
                    // the channel at m: the two scattered pilots around it
                    const auto it = std::lower_bound(spIdx, spIdx + nsp, m);
                    int i1 = -1, i2 = -1;
                    if (it != spIdx + nsp && *it == m) { i1 = i2 = (int)(it - spIdx); }
                    else {
                        if (it != spIdx) i1 = (int)(it - spIdx) - 1;
                        if (it != spIdx + nsp) i2 = (int)(it - spIdx);
                    }
                    if (i1 < 0 || i2 < 0) continue;
                    const cf32 g0 = spGain[i1], g1 = spGain[i2];
                    const cf32 gain = (g0 + g1) * 0.5f;
                    const float mag2 = std::norm(gain);
                    if (mag2 < 1e-12f) continue;
                    const cf32 val = mul(car[m], std::conj(gain));
                    const float re = val.real() / mag2;
                    acc[b] += (double)re;
                    if (re < 0) votes++;
                }
                if (votes == 0 || votes == 4) agree[b]++;
            }
        }
        for (int b = 0; b < 16; b++) pilotBits[(size_t)b] = acc[b] < 0.0 ? 1 : 0;
        (void)agree;

        // The CMMB_TRACE environment variable turns on the diagnostic of the front end. For every slot
        // it prints the position of the slot, the carrier offset, the sixteen bits of the transmission
        // indication information, the coherence of the pilots, the advance of the phase over a symbol
        // and the error of the equalized carriers: the distance of every one of them to the nearest
        // point of the QPSK constellation (the spacing of the points is 1.414).
        if (std::getenv("CMMB_TRACE")) {
            double err = 0;
            int nerr = 0;
            for (int s = 0; s < N; s += 4) {
                const cf32* car = &symbols[(size_t)s * (size_t)V];
                for (int i = 0; i < V; i++) {
                    if (continuous[(size_t)i] || isScatteredPilot(s, i)) continue;
                    const double er = (double)std::fabs(car[i].real()) - 0.70710678118654752;
                    const double ei = (double)std::fabs(car[i].imag()) - 0.70710678118654752;
                    err += std::sqrt(er * er + ei * ei);
                    nerr++;
                }
            }
            std::fprintf(stderr, "[cmmb] slotStart=%d cfo=%.1f bits=", slotStart, cfoFinal);
            for (int b = 0; b < 16; b++) std::fprintf(stderr, "%d", pilotBits[(size_t)b]);
            std::fprintf(stderr, " pilot=%.3f adv=%+.2f err=%.4f\n", pilotScore, advanceDeg,
                         nerr ? err / (double)nerr : 0.0);
            // TEMPORARY: the error of every symbol on its own, so a symbol that demodulates wrong
            // stands out from the ones that do not
            if (std::getenv("CMMB_TRACE2")) {
                std::fprintf(stderr, "[cmmb]   per symbol err:");
                for (int s = 0; s < N; s++) {
                    const cf32* car = &symbols[(size_t)s * (size_t)V];
                    double e = 0;
                    int n = 0;
                    for (int i = 0; i < V; i++) {
                        if (continuous[(size_t)i] || isScatteredPilot(s, i)) continue;
                        const double er = (double)std::fabs(car[i].real()) - 0.70710678118654752;
                        const double ei = (double)std::fabs(car[i].imag()) - 0.70710678118654752;
                        e += std::sqrt(er * er + ei * ei);
                        n++;
                    }
                    std::fprintf(stderr, " %.3f", n ? e / (double)n : 0.0);
                }
                std::fprintf(stderr, "\n");
            }
        }
    }

    // ---- the buffer: the slot is done with
    // The next beacon is found a little earlier or later than the nominal slot length from this one
    // (the peak of the correlation moves by a few samples with the channel: an echo shifts it). The
    // buffer is therefore cut kSlotMargin samples short of the end of this slot, so that a beacon that
    // comes early still has its whole slot in the buffer. Cut at the end of the slot, an early beacon
    // gave a negative slot start, the search failed on it, and the slots of the stretch were thrown away.
    const size_t end = (size_t)slotStart + slotLen;
    const size_t drop = end > (size_t)kSlotMargin ? end - (size_t)kSlotMargin : 0;
    if (drop > 0 && drop <= st.buf.size()) {
        st.buf.erase(st.buf.begin(), st.buf.begin() + (long)drop);
        st.base += (long)drop;
    }
}

// ---------------------------------------------------------------------------------------------------
// The soft demapper of 5.4: the max-log rule. The first bit of a symbol is the least significant bit
// of its label, so the label of constellation(mod)[k] carries the bits (k >> b) & 1.
//
// The noise of the equalised carriers is not the same on every carrier: the front end measured it and
// left it with the demapper (see CarrierNoise), so the soft bits of a carrier in a deep fade are as
// unsure as that carrier deserves. Without it the demapper would use one noise variance over the whole
// band and the soft bits of the faded carriers would be far too sure of themselves.
void demodulate(Modulation m, const cf32* symbols, size_t count, float noiseVariance, float* llr) {
    const QamPoint* c = constellation(m);
    const int n = constellationSize(m);
    const int bits = bitsPerSymbol(m);
    if (!c || n < 2 || bits < 1) return;
    const float inv = noiseVariance > 0.f ? 1.f / noiseVariance : 0.f;
    const CarrierNoise& cn = carrierNoise();
    const bool perCarrier = cn.count == count && count > 0 && !cn.scale.empty();
    for (size_t s = 0; s < count; s++) {
        const cf32 y = symbols[s];
        // the noise of the carrier itself, measured by the front end: the soft bits of a carrier in a
        // deep fade are as unsure as that carrier deserves
        const float gain = perCarrier ? cn.scale[s] : inv;
        float* o = llr + s * (size_t)bits;
        for (int b = 0; b < bits; b++) {
            float d0 = 1e30f, d1 = 1e30f;
            for (int k = 0; k < n; k++) {
                const float dr = y.real() - c[k].re;
                const float di = y.imag() - c[k].im;
                const float d = dr * dr + di * di;
                if ((k >> b) & 1) { if (d < d1) d1 = d; }
                else { if (d < d0) d0 = d; }
            }
            o[b] = (d1 - d0) * gain;   // positive means a zero bit
        }
    }
}

} // namespace dect2::cmmb
