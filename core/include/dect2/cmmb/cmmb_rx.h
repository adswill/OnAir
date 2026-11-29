// CMMB (GY/T 220.1-2006): the receiver. The samples in, the transport stream packets out.
#pragma once
#include "dect2/cmmb/cmmb_defs.h"
#include "dect2/cmmb/cmmb_tel.h"
#include "dect2/engine/mode_tuning.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace dect2::cmmb {

class CmmbReceiver {
public:
    CmmbReceiver();
    ~CmmbReceiver();
    void configure(double inputRateHz, double bwMhz = 8);
    // The configuration the chain runs in. The 4.4 system information does not carry it, so it is
    // set from outside; the chain is rebuilt, the state is kept.
    void setConfig(const TxConfig& cfg);
    const TxConfig& config() const;
    bool ready() const;
    void reset();
    void feed(const cf32* x, size_t n);
    bool telemetry(Telemetry& out, uint64_t lastSeq);
    void setLogCallback(std::function<void(const std::string&)> cb);
    void setPacketCallback(std::function<void(const uint8_t* packets, size_t nPackets, double secs)> cb);
    void flush();
    void setDecoderThreads(int n);
    // An offline source (file, test, tool): when the decoders fall behind, wait for them instead of dropping slots. Not for live input.
    void setLossless(bool on);

private:
    // The front end, the chain, the telemetry and the callbacks.
    std::shared_ptr<struct ReceiverState> state_;
};

ModeTuning cmmbTuning();

} // namespace dect2::cmmb
