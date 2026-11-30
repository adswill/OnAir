// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Mode Builder: a decoder built from a description instead of code. A mode definition (JSON, docs/MODE-BUILDER.md, the same format the
// Signal Lab writes) gives the modulation, line code, sync word, frame length, scrambler, FEC, interleaver, CRC, fields and a display
// template; Receiver builds its pipeline from it and turns IQ into decoded frames, and generate() makes a test signal from the same
// definition (round trip tests, the "Generate test signal" button). Library dect2_modebuilder, no app dependencies.
#pragma once
#include <complex>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dect2::modebuilder {

using cf = std::complex<float>;
constexpr int kFormatVersion = 1;

enum class Mod { OOK, ASK, FSK, GFSK, GMSK, PSK, OFDM };   // OFDM: basic OFDM block (training symbols, pilots, BPSK / QPSK per subcarrier)
enum class Pulse { None, Rrc, Rc, Gaussian };
enum class Line { NRZ, NRZI, Manchester, ManchesterThomas, DiffManchester, Miller, B4B5, B8B10 };
enum class Polarity { Normal, Inverted, Auto };
enum class Scrambler { None, Additive, Multiplicative };
enum class LenMode { Fixed, LengthField, EndFlag };
enum class Fec { None, Repetition, Hamming, Convolutional, ReedSolomon };
enum class FieldType { Uint, Int, Bool, Enum, Bitflags, Ascii, Bcd, Float32, Lat, Lon, Hex };
enum class CrcKind { None, Crc, Sum8, Xor8 };
enum class PayloadKind { None, Text, Hex };   // a payload the user types: sent in every generated frame, shown on receive

const char* modName(Mod m);
const char* lineName(Line l);
const char* fecName(Fec f);
const char* fieldTypeName(FieldType t);

struct BitPattern {
    uint64_t value = 0;            // right-aligned: the last bit sent is bit 0
    int bits = 0;
    std::vector<uint8_t> toBits() const;   // first bit sent first
};

struct CrcModel {
    std::string name;              // preset name or "" (custom)
    int width = 16;
    uint32_t poly = 0x1021, init = 0xFFFF, xorout = 0;
    bool refin = false, refout = false;
};
// the named models (CRC-8, CRC-16/CCITT-FALSE, CRC-16/IBM, CRC-32 ...); false when the name is not known (case does not matter)
bool crcPreset(const std::string& name, CrcModel& out);
std::vector<std::string> crcPresetNames();
uint32_t crcCompute(const CrcModel& m, const uint8_t* d, size_t n);

struct Field {
    std::string name;
    int offsetBits = 0, widthBits = 8;
    FieldType type = FieldType::Uint;
    bool little = false;
    double scale = 1, offset = 0;
    std::string units, format;     // format: "" / "dec", "hex", or "%.2f"
    std::vector<std::pair<int64_t, std::string>> enumTable;
    std::vector<std::pair<int, std::string>> flags;
};

struct DisplayRule {
    std::string whenField;         // "" always
    double equals = 0;
    std::string tmpl;
};

