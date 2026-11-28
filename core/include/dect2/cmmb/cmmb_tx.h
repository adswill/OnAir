// CMMB (GY/T 220.1-2006): the transmitter model. Transport stream packets -> RS and byte interleaving
// -> LDPC -> bit interleaving -> constellation mapping -> the carriers of the slot -> scrambling ->
// OFDM modulation -> the beacon and the 53 symbols of the slot. Nothing is transmitted; the samples
// only exist in the test signal and in the tests.
#pragma once
#include "dect2/cmmb/cmmb_defs.h"
#include "dect2/cmmb/cmmb_ldpc.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace dect2::cmmb {

// The configuration of the physical layer is TxConfig, in cmmb_defs.h: the transmitter and the
// receiver share it.

// Builds the signal of one slot: the beacon and the 53 OFDM symbols, at 10 MHz.
class FrameTx {
public:
    using TsSource = std::function<void(uint8_t*)>;   // fills one 188 byte transport stream packet
    FrameTx(const TxConfig& cfg, TsSource ts);
    // Writes the samples of the next slot: 250000 of them.
    void nextSlot(cf32* out);
    // The 53 * 3076 valid carriers of the last slot, before the scrambler, in the order of the valid
    // carriers. The scattered pilots carry 1+0j, the continuous pilots their BPSK value.
    const std::vector<cf32>& lastCarriers() const;
    const TxConfig& config() const { return cfg_; }
private:
    TxConfig cfg_;
    TsSource ts_;
    // The byte and bit interleavers, the LDPC code, the payload buffer and the carriers of the slot.
    std::shared_ptr<struct FrameTxState> state_;
};

} // namespace dect2::cmmb
