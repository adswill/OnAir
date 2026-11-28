// CMMB (GY/T 220.1-2006): the test signal. The transmitter model (cmmb_tx.h) followed by the
// square-root raised cosine filter at any sample rate, an echo channel, a carrier and clock offset and
// noise. Nothing is transmitted.
//
// SynthConfig fields used: snrDb (carrier to noise, above 150 = no noise), cfoHz, sroPpm,
// echoDb / echoDelay (one post-echo: attenuation in dB, delay in samples of the output rate).
// SynthConfig::modeOpt: [0] modulation (0 BPSK, 1 QPSK, 2 16QAM), [1] code rate (0 = 1/2, 1 = 3/4),
// [2] RS code (0 = (240,240), 1 = (240,224), 2 = (240,192), 3 = (240,176)), [3] scrambler option,
// [4] payload (0 looping test-card programme, 1 numbered test packets (testPacketSource)),
// [5] transmitter identification sequence index.
#pragma once
#include "dect2/cmmb/cmmb_tx.h"
#include "dect2/engine/mode_synth.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace dect2 {
std::unique_ptr<ModeSynth> makeCmmbSynth(const SynthConfig& cfg, double sampleRate);   // nullptr below 8 Msps
std::unique_ptr<ModeSynth> makeCmmbSynth(const SynthConfig& cfg, double sampleRate, std::function<void(uint8_t*)> ts);
}

namespace dect2::cmmb {

struct SignalConfig {
    TxConfig tx;
    double rate = 10e6;          // the output sample rate, Hz
    double snrDb = 40;
    double cfoHz = 0;
    double sroPpm = 0;           // the receiver's clock runs this many ppm slow
    struct Echo { double attenuationDb; double delay; };   // the delay in output samples, negative: before the main path
    std::vector<Echo> echoes;
    float rms = 0.22f;           // the rms of the output samples (complex)
    uint32_t seed = 1;
};

class Signal {
public:
    Signal(const SignalConfig& cfg, FrameTx::TsSource ts);
    void generate(cf32* out, size_t n);
    const SignalConfig& config() const { return cfg_; }
private:
    SignalConfig cfg_;
    // The transmitter model, the filter and the noise generator.
    std::shared_ptr<struct SignalState> state_;
};

// Numbered test packets for the bit exact checks: PID 0x100, packet n carries n and a pseudo random
// fill derived from n and the seed.
std::function<void(uint8_t*)> testPacketSource(uint32_t seed);
// True when `pkt` is test packet number n of that seed; when n is not known the number found in the
// packet goes through *n.
bool checkTestPacket(const uint8_t* pkt, uint32_t seed, uint32_t* number);

} // namespace dect2::cmmb