struct Definition {
    int version = kFormatVersion;
    std::string id, name, description;
    double freqMhz = 433.92, sampleRate = 250000;
    // modulation
    Mod mod = Mod::FSK;
    int order = 2;
    double symbolRate = 0, deviationHz = 0, bt = 0.5, offsetHz = 0;
    bool differential = false, gray = true;
    std::vector<int> symbolMap;    // empty: natural or Gray
    // filter
    double bandwidthHz = 0;        // 0: automatic
    Pulse pulse = Pulse::None;
    bool pulseSet = false;
    double rolloff = 0.35;
    // line code, bits
    Line line = Line::NRZ;
    int nrziToggleOn = 0;          // NRZI: the bit value that changes the level (0 HDLC, 1 NRZ-M / "Differential")
    Polarity polarity = Polarity::Auto;
    bool lsbFirst = false;
    BitPattern preamble, sync;
    int syncMaxErrors = 0;
    double squelchDb = 6;          // 0: always open
    // scrambler
    Scrambler scrambler = Scrambler::None;
    std::vector<int> taps;
    uint32_t seed = 0xFFFFFFFFu;
    // frame length
    LenMode lenMode = LenMode::Fixed;
    int fixedBytes = 8;
    int lenOffsetBits = 0, lenWidthBits = 8, lenAdjust = 0, minBytes = 1, maxBytes = 255;
    double lenMultiplier = 1;
    BitPattern flag;
    bool bitStuffing = false;
    // FEC
    Fec fec = Fec::None;
    int repN = 3;
    int hamN = 7, hamK = 4;
    bool hamExtended = false;
    int convK = 7;
    std::vector<uint32_t> convPolys{0x79, 0x5B};
    bool convTail = true;
    int rsN = 255, rsK = 223, rsM = 8, rsFcr = 0, rsPrim = 1;
    uint32_t rsPoly = 0x11D;
    // interleaver
    int ilRows = 0, ilCols = 0;
    // check value
    CrcKind crcKind = CrcKind::None;
    CrcModel crc;
    int crcFrom = 0;
    int crcTo = 0;                 // 0: up to the CRC; > 0 a byte index (exclusive); < 0 bytes before the CRC
    bool crcToSet = false;
    int crcPosition = -1;          // -1: at the end
    bool crcLittle = false;
    bool showBadFrames = false;
    // Walsh coding: k bits -> one of 2^k Walsh-Hadamard code words of 2^k chips (2..6; 0 = off). After the scrambler, before the line code.
    int walshK = 0;
    // cyclic framing: a frame (sync word + coded body, padded) repeats every cycleSymbols symbols; the receiver keeps sync across cycles
    // (flywheel: a damaged sync word at the expected place is accepted, and up to flywheelMisses missed cycles are skipped). 0 = off.
    int cycleSymbols = 0;
    int flywheelMisses = 3;
    // custom payload: typed text or hex, placed at payloadOffset bytes of every generated frame (check value filled in)
    PayloadKind payloadKind = PayloadKind::None;
    std::string payloadData;
    int payloadOffset = 0;
    // OFDM (mod == OFDM): symbolRate is the OFDM symbol rate, the sample rate of the block is symbolRate * (fft + cp); order 2 = BPSK, 4 = QPSK per subcarrier
    int ofdmFft = 64, ofdmCp = 16, ofdmUsed = 48, ofdmPilotEvery = 6;
    int ofdmCarrierDelay = 0;      // symbols of carrier-off lead-in (TX key-up delay) before each OFDM block; 0 = none
    // fields and display
    std::vector<Field> fields;
    std::vector<DisplayRule> display;

    // derived
    int levels() const;            // M
    int bitsPerSymbol() const;
    double deviation() const;      // effective deviation of the outer tones
    double bandwidth() const;      // effective channel filter width
    Pulse pulseShape() const;
    int crcBytes() const;          // bytes the check value takes in the frame (0: none)
    int longestFrameBytes() const;
    std::vector<uint8_t> payloadBytes() const;   // the typed payload as bytes (hex: invalid digits are skipped)
    double ofdmSampleRate() const;               // symbolRate * (fft + cp)
    int ofdmDataCarriers() const;                // used carriers that are not pilots
    int ofdmBitsPerSymbol() const;               // data bits in one OFDM symbol
};

struct Issue {
    bool error = true;
    std::string where;             // "modulation.symbol_rate", "line 7", ""
    std::string msg;
    std::string text() const { return where.empty() ? msg : where + ": " + msg; }
};
struct ParseResult {
    bool ok = false;               // no errors (there may be warnings)
    Definition def;
    std::vector<Issue> issues;
};
ParseResult parseDefinition(const std::string& json);
std::vector<Issue> validate(const Definition& d);
int minCycleSymbols(const Definition& d);           // shortest cycle length the framing accepts (0: cyclic framing does not apply)
double rrcTap(double t, double beta, bool root);    // raised / root raised cosine impulse response at t symbol periods (the generator's taps)   // the checks of meaning (parseDefinition runs them too)
std::string toJson(const Definition& d);            // pretty, keys in the order of the documentation
std::string makeId(const std::string& name);        // "OOK 433 sensor" -> "ook-433-sensor"
bool parsePattern(const std::string& text, int bits, BitPattern& out, std::string& err);   // "0x2DD4", "0b1011", "1011"; bits 0: from the text
std::string patternText(const BitPattern& p);       // hex when the length is a multiple of 4, else bits

