// CMMB (GY/T 220.1-2006): the physical layer front end. The transform of 5.7, the beacon of 4.3.2
// and the soft demapper of 5.4.
#pragma once
#include "dect2/cmmb/cmmb_defs.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace dect2::cmmb {

// The 4096 point transform of 5.7 and its inverse.
class Fft {
public:
    void forward(const cf32* in, cf32* out);   // in: 4096 values, out: 4096 values
    void inverse(const cf32* in, cf32* out);   // scaled by 1/4096
private:
    // The twiddle tables; shared between the copies of the object, built once.
    std::shared_ptr<const struct FftData> data_;
};

// The beacon of 4.3.2: the transmitter identification signal and the two sync signals.
//
// The sync signal is a pseudo random sequence on 2048 carriers, 4.8828125 kHz apart, and the slot
// carries it twice. The receiver finds it by correlating the spectrum of the incoming samples with
// the expected sync spectrum, which gives the carrier offset as well.
class Sync {
public:
    struct Lock {
        bool locked = false;
        double carrierOffsetHz = 0;   // the carrier offset of the signal
        double timingOffset = 0;      // in samples, the position of the slot start inside the block
        int slotNumber = -1;           // from the transmission indication information, -1 when unknown
    };
    // Looks for the beacon in `samples` (which hold one slot, 250000 samples at 10 MHz). Fills the
    // start of every OFDM symbol of the slot and the start of the slot itself.
    bool find(const cf32* samples, size_t count, double sampleRate, std::vector<int>& symbolStart, int& slotStart);
private:
    // The expected sync waveform and the buffers of the correlation.
    std::shared_ptr<struct SyncState> state_;
};

// The receiver front end: brings the input down to 10 MHz, removes the carrier offset and keeps the
// timing.
class FrontEnd {
public:
    void configure(double inputRateHz);
    void reset();
    // The scrambler option of 5.6 that the front end divides out: 0 (the control logical channel)
    // until it is told otherwise.
    void setScramblerOption(int option);
    // Feeds samples and writes the carriers of the slot: for every OFDM symbol the 3076 valid
    // carriers in the order of 5.5, descrambled, the pilots in place. `symbols` holds 53 * 3076
    // values, `pilotBits` the 16 bits of the transmission indication information of the slot.
    void process(const cf32* samples, size_t count, std::vector<cf32>& symbols, std::vector<uint8_t>& pilotBits);
private:
    // The resampler, the frequency and timing loops, the channel estimate and the slot buffer.
    std::shared_ptr<struct FrontEndState> state_;
};

// The soft demapper of 5.4: the constellation symbols into the log likelihood ratios of the bits.
// `llr` gets bitsPerSymbol(mod) values per symbol; a positive value means a zero bit.
void demodulate(Modulation m, const cf32* symbols, size_t count, float noiseVariance, float* llr);

} // namespace dect2::cmmb
