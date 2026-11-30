// CMMB (GY/T 220.1-2006): the receiver's forward error correction. The carriers of a slot in, the
// transport stream packets out: de-interleave the bits, soft demap, LDPC, RS, de-interleave the
// bytes. The decoding runs on worker threads; the results come back in order through poll().
#pragma once
#include "dect2/cmmb/cmmb_defs.h"
#include "dect2/cmmb/cmmb_ldpc.h"
#include "dect2/cmmb/cmmb_tx.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>
#include <atomic>
#include <utility>

namespace dect2::cmmb {

extern std::vector<int> gErrHist[2];   // TEMPORARY diagnostic
extern uint64_t gSlotsDropped;   // TEMPORARY
extern std::vector<int> gRawOnes;   // TEMPORARY: the ones of the raw decision
extern std::vector<int> gDecOnes;   // TEMPORARY: the ones of the decoded codeword
extern std::vector<std::vector<int>> gSlotOnes;   // TEMPORARY: the ones of the raw decision per codeword
extern std::vector<std::pair<int,int>> gSlotErr;   // TEMPORARY
extern std::atomic<uint64_t> gSlotSeq;   // TEMPORARY
extern std::vector<int> gCodeSyn;   // TEMPORARY: the syndrome of the raw decision of every codeword
extern std::vector<int> gCodeCw;    // TEMPORARY: the index of the codeword inside its slot
extern std::mutex gDiagMu;   // TEMPORARY
extern std::vector<std::vector<int>> gSlotMatrix;   // TEMPORARY: the syndrome per slot and codeword
extern std::vector<std::vector<int>> gSlotErrMatrix;   // TEMPORARY: the bit errors per slot and codeword

class Chain {
public:
    struct Stats {
        uint64_t codewordsOk = 0, codewordsBad = 0, codewordsDropped = 0;
        uint64_t slotsDropped = 0;   // whole slots the workers were too slow for (each loses a two-slot interleaver block)
        uint64_t rsBlocksOk = 0, rsBlocksBad = 0;
        uint64_t packets = 0;        // the transport stream packets delivered
        uint64_t bytes = 0;
        int iterations = 0;          // the LDPC iterations of the last codeword
    };
    Chain(const TxConfig& cfg, int workers);
    ~Chain();
    // The carriers of one slot: 53 * 3076 of them, descrambled, in the order of the valid carriers.
    void pushSlot(const cf32* carriers, size_t count);
    // The finished packets, in order. cb(packets, count, seconds of signal they stand for).
    using PacketCb = std::function<void(const uint8_t* packets, size_t count, double seconds)>;
    void poll(const PacketCb& cb);
    void flush(const PacketCb& cb);
    Stats stats() const;
    // An offline source (file, test, tool): pushSlot waits for queue space instead of dropping the oldest slot.
    // Not for live input, where dropping on overload keeps the stream real time. Takes effect at once.
    void setBlocking(bool on);
    // Test hook: holds the workers before they take the next slot, so an overload is exact. The workers
    // check one atomic flag per wait; nothing else changes when it is off.
    void pauseWorkerForTest(bool on);

private:
    // The configuration, the worker threads, their queues and the counters.
    std::shared_ptr<struct ChainState> state_;
};

} // namespace dect2::cmmb
