// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// P25 simulcast CQPSK demodulator (the linear modulation of Phase 1 simulcast sites): complex baseband in, P25 dibits out. Receive only.
//
// Chain: matched root raised cosine (roll-off 0.2, normalised to unit symbols) -> Gardner timing recovery (second-order loop, half-symbol
// interpolation with a cubic Lagrange filter) -> fractionally spaced normalised LMS equaliser (11 taps at half-symbol spacing, decision
// directed on the pi/4-DQPSK differential constellation, trained on the P25 frame sync when it is seen) -> differential detection -> dibits.
// The dibit values are the C4FM ones (00 +45 deg, 01 +135, 10 -45, 11 -135; see p25_proto.h), so the frame logic reads them unchanged.
// Nothing here finds the frame sync for the caller; the demodulator only watches its own dibits for it to train the equaliser.
#pragma once
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dect2 {

class P25LsmDemod {
public:
    // rate: complex baseband sample rate in Hz (the symbol rate is 4800 baud, so any rate of at least a few times 4800 works)
    explicit P25LsmDemod(double rate, bool equalizer = true);

    void reset();                       // clears the timing, equaliser and buffers; keeps the rate and the equaliser setting
    void setEqualizer(bool on);         // off: the equaliser taps are frozen at the identity (matched filter and timing still run)
    // Appends the dibits decoded from x[0..n) to out. The first couple of symbols after a reset are not output.
    void process(const std::complex<float>* x, size_t n, std::vector<uint8_t>& out);

private:
    struct Sym {                        // one equalised symbol: its taps' input window, output and decided dibit
        std::complex<float> x[11];
        std::complex<float> y;
        uint8_t d;
    };

    double rate_, ts_, half_;           // samples per symbol, samples per half symbol
    bool eq_;
    int H_;                             // matched filter half length in samples
    std::vector<double> g_;             // matched RRC taps, normalised so that a symbol comes out at unit amplitude
    std::vector<std::complex<float>> xb_;   // input buffer
    int64_t xBase_ = 0, mfNext_ = 0;        // absolute index of xb_[0], and the next matched output index
    std::vector<std::complex<float>> mf_;   // matched filter output
    int64_t mfBase_ = 0;
    std::vector<std::complex<float>> h_;    // half-symbol samples (even index: symbol instant, odd: midpoint)
    int64_t hBase_ = 0, hNext_ = 0;
    double pos_ = 0;                        // matched output position of the next half-symbol sample
    double integ_ = 0, w_ = 0;              // Gardner loop: integrator and the current correction (samples per half symbol)
    std::complex<float> w_eq_[11];          // equaliser taps (half-symbol spacing, centre at index 5)
    std::vector<Sym> hist_;                 // the last 24 equalised symbols (the frame sync length), for training
    float errAvg_ = 0.f;                    // running average of the decision error power
    int badRun_ = 0;                        // symbols in a row with errAvg_ above 0.5 (the taps are reset at 200)
    std::complex<float> prevY_{1.f, 0.f}, prevTarget_{1.f, 0.f};
    bool havePrev_ = false;

    void pump(std::vector<uint8_t>& out);
    std::complex<float> interp(double p) const;
    void lms(const std::complex<float>* x, std::complex<float> err);
    void resetTaps();
    void train();
    void trim();
};

} // namespace dect2
