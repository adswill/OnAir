// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// One tracking channel: carrier and code loops, C/N0, bit synchronisation and the framing of the navigation message.
// A channel reads whole code periods from its band's buffer; every epoch it updates the loops. The message layer is the LNAV of GPS and QZSS (50 bps,
// 20 code periods a bit), the SBAS messages (500 symbols a second, two code periods a symbol, Viterbi decoding) or the Galileo I/NAV of E1-B
// (one symbol per 4 ms code period, page parts found by their sync pattern), the BeiDou D1 (50 bps under the 20 bit NH code) and D2 (500 bps) subframes,
// or the GLONASS strings (10 ms symbols, strings of 2 s found by their time mark).
#pragma once
#include "gnss_front.h"
#include "gnss_nav.h"
#include "gnss_tel.h"
#include <cstdint>
#include <deque>
#include <vector>

namespace dect2 {

// The static description of a signal that a channel tracks
struct GnssSignalSpec {
    int sys = 0;
    double chipRate = 1.023e6;
    int codeLen = 1023;
    double rfHz = 1575.42e6;      // carrier of this signal (for the code-carrier aiding ratio)
    double fsOut = 4.096e6;       // the band's rate
    int halfSpacing = 2;          // samples between prompt and early (and late)
    double halfSpacingChips = 0;  // > 0: early and late this many chips either side of the prompt, replicas averaged over their window (any rate, e.g. 0.1); 0: halfSpacing samples
    int msg = 0;                  // the message layer: GnssMsgLnav, GnssMsgSbas or GnssMsgInav
    double epochS = 1e-3;         // one code period, seconds (codeLen / chipRate)
};
enum { GnssMsgLnav = 0, GnssMsgSbas = 1, GnssMsgInav = 2, GnssMsgBdsD1 = 3, GnssMsgBdsD2 = 4, GnssMsgGlo = 5 };
// The code replica for the sample windows of one epoch: out[n] is the mean of the periodic chip sequence over the window of one sample (rc chips
// wide, rc < 1) centred at phi + n * rc + shiftChips. Unlike a point sample, a fractional shift changes it at any sample rate.
void gnssFractionalReplica(const float* chips, int L, double phi, double rc, int N, double shiftChips, float* out);

struct GnssSubframeEvent {
    int kind = GnssMsgLnav;       // what this is: an LNAV subframe, an SBAS message or an I/NAV word
    int sbasType = -1;            // SBAS: the message type
    uint8_t word[128] = {};       // I/NAV: the 128 bit word of a page with a good CRC
    uint8_t nma8 = 0;             // I/NAV: the first 8 bits of the 40-bit OSNMA field (the NMA header of page 0)
    int osnmaPage = -1;           // page 0..14 of the I/NAV sub-frame (30 s), -1 until the time of week is known
    uint8_t sar[22] = {};         // I/NAV: the SAR field of the odd part (OS SIS ICD Table 60)
    uint8_t bits[300] = {};       // BeiDou: the information bits of the subframe (ICD numbering, after the BCH correction); GLONASS: the 85 bits of a string
    LnavSubframe sf;
    double towStart = 0;          // time of week of the first bit of the subframe, from its handover word (I/NAV: of the page, -1 when the word has none)
    int64_t startEpoch = 0;
};

class GnssTracker {
public:
    int sys = 0, prn = 0, fcn = 0;
    int band = 0;                 // the receiver's band this channel reads (set by the receiver)
    // Start tracking at band sample `idx` (the leading edge of the sample) where the code phase is `phase` chips, with this Doppler estimate.
    void start(const GnssSignalSpec& spec, const uint8_t* chips, int prn, double dopplerHz, int64_t idx, double phase);
    // The code rate error the code loop starts with (chips per second on top of the carrier aiding), e.g. a sample clock error measured on other channels
    void setCodeRateHint(double chipsPerSec) { dllInt_ = dllRate_ = chipsPerSec; }
    // That error as the loop holds it now
    double codeRateCorrection() const { return dllInt_; }
    // Process one code period if the band has the samples. Returns false when it has not.
    bool step(const GnssBand& band);
    int64_t position() const { return pos_; }          // the next band sample this channel needs
    // ---- state
    int state() const;                                  // GnssChState without the ephemeris level (the receiver adds that)
    bool lost() const { return lost_; }
    bool carrierLocked() const { return locked_; }
    bool bitSynced() const { return bitSync_; }
    bool frameSynced() const { return frameSync_; }
    bool timeValid() const { return timeValid_; }
    float cn0() const { return (float)cn0Db_; }
    double dopplerHz() const { return fcar_; }
    double codePhase() const { return phi_; }
    double lockSeconds() const { return (double)locked_epochs_ * spec.epochS; }
    uint32_t framesOk() const { return framesOk_; }
    uint32_t framesBad() const { return framesBad_; }
    uint64_t epochs() const { return ecount_; }
    // subframes decoded since the last call
    std::vector<GnssSubframeEvent>& events() { return events_; }
    // The GPS time of week of the transmission of the code epoch that began at receive time tRx (seconds of the band's clock); false when no time is known
    // yet or tRx is outside the recent epochs. The transmit time is the satellite's own clock reading.
    bool transmitTime(double tRx, double* tow) const;
    // The carrier at receive time tRx: whole and fractional cycles of the replica's carrier since this channel started (the integral of the frequency
    // the loop used, never wrapped). Its CHANGE between two instants is the change of range in wavelengths, far quieter than the code's; the value
    // itself means nothing. False when tRx is outside the recent epochs.
    bool carrierCycles(double tRx, double* cycles) const;
    // the latest epoch: its receive time; so the receiver can tell when a measurement instant is covered
    double latestEpochTime() const { return lastEpochT_; }
    // the last prompt values, the carrier phase error and the early-late discriminator for the interface
    const std::deque<std::pair<float, float>>& scatter() const { return scatter_; }
    const std::vector<float>& cn0History() const { return cn0Hist_; }
    // Doppler change per second (from the carrier loop's integrator), for the velocity solution
    double carrierRate() const { return 0; }
    bool wasPullInTimeout() const { return pullInTimeout_; }
    const char* lostReason() const { return lostWhy_; }   // why lost() turned true, for the log
    bool takePhaseDrop() { const bool d = phaseDrop_; phaseDrop_ = false; return d; }   // the phase lock dropped (pulling in again) since the last call
    int framesSinceSync() const { return framesSinceSync_; }
    int falseLocks() const { return falseLocks_; }
    double codeFrequencyHz() const { return codeHz_; }
    GnssSignalSpec spec;
private:
    void epoch(const GnssBand& band, int N, double tStart);
    void bitLayer(float I);
    void pushBit(int bit);
    void trySubframe();
    void sbasLayer(float I);
    void inavLayer(float I);
    void inavPart(int64_t p);
    void bdsLayer(float I);
    void bdsTrySubframe();
    void gloLayer(float I);
    void gloTry();
    void gloString(int64_t startSym);
    std::deque<float> gsym_;           // GLONASS 10 ms symbols, absolute number gsymBase_ + index (symbol k starts at epoch firstBitEpoch_ + 10 k)
    int64_t gsymBase_ = 0;
    int64_t gloNextTm_ = -1;           // the symbol that ends the next time mark when synchronised
    int gloTmMiss_ = 0;
    double gloPendT0_ = 0;            // the time string 1 gave, until the next string confirms it
    bool gloPend_ = false;
    float nhRing_[20] = {};
    double nhAcc_[20] = {}, nhAlt_[20] = {};
    int nhFill_ = 0;
    int bdsInv_ = 0;
    // SBAS symbols
    std::vector<float> sym_;          // soft symbols (two epochs each)
    int64_t symBase_ = 0;             // absolute symbol number of sym_[0]
    int64_t symCount_ = 0;
    int64_t lastWindowAt_ = 0;
    int pairOffset_ = -1;             // which symbol starts a bit pair (0/1 of the absolute numbering), -1 not known
    int64_t lastMsgSym_ = -1;         // absolute symbol of the start of the last message decoded
    double symAcc_ = 0;
    double pairAmp_[2] = {0, 0};
    float prevIsym_ = 0;
    bool havePrevI_ = false;
    int symHalf_ = 0;
    // I/NAV symbols: one per epoch, absolute number = epoch count
    std::deque<float> isym_;
    int64_t isymBase_ = 0;
    int64_t nextPart_ = -1;           // epoch of the next page part when synchronised
    int inavPol_ = 1;
    int syncMiss_ = 0;
    uint8_t evenBits_[120] = {};
    int64_t evenAt_ = -1;
    int inavNoSync_ = 0, inavTry_ = 0;
    double inavBase_ = 0;
    // code and carrier
    std::vector<float> chips_;
    double phi_ = 0;              // code phase in chips at the leading edge of sample pos_
    double fcar_ = 0;             // carrier frequency in the band, Hz
    double fcar0_ = 0;            // the Doppler it started with
    double theta_ = 0;            // carrier phase in cycles at the leading edge of sample pos_
    int64_t pos_ = 0;
    // loops
    bool locked_ = false;
    bool lost_ = false;
    bool pullInTimeout_ = false;
    const char* lostWhy_ = "";
    bool phaseDrop_ = false;
    double pllInt_ = 0, pllF0_ = 0;
    double flSum_ = 0, flDiff_ = 0;   // the false lock check
    int falseLocks_ = 0;
    double dllInt_ = 0, dllRate_ = 0;   // code loop: integrator and the rate correction on top of the carrier aiding, chips/s
    double prevI_ = 0, prevQ_ = 0;
    bool havePrev_ = false;
    double fllErr_ = 0;           // EMA of the frequency error, Hz
    uint64_t ecount_ = 0;
    uint64_t locked_epochs_ = 0;
    uint64_t pullEpochs_ = 0;
    double lockIdx_ = 0;          // EMA of the phase lock indicator
    double m2_ = 0, m4_ = 0;
    int cnInit_ = 0;
    double cn0Db_ = 0, cnSmooth_ = 0;
    int lowCn0Epochs_ = 0, lowLockEpochs_ = 0;
    double lastEpochT_ = 0;
    // scratch
    std::vector<float> rep_;
    // bit layer
    int hist_[20] = {};
    int prevSign_ = 0;
    uint64_t syncEpoch_ = 0;
    bool bitSync_ = false;
    int syncPhase_ = 0;
    int bitHistTotal_ = 0;
    double bitAcc_ = 0;
    int bitCount_ = 0;
    int64_t firstBitEpoch_ = 0;
    int64_t bitsPushed_ = 0;
    std::vector<uint8_t> bits_;       // the most recent hard bits
    int64_t bitsBase_ = 0;            // absolute bit number of bits_[0]
    bool frameSync_ = false;
    int64_t lastSubframeBit_ = 0;
    int framesSinceSync_ = 0;
    int badInRow_ = 0;
    uint32_t framesOk_ = 0, framesBad_ = 0;
    bool timeValid_ = false;
    double towAtEpoch0_ = 0;          // GPS time of week (satellite clock) of epoch number 0, so epoch k began at towAtEpoch0_ + k * 1 ms
    std::vector<GnssSubframeEvent> events_;
    // history of the epoch start times (receive time seconds), for the transmit-time lookup
    std::deque<double> epochT_;       // the last 256
    std::deque<double> epochCyc_;     // the carrier (cycles since the start, not wrapped) at each of those epoch starts
    double cycles_ = 0;               // the carrier in cycles since the start at the leading edge of sample pos_, not wrapped
    uint64_t epochTFirst_ = 0;        // epoch number of epochT_.front()
    std::deque<std::pair<float, float>> scatter_;
    std::vector<float> cn0Hist_;
    uint64_t lastHistEpoch_ = 0;
    double codeHz_ = 0;
};

} // namespace dect2
