#pragma once
// 3GPP NB-IoT / NB-NTN broadcast channel (NPBCH) coding, shared by the Thuraya receiver (which finds NB-NTN carriers on Thuraya-4) and
// its test signal. 36.212 clauses 5.1.1 (CRC16), 5.1.3.1 (tail-biting convolutional code), 5.1.4.2 (rate matching), 6.4.1 (BCH: 34 bits,
// 640 ms); 36.211 clauses 7.2 (Gold sequence), 10.2.4 (NPBCH: 1600 bits, 8 blocks of 100 QPSK symbols in subframe 0) and 10.2.6 (NRS);
// 36.331 MasterInformationBlock-NB.
#include <array>
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::nbiot {

// c(n), n = 0 .. len-1, of the length-31 Gold sequence (36.211 clause 7.2, Nc = 1600)
std::vector<uint8_t> gold(uint32_t cinit, int len);

// resource element (l = 0 .. 13 in subframe 0, k = 0 .. 11) carries NPBCH data: l >= 3 and not a reference signal (CRS ports 0 - 3 and NRS
// ports 2000 / 2001 are assumed present; all of them fall on k mod 3 == cellId mod 3 in symbols 4 - 8 and 11 - 13). 100 per subframe.
bool npbchDataRe(int l, int k, int cellId);

// the narrowband reference signal of antenna port 2000 in subframe 0: present at (l, k)? Its value then.
bool nrsRe(int l, int k, int cellId);
std::complex<float> nrsValue(int l, int k, int cellId);

// the per-frame phase pattern theta_f(i), i = 0 .. 99, for radio frame nf (36.211 clause 10.2.4.4): 1, -1, j or -j
std::array<std::complex<float>, 100> npbchTheta(int cellId, int nf);

// 34 MIB-NB bits + CRC16 (masked for 1 or 2 antenna ports) -> 1600 rate-matched bits (before scrambling)
std::vector<uint8_t> npbchEncode(const std::vector<uint8_t>& mib34, int ports);

// soft[i] > 0: bit i (of 1600, descrambled) more likely 0; 0 = nothing known. On success the 34 bits, the antenna ports from the CRC mask
// and the share of the 1600 hard decisions that agree with the re-encoded block.
bool npbchDecode(const std::vector<float>& soft, std::vector<uint8_t>& mib34, int& ports, float& agree);

struct MibNb {
    int sfnMsb = 0, hsfnLsb = 0, sib1Sched = 0, valueTag = 0;
    bool abEnabled = false, addSib1 = false;
    int opMode = 0;     // 0 in-band same PCI, 1 in-band different PCI, 2 guard band, 3 standalone
    int opInfo = 0;     // the 5 bits of that choice
    int spare = 0;      // 10 bits (Release 15); not zero = a later release's field
};
MibNb parseMibNb(const std::vector<uint8_t>& b34);
std::vector<uint8_t> buildMibNb(const MibNb& m);
std::string mibNbText(const MibNb& m);

}  // namespace dect2::nbiot