// ---------------------------------------------------------------- the stages (also used by the tests)
namespace stage {
std::vector<uint8_t> bytesToBits(const std::vector<uint8_t>& bytes, bool lsbFirst);
std::vector<uint8_t> bitsToBytes(const std::vector<uint8_t>& bits, bool lsbFirst);   // whole bytes only
std::vector<uint8_t> lineEncode(const std::vector<uint8_t>& bits, Line l, int nrziToggleOn);
// decodes chips from phase on; pos[i] is the chip index where decoded bit i starts; errors counts invalid code words
std::vector<uint8_t> lineDecode(const std::vector<uint8_t>& chips, Line l, int nrziToggleOn, int phase, std::vector<int>* pos, int* errors);
int linePhases(Line l);            // the alignments a decoder has to try: 1, 2, 5 or 10
double lineExpansion(Line l);      // chips per bit
void scramble(std::vector<uint8_t>& bits, const Definition& d, bool encode);
void interleave(std::vector<uint8_t>& bits, int rows, int cols, bool forward);
size_t codedBits(const Definition& d, size_t dataBits);
// Walsh coding: bits (padded with zeros to a multiple of k) -> 2^k chips per k bits; decode = the largest fast Walsh transform output
std::vector<uint8_t> walshEncode(const std::vector<uint8_t>& bits, int k);
std::vector<uint8_t> walshDecode(const std::vector<uint8_t>& chips, int k, size_t nBits);
size_t chipBits(const Definition& d, size_t codedBits);   // channel bits after the Walsh stage (= codedBits when it is off)
// the coded body of a frame as sent after the sync word: FEC, interleaver, scrambler, Walsh (an end-flag frame: stuffing and flag)
std::vector<uint8_t> frameBody(const Definition& d, const std::vector<uint8_t>& frameBytes);
std::vector<uint8_t> fecEncode(const Definition& d, const std::vector<uint8_t>& dataBits);
// coded -> data bits (dataBits of them); corrected: bits or symbols fixed; false when a code word could not be corrected
bool fecDecode(const Definition& d, const std::vector<uint8_t>& coded, size_t dataBits, std::vector<uint8_t>& out, int& corrected);
std::vector<uint8_t> hdlcStuff(const std::vector<uint8_t>& bits);
}   // namespace stage

// Reed-Solomon over GF(2^m) (stage of the FEC, exposed for the tests). Code words are highest degree first: data then parity.
class ReedSolomon {
public:
    ReedSolomon(int m, uint32_t poly, int n, int k, int fcr, int prim);
    bool valid() const { return ok_; }
    std::vector<int> encode(const std::vector<int>& data) const;            // data.size() <= k (shortened), returns data + parity
    int decode(std::vector<int>& cw) const;                                 // in place, cw.size() = data + n - k; corrected symbols, -1 failure
private:
    int n_, k_, fcr_, prim_, nn_;
    bool ok_ = false;
    std::vector<int> exp_, log_, gen_;
    int mul(int a, int b) const;
};

// ---------------------------------------------------------------- frames
struct FieldValue {
    std::string name, text, units;
    double num = 0;                // the scaled value (numbers)
    int64_t raw = 0;
    bool numeric = false;
};
struct Frame {
    double timeSec = 0;            // from the first sample fed
    std::vector<uint8_t> bytes;    // the decoded frame (after the sync word), check value included
    bool hasCrc = false, crcOk = true;
    int syncErrors = 0;
    int fecCorrected = 0;
    bool fecFailed = false;
    std::string payload;           // the payload part of the frame as text (or hex), when the definition has a payload
    double snrDb = 0;
    std::vector<FieldValue> fields;
    std::string display;
    bool good() const { return crcOk && !fecFailed; }
};
// the fields and the display line of a decoded frame (bytes, hasCrc, crcOk filled in)
void interpretFrame(const Definition& d, Frame& f);
// check value of frame bytes: present = the definition has one, ok = it matches
void checkCrc(const Definition& d, const std::vector<uint8_t>& bytes, bool& present, bool& ok);
// writes the check value into the frame (generator)
void fillCrc(const Definition& d, std::vector<uint8_t>& bytes);
// decode the frame that starts at the first bit after the sync word; bits are line-decoded channel bits. usedBits: how many were taken.
bool decodeFrameBits(const Definition& d, const std::vector<uint8_t>& bits, size_t start, bool final, Frame& out, size_t& usedBits);

std::string framesCsv(const Definition& d, const std::vector<Frame>& frames);
std::string framesJson(const Definition& d, const std::vector<Frame>& frames);

// ---------------------------------------------------------------- receiver
struct RxStats {
    uint64_t symbols = 0, syncHits = 0, frames = 0, badFrames = 0;
    double snrDb = 0;              // of the last frame
    bool open = false;             // squelch
    double symbolRateHz = 0;       // the tracked clock
    double fs1 = 0;                // the working rate after decimation
};

