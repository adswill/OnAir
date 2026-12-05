// Iridium unknown-burst log (see iridium_unknown.h).
#include "dect2/common/u8file.h"
#include "dect2/dsp/dsp_compat.h"
#include "dect2/iridium/iridium_unknown.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <filesystem>

namespace dect2 {

size_t iridiumClip(const cf32* x, size_t n, double rate, double freqHz, std::vector<int8_t>& out) {
    out.clear();
    if (n < 2 || rate < kIridiumClipRate) return 0;
    // mix to 0 Hz (phasor kept in double, re-normalised often)
    std::vector<cf32> bb(n);
    std::complex<double> ph(1, 0);
    const double w = -2 * M_PI * freqHz / rate;
    const std::complex<double> step(std::cos(w), std::sin(w));
    for (size_t i = 0; i < n; i++) {
        bb[i] = cf32((float)(x[i].real() * ph.real() - x[i].imag() * ph.imag()), (float)(x[i].real() * ph.imag() + x[i].imag() * ph.real()));
        ph *= step;
        if ((i & 255) == 255) ph /= std::abs(ph);
    }
    // windowed sinc low-pass (cutoff 0.45 of the output rate) evaluated at the output sample positions; the taps are tabled in 1/64 input samples
    const double R = rate / kIridiumClipRate;
    const int Ph = 64, L = (int)std::ceil(4 * R);
    const double fc = 0.45 / R;   // cycles per input sample
    std::vector<float> h((size_t)(2 * L * Ph + 1));
    for (int j = 0; j < (int)h.size(); j++) {
        const double xx = (double)(j - L * Ph) / Ph;
        const double a = 2 * M_PI * fc * xx;
        h[(size_t)j] = (float)(2 * fc * (std::fabs(a) < 1e-9 ? 1.0 : std::sin(a) / a) * (0.5 + 0.5 * std::cos(M_PI * xx / L)));
    }
    const size_t nOut = (size_t)((double)(n - 1) / R) + 1;
    std::vector<float> iq(2 * nOut);
    float peak = 0;
    for (size_t k = 0; k < nOut; k++) {
        const double p = (double)k * R;
        const long n0 = std::max(0L, (long)std::ceil(p - L)), n1 = std::min((long)n - 1, (long)std::floor(p + L));
        float re = 0, im = 0;
        for (long i = n0; i <= n1; i++) {
            const float c = h[(size_t)(std::lround((double)(i - p) * Ph) + L * Ph)];
            re += c * bb[(size_t)i].real(); im += c * bb[(size_t)i].imag();
        }
        iq[2 * k] = re; iq[2 * k + 1] = im;
        peak = std::max(peak, std::max(std::fabs(re), std::fabs(im)));
    }
    const float g = peak > 0 ? 120.f / peak : 0.f;
    out.resize(2 * nOut);
    for (size_t i = 0; i < iq.size(); i++) out[i] = (int8_t)std::lround(iq[i] * g);
    return nOut;
}

double iridiumCentroidHz(const cf32* x, size_t n, double rate, double freqHz) {
    const size_t D = std::max<size_t>(1, (size_t)(rate / 250e3));
    const double r2 = rate / (double)D;
    const size_t m = n / D;
    constexpr int kN = 1024, kLog = 10;
    if (m < 64 || r2 < 120e3) return 0;
    // mix to 0 Hz and average D samples: a cheap low-pass that keeps the +-50 kHz of interest flat to a dB
    std::vector<cf32> y(m);
    std::complex<double> ph(1, 0);
    const double w = -2 * M_PI * freqHz / rate;
    const std::complex<double> step(std::cos(w), std::sin(w));
    for (size_t k = 0; k < m; k++) {
        std::complex<double> acc(0, 0);
        for (size_t j = 0; j < D; j++) {
            acc += std::complex<double>(x[k * D + j].real(), x[k * D + j].imag()) * ph;
            ph *= step;
        }
        y[k] = cf32((float)(acc.real() / (double)D), (float)(acc.imag() / (double)D));
        if ((k & 15) == 15) ph /= std::abs(ph);
    }
    // averaged periodogram (Hann, half overlap; one zero padded frame when the burst is short)
    std::vector<float> win(kN), re(kN), im(kN);
    std::vector<double> pw(kN, 0.0);
    for (int i = 0; i < kN; i++) win[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2 * M_PI * (i + 0.5) / kN));
    const size_t nFr = m > (size_t)kN ? (m - kN) / (kN / 2) + 1 : 1;
    for (size_t f = 0; f < nFr; f++) {
        const size_t at = f * (kN / 2);
        for (int i = 0; i < kN; i++) {
            const bool in = at + (size_t)i < m;
            re[(size_t)i] = in ? y[at + (size_t)i].real() * win[(size_t)i] : 0.f;
            im[(size_t)i] = in ? y[at + (size_t)i].imag() * win[(size_t)i] : 0.f;
        }
        fftSplit(re.data(), im.data(), kLog, false);
        for (int i = 0; i < kN; i++) pw[(size_t)i] += (double)re[(size_t)i] * re[(size_t)i] + (double)im[(size_t)i] * im[(size_t)i];
    }
    std::vector<double> sorted(pw);
    std::nth_element(sorted.begin(), sorted.begin() + kN / 2, sorted.end());
    const double floor = 1.5 * sorted[kN / 2];   // the median bin is noise: a burst fills a fifth of the band at most
    const double bin = r2 / kN;
    const int span = (int)(50e3 / bin);
    double sp = 0, sf = 0;
    for (int k = -span; k <= span; k++) {
        const double p = pw[(size_t)((k + kN) % kN)] - floor;
        if (p <= 0) continue;
        sp += p; sf += p * k * bin;
    }
    return sp > 0 ? sf / sp : 0.0;
}

