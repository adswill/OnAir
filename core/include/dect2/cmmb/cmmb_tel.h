// CMMB (GY/T 220.1-2006): what the receiver reports.
#pragma once
#include "dect2/common/ring.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::cmmb {

struct Telemetry {
    // the first block is the same for every mode
    uint64_t seq = 0;
    int state = 0;              // 0 no lock, 1 locked, 2 decoding
    double cfoHz = 0;
    double snrDb = 0;
    bool dataValid = false;
    uint64_t blocksOk = 0, blocksBad = 0;
    uint64_t blocksDropped = 0;   // LDPC codewords skipped (decoder behind)
    // and then the fields of the mode
    bool locked = false;
    int slotNumber = -1;
    int modulation = -1;        // 0 BPSK, 1 QPSK, 2 16QAM
    int rate = -1;              // 0 = 1/2, 1 = 3/4
    int rsCode = -1;
    double merDb = 0;
    int ldpcIterations = 0;
    uint64_t packets = 0;
    uint64_t rsErrors = 0;
    double netMbps = 0;
    int scramblerOption = 0;
    uint64_t mfIdMask = 0;        // bit i set when MF_ID i was seen
    std::vector<cf32> cells;     // equalised data carriers of the last slot (at most 2048, unit power)
};

inline std::string cmmbSummary(const Telemetry& t) {
    if (!t.locked) return "no lock";
    std::string s = "CMMB";
    static const char* mods[] = {"BPSK", "QPSK", "16QAM"};
    if (t.modulation >= 0 && t.modulation < 3) s += std::string(" ") + mods[t.modulation];
    s += t.rate == 0 ? " 1/2" : " 3/4";
    if (t.slotNumber >= 0) s += "  slot " + std::to_string(t.slotNumber);
    if (t.dataValid) s += "  locked";
    else s += "  decoding";
    return s;
}

} // namespace dect2::cmmb