// What the demodulator sees at the symbol times of the last ~2000 symbols while the squelch was open (the "Signal" view of the app).
// FSK / GFSK / GMSK: the discriminator output in Hz; OOK / ASK: the envelope after the matched filter; PSK: the constellation after
// carrier recovery. A level cluster counts only when the clusters are further apart than a single smooth blob can be split (separation >= 4).
struct SignalView {
    bool have = false;             // enough symbols (64) to say anything
    bool resolved = false;         // the level clusters (PSK: the points) are separate: separation >= 4
    Mod mod = Mod::FSK;
    int levels = 2;
    int clusters = 0;              // levels when resolved, else 0
    uint64_t samples = 0;          // symbols in the view
    // histogram (not PSK): 64 bins of the symbol-timed values, x in `unit`
    std::vector<float> hist;
    double histMin = 0, histMax = 1;
    const char* unit = "";         // "Hz" or "" (amplitude, 1 = full scale)
    std::vector<double> centres;           // measured level centres, ascending (empty until resolved)
    std::vector<double> thresholds;        // the slicer's decision thresholds now (same unit)
    std::vector<double> measuredThresholds;   // midpoints between the measured centres
    double separation = 0;         // distance of the closest clusters / their spread (PSK: ideal neighbour distance / spread per axis)
    double snrDb = 0;              // eye SNR from the cluster spread; PSK: Es/N0 from the EVM
    double ebn0Db = 0;             // PSK only
    bool hasEbn0 = false;
    double evmPct = 0;             // PSK
    double deviationHz = 0;        // FSK: measured deviation of the outer tones
    double offsetHz = 0;           // FSK / PSK: measured carrier offset still left after modulation.offset_hz
    std::vector<cf> points;        // PSK: the last symbol points, unit radius ideal
};

class Receiver {
public:
    explicit Receiver(const Definition& d);
    ~Receiver();
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;
    // input rate and an extra offset of the signal from the centre (added to modulation.offset_hz); resets everything
    void configure(double inputRate, double extraOffsetHz = 0);
    void feed(const cf* iq, size_t n);
    void flush();                  // end of the recording: decode what is left
    std::vector<Frame> take();     // frames since the last call
    RxStats stats() const;
    SignalView signalView() const;
    const Definition& definition() const;
private:
    struct Impl;
    struct OfdmImpl;               // Mod::OFDM: the block receiver (ofdm_rx.h)
    std::unique_ptr<Impl> p_;
    std::unique_ptr<OfdmImpl> o_;
};

// a whole recording at once
std::vector<Frame> decodeIq(const Definition& d, const std::vector<cf>& iq, double fs, double extraOffsetHz = 0, RxStats* stats = nullptr);

// ---------------------------------------------------------------- generator
struct GenOptions {
    double fs = 0;                 // 0: the definition's sample_rate
    double snrDb = 30;             // in the channel filter bandwidth; >= 200: no noise
    double cfoHz = 0;              // frequency error added to modulation.offset_hz
    double clockPpm = 0;           // transmitter symbol clock error
    double gapSymbols = 60;        // silence between frames (and before the first)
    double phase = 0.7;            // carrier phase at the start (radians)
    uint32_t seed = 1;
};
// a frame with random field contents, a valid length field and check value
std::vector<uint8_t> randomFrame(const Definition& d, uint32_t& rng);
// OFDM block (Mod::OFDM): two identical training symbols, then the data symbols; baseband at ofdmSampleRate()
std::vector<cf> ofdmFrame(const Definition& d, const std::vector<uint8_t>& frameBytes);
// on-air chips of one frame: preamble, sync word and the coded frame, line coded
std::vector<uint8_t> frameChips(const Definition& d, const std::vector<uint8_t>& frameBytes);
std::vector<cf> generate(const Definition& d, const std::vector<std::vector<uint8_t>>& frames, const GenOptions& o);
// the test signal of the built-in test source (#666): a few random frames at fs, noise free, to play over and over
std::vector<cf> synthLoop(const Definition& d, double fs, int frames = 8, uint32_t seed = 1);

// ---------------------------------------------------------------- library
struct Example { std::string file, text; };
const std::vector<Example>& examples();     // data/modes/*.json, compiled in
// the definitions saved in a folder (*.json), sorted by name; files that do not parse are listed with their error
struct Saved { std::string path, id, name, error; };
std::vector<Saved> listFolder(const std::string& dir);
bool saveDefinition(const std::string& dir, const Definition& d, const std::string& text, std::string& pathOut, std::string& err);
bool readText(const std::string& path, std::string& out, std::string& err);
bool writeText(const std::string& path, const std::string& text, std::string& err);

}   // namespace dect2::modebuilder