static FILE* openW(const std::string& path) {
    try {
        const std::filesystem::path p = dect2::u8file(path);
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
#ifdef _WIN32
        return _wfopen(p.c_str(), L"wb");
#else
        return fopen(p.c_str(), "wb");
#endif
    } catch (const std::exception&) { return nullptr; }
}

IridiumUnknownLog::~IridiumUnknownLog() { close(); }

bool IridiumUnknownLog::open(const std::string& path, bool clips, uint64_t capBytes, std::string* err) {
    close();
    std::lock_guard<std::mutex> lk(mu_);
    f_ = openW(path);
    if (!f_) { if (err) *err = "cannot write " + path; return false; }
    path_ = path;
    clipPath_.clear();
    if (clips) {
        const size_t slash = path.find_last_of("/\\"), dot = path.find_last_of('.');
        clipPath_ = (dot != std::string::npos && (slash == std::string::npos || dot > slash) ? path.substr(0, dot) : path) + ".cs8";
        c_ = openW(clipPath_);
        if (!c_) { fclose(f_); f_ = nullptr; if (err) *err = "cannot write " + clipPath_; clipPath_.clear(); return false; }
    }
    lines_ = 0; clipBytes_ = 0; cap_ = capBytes; full_ = false; clips_ = clips; open_ = true;
    return true;
}

void IridiumUnknownLog::close() {
    std::lock_guard<std::mutex> lk(mu_);
    open_ = false;
    if (f_) fclose(f_);
    if (c_) fclose(c_);
    f_ = c_ = nullptr;
}

void IridiumUnknownLog::write(const IridiumUnknownEntry& e, const int8_t* clip, size_t nSamples) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!f_) return;
    long long off = -1, len = -1;
    if (clip && nSamples && c_ && !full_) {
        const uint64_t bytes = (uint64_t)nSamples * 2;
        if (clipBytes_.load() + bytes > cap_.load()) full_ = true;   // the next clip would pass the cap: no more clips, the lines go on
        else {
            off = (long long)(clipBytes_.load() / 2);
            len = (long long)nSamples;
            fwrite(clip, 1, (size_t)bytes, c_);
            clipBytes_ += bytes;
        }
    }
    char s[192];
    snprintf(s, sizeof s, "UNK: %.6f %.0f %.2f %.1f %.1f %s %lld %lld\n", e.unixTime, e.absHz, e.lenMs, e.peakDb, e.snrDb, e.frame ? "frame" : "uw", off, len);
    fputs(s, f_);
    if ((++lines_ & 15) == 0) { fflush(f_); if (c_) fflush(c_); }
}

std::string IridiumUnknownLog::path() const { std::lock_guard<std::mutex> lk(mu_); return path_; }
std::string IridiumUnknownLog::clipPath() const { std::lock_guard<std::mutex> lk(mu_); return clipPath_; }

} // namespace dect2
