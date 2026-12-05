// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Transmit: the list of modes OnAir can send (see tx.h for the reasoning), their generators, and the TxSession that feeds a radio.
#include "dect2/common/thread_name.h"
#include "dect2/tx/tx.h"
#include "dect2/tx/tx_shape.h"
#include "dect2/tx/tx_control.h"
#include "dect2/common/timecompat.h"
#include "dect2/atsc/atsc_gen.h"
#include "dect2/engine/device_claims.h"
#include "dect2/tv/demo_ts.h"
#include "dect2/tv/ts_udp_in.h"
#include "dect2/tv/videogen.h"
#include "dect2/dtmb/dtmb_gen.h"
#include "dect2/dvbc/dvbc_rx.h"
#include "dect2/dvbc2/dvbc2_gen.h"
#include "dect2/dvbs/dvbs_gen.h"
#include "dect2/dvbt/dvbt.h"
#include "dect2/dvbt/dvbt_gen.h"
#include "dect2/dsp/exact_resampler.h"
#include "dect2/net/map_guard.h"
#include "dect2/dsp/dsp_compat.h"
#include "dect2/dsp/fftutil.h"
#include "dect2/isdbt/isdbt.h"
#include "dect2/hfdig/hfdig_freedv.h"
#include "dect2/hfdig/hfdig_gen.h"
#include "dect2/isdbt/isdbt_gen.h"
#include "dect2/m17/m17_codec2.h"
#include "dect2/kaal/kaal_txgen.h"
#include "dect2/kait/kait_txgen.h"
#include "dect2/kapp/kapp_txgen.h"
#include "dect2/kavb/kavb_txgen.h"
#include "dect2/kaws/kaws_txgen.h"
#include "dect2/esubghz/esubghz_gen.h"
#include "dect2/cp16/cp16_gen.h"
#include "dect2/mesh/meshcore_tx.h"
#include "dect2/winlink/wl_modem.h"
#include "dect2/kaft/kaft_txgen.h"
#include "dect2/nfc/nfc_tx.h"
#include "dect2/engine/mode_tuning.h"
#include "dect2/t2/t2.h"
#include "dect2/t2/t2gen.h"
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <vector>
#include "dect2/common/mathconst.h"
#ifndef _WIN32
#include <unistd.h>
#endif

namespace dect2 {

// ---------------------------------------------------------------- the list

namespace {
constexpr const char* kTrip = "tests/tx/test_tx.cpp";
constexpr const char* kUnv = "offered from the mode generator; engine round-trip not run in test_tx (unverified)";
constexpr const char* kOpt = "the mode's SynthConfig (see the mode's *_gen.h)";

TxModeSpec mk(const char* id, const char* name, int std, const char* gen, const char* opt, const char* trip,
              int variant = 0, double nom = 0, bool fixed = false, double minr = -1) {
    TxModeSpec m;
    m.id = id; m.name = name; m.stdMode = std; m.variant = variant;
    const ModeTuning* mt = modeTuning(std);
    m.nominalRateHz = nom > 0 ? nom : (mt ? mt->sampleRate : 2e6);
    m.fixedRate = fixed;
    m.minRateHz = minr >= 0 ? minr : (mt ? mt->minSampleRate : 0);
    m.generator = gen; m.options = opt; m.roundTrip = trip;
    return m;
}

std::vector<TxModeSpec> makeTxTable() {
    // First eight: the original verified TV / ADS-B list. After that: every other generator-capable mode that is not on the deny-list.
    return {
        mk("dvbt2", "DVB-T2", 0, "T2Generator, real PLP with the test transport stream", "T2-Base or T2-Lite, SISO / MISO, FFT size, guard interval, pilot pattern, constellation, code rate, channel width (1.7 to 8 MHz)", kTrip, 1, 64e6 / 7, true, 0),
        mk("dvbt", "DVB-T", 0, "dvbt::Generator, demo programme", "mode 2K/8K, guard, modulation, code rate, channel width", kTrip, 2, 64e6 / 7, true, 0),
        mk("atsc", "ATSC 1.0 (8-VSB)", 3, "atsc::Generator, demo programme", "none", kTrip, 0, 8e6, false, 6.5e6),
        mk("dab", "DAB / DAB+", 4, "makeDabSynth, transmission mode I with real audio", "none", kTrip, 0, 2.048e6, false, 2e6),
        mk("isdbt", "ISDB-T", 6, "ISDB-T layers A and B with the demo programme", "channel width 6/7/8 MHz", kTrip, 0, 8e6, false, 6e6),
        mk("dvbs", "DVB-S / S2 / S2X", 8, "makeDvbsSynth (dvbs_tx.h chain), demo programme", "standard, modulation, code rate, roll-off, symbol rate ...", kTrip),
        mk("dtmb", "DTMB", 9, "makeDtmbSynth (dtmb_tx.h chain), demo programme", "header, modulation, code rate, interleaver, channel width", kTrip),
        mk("adsb", "ADS-B / Mode S", 13, "makeAdsbSynth, Mode S frames of simulated aircraft", "number of aircraft, message mix, message rate", kTrip),
        mk("atsc3", "ATSC 3.0", 5, "makeAtsc3Synth, in-memory test programme", kOpt, kUnv, 0, 8e6, false, 6.5e6),
        mk("fm", "FM broadcast", 7, "FmGenerator, stereo multiplex with RDS", "tone Hz, WAV, station name, radio text", kTrip, 0, 2e6, false, 500e3),
        mk("atv", "Analog TV", 10, "makeAtvSynth, test card and sound carrier", kOpt, kUnv),
        mk("dmr", "DMR", 11, "makeDmrSynth", kOpt, kTrip),
        mk("drm", "DRM", 12, "makeDrmSynth", kOpt, kUnv),
        mk("sonde", "Radiosonde", 15, "makeSondeSynth", kOpt, kUnv),
        mk("ais", "AIS", 16, "makeAisSynth", kOpt, kTrip),
        mk("marine", "Marine (NAVTEX / DSC / weather fax)", 17, "makeMarineSynth", kOpt, kUnv),
        mk("acars", "ACARS", 18, "makeAcarsSynth", kOpt, kUnv),
        mk("inmc", "Inmarsat-C", 19, "makeInmcSynth", kOpt, kUnv),
        mk("aero", "Inmarsat Aero", 20, "makeAeroSynth", kOpt, kUnv),
        mk("iridium", "Iridium", 21, "makeIridiumSynth", kOpt, kUnv),
        mk("mesh", "Mesh (LoRa)", 22, "makeMeshSynth", kOpt, kUnv),
        mk("meshcore", "MeshCore", 22, "makeMeshCoreTxGenerator (meshcore_tx.h: LoRa frames of MeshCore packets from the node, meshcore_node.h; each sent once, then it ends)",
           "the MeshCore screen sends adverts, direct and channel messages, ACKs and repeats; typed text here: a Public channel message", "tests/mesh/test_mesh_meshcore_node.cpp (frames from the firmware code, loop-back through the receiver)",
           0, 1e6, false, 250e3),
        mk("loraaprs", "LoRa APRS", 22, "LoRa APRS frames: '<' 0xFF 0x01 + a TNC2 packet (tx_payload.cpp); no callsign: the 70 cm test scene's stations",
           "preset EU / PL / UK / 915 MHz or own SF, bandwidth, coding rate, preamble, sync word, CRC (txLoraAprsRadio)", "tests/tx/test_tx_loraaprs.cpp"),
        mk("hdr", "HD Radio", 23, "makeHdrSynth", kOpt, kUnv),
        mk("cdr", "CDR", 24, "makeCdrSynth", kOpt, kUnv),
        mk("pager", "Pagers (POCSAG / FLEX)", 25, "makePagerSynth, FM on a 25 kHz channel", "mix / POCSAG / FLEX, speed, polarity (pager_gen.h)", kTrip),
        mk("packet", "APRS / Packet", 26, "makePacketSynth", kOpt, kTrip),
        mk("rtty", "RTTY", 27, "makeRttyTxAudio / makeHfdigSynth", "text, baud, shift, USB/LSB", kTrip, 0),
        mk("sstv", "SSTV", 27, "makeSstvTx, PPM or test picture with callsign stamp", "image file, callsign, SSTV mode", kUnv, 1),
        mk("freedv", "FreeDV", 27, "makeFreedvTestAudio", kOpt, kUnv, 2),
        mk("ft8", "FT8", 27, "makeFtxTxAudio", "callsign, grid, message kind", kTrip, 3),
        mk("ft4", "FT4", 27, "makeFtxTxAudio", "callsign, grid, message kind", kUnv, 4),
        mk("wspr", "WSPR", 27, "makeFtxTxAudio", "callsign, grid, power dBm", kUnv, 5),
        mk("ft2", "FT2", 27, "makeFtxTxAudio", "callsign, grid, message kind", kUnv, 6),
        mk("hamdrm", "HamDRM", 27, "makeHamdrmTx, file bytes and callsign", "file, callsign", kUnv, 7),
        mk("jt65", "JT65", 27, "makeFtxTxAudio", "callsign, grid, message kind", kUnv, 21),
        mk("jt9", "JT9", 27, "makeFtxTxAudio", "callsign, grid, message kind", kUnv, 22),
        mk("q65", "Q65", 27, "makeFtxTxAudio", "callsign, grid, message kind", kUnv, 23),
        mk("fst4", "FST4", 27, "makeFtxTxAudio", "callsign, grid, message kind", kUnv, 24),
        mk("msk144", "MSK144", 27, "makeFtxTxAudio", "callsign, grid, message kind", kUnv, 25),
        mk("olivia", "Olivia", 27, "makeKbdTx", "text, tones, bandwidth", kUnv, 26),
        mk("contestia", "Contestia", 27, "makeKbdTx", "text", kUnv, 27),
        mk("mfsk", "MFSK", 27, "makeKbdTx", "text", kUnv, 28),
        mk("thor", "THOR", 27, "makeKbdTx", "text", kUnv, 29),
        mk("dominoex", "DominoEX", 27, "makeKbdTx", "text", kUnv, 30),
        mk("hell", "Hellschreiber", 27, "makeKbdTx", "text", kUnv, 31),
        mk("airband", "Airband AM", 28, "makeAirbandSynth, AM voice channels", "tone Hz or WAV file", kUnv),
        mk("vdl2", "VDL Mode 2", 29, "makeVdl2Synth", kOpt, kUnv),
        mk("vdl4", "VDL Mode 4", 84, "makeVdl4Synth", kOpt, kUnv),
        mk("uat", "UAT 978", 85, "makeUatSynth", kOpt, kUnv),
        mk("wisun", "Wi-SUN", 86, "makeWisunSynth", kOpt, kUnv),
        mk("eczas", "e-Czas 225 kHz", 87, "makeEczasSynth", kOpt, kUnv),
        mk("fpv", "FPV video (analog)", 103, "makeFpvSynth", kOpt, kUnv),
        mk("wmbus", "Wireless M-Bus", 88, "makeWmbusSynth", kOpt, kUnv),
        mk("mt63", "MT63", 97, "makeMt63Synth", kOpt, kUnv),
        mk("fsq", "FSQ", 115, "makeFsqSynth", kOpt, kUnv),
        mk("ifkp", "IFKP", 118, "makeIfkpSynth", kOpt, kUnv),
        mk("cquam", "AM stereo (C-QUAM)", 109, "makeCquamSynth", kOpt, kUnv),
        mk("ardop", "ARDOP", 142, "makeArdopSynth", kOpt, kUnv),
        mk("zwave", "Z-Wave", 100, "makeZwaveSynth", kOpt, kUnv),
        mk("mscatter", "Meteor scatter", 106, "makeMscatterSynth", kOpt, kUnv),
        mk("goesdcs", "GOES DCS", 143, "makeGoesDcsSynth", kOpt, kUnv),
        mk("modeac", "Mode A/C", 144, "makeModeAcSynth", kOpt, kUnv),
        mk("bletracker", "BLE tracker detector", 145, "makeBletrkSynth", kOpt, kUnv),
        mk("satbeacon", "TV sat beacon decoder", 146, "makeSatbeaconSynth", kOpt, kUnv),
        mk("nfc", "NFC / RFID reader (13.56 MHz)", 150, "makeNfcReaderTxGenerator, 100% ASK Miller reader frames on a continuous carrier", "none (REQA, anticollision, SELECT, READ, GET_VERSION; 13.553-13.567 MHz ISM band only)", kUnv, 0, 4e6, false, 2.4e6),
        mk("vorils", "VOR / ILS", 32, "makeVorSynth", kOpt, kUnv),
        mk("m17", "M17", 33, "makeM17Synth", kOpt, kUnv),
        mk("dstar", "D-STAR", 35, "makeDstarSynth", kOpt, kUnv),
        mk("cw", "CW", 36, "makeCwSynth", kOpt, kTrip),
        mk("hfdl", "HFDL", 37, "makeHfdlSynth", kOpt, kUnv),
        mk("psk", "PSK31", 38, "makePskSynth", kOpt, kUnv),
        mk("js8", "JS8Call", 39, "makeJs8Synth", kOpt, kUnv),
        mk("nxdn", "NXDN", 40, "makeNxdnSynth", kOpt, kUnv),
        mk("dvbc", "DVB-C", 42, "makeDvbcSynth", kOpt, kUnv),
        mk("dvbc2", "DVB-C2", 743, "makeDvbc2Synth (EN 302 769), demo programme or a transport stream file", "modulation and code rate, guard interval, data slice type, time interleaving, notch, FEC frame, second PLP", kUnv),
        mk("uplink", "Mode S uplink", 45, "makeUplinkSynth", kOpt, kUnv),
        mk("orbcomm", "Orbcomm", 46, "makeOrbcommSynth", kOpt, kUnv),
        mk("dpmr", "dPMR", 47, "makeDpmrSynth", kOpt, kUnv),
        mk("tetra", "TETRA", 48, "makeTetraSynth", kOpt, kUnv),
        mk("mac", "MAC", 49, "makeMacSynth", kOpt, kUnv),
        mk("ale", "HF ALE", 51, "makeAleSynth", kOpt, kUnv),
        mk("p25", "P25", 52, "makeP25Synth", kOpt, kUnv),
        mk("qo100", "QO-100", 55, "makeQo100Synth", kOpt, kUnv),
        mk("meteor", "Meteor-M LRPT", 61, "makeMeteorSynth", kOpt, kUnv),
        mk("goes", "GOES HRIT", 62, "makeGoesSynth", kOpt, kUnv),
        mk("cubesat", "CubeSat telemetry", 63, "makeCubesatSynth", kOpt, kUnv),
        mk("globalstar", "Globalstar", 64, "makeGlobalstarSynth", kOpt, kUnv),
        mk("vdes", "VDES", 65, "makeVdesSynth", kOpt, kUnv),
        mk("hrpt", "HRPT / AHRPT", 66, "makeHrptSynth", kOpt, kUnv),
        mk("zigbee", "Zigbee / 802.15.4", 67, "makeZigbeeSynth", kOpt, kUnv),
        mk("flarm", "FLARM", 68, "makeFlarmSynth", kOpt, kUnv),
        mk("adsl", "ADS-L", 302, "makeAdslSynth", kOpt, kUnv),
        mk("hfbeacon", "HF beacons", 69, "makeHfbeaconSynth", kOpt, kUnv),
        mk("dji", "DJI drones", 70, "makeDjiSynth", kOpt, kUnv),
        mk("loraraw", "LoRa (raw)", 73, "makeLoraRawSynth", kOpt, kUnv),
        mk("same", "NOAA Weather Radio SAME", 78, "makeSameSynth", kOpt, kUnv),
        mk("dect", "DECT cordless phones", 80, "makeDectSynth", kOpt, kUnv),
        mk("gnss", "GNSS", 14, "makeGnssSynth", kOpt, kUnv),
        mk("ism", "ISM sensors", 30, "makeIsmSynth", kOpt, kUnv),
        mk("cell", "Cellular (LTE)", 34, "makeCellSynth", kOpt, kUnv),
        mk("gsmr", "GSM-R", 41, "makeGsmrSynth", kOpt, kUnv),
        mk("specx", "Explorer", 43, "makeSpecxSynth", kOpt, kUnv),
        mk("specan", "Spectrum analyser", 44, "makeSpecanSynth", kOpt, kUnv),
        mk("astro", "Radio astronomy", 50, "makeAstroSynth", kOpt, kUnv),
        mk("ble", "Bluetooth LE", 53, "makeBleSynth", kOpt, kUnv),
        mk("iono", "Ionospheric sounders", 54, "makeIonoSynth", kOpt, kUnv),
        mk("wifi", "Wi-Fi", 56, "makeWifiSynth", kOpt, kUnv),
        mk("general", "General receiver", 57, "makeGeneralSynth", kOpt, kUnv),
        mk("rid", "Drone Remote ID", 58, "makeRidSynth", kOpt, kUnv),
        mk("nr", "5G NR", 59, "makeNrSynth", kOpt, kUnv),
        mk("timesig", "Time signals", 60, "makeTimeSynth", kOpt, kUnv),
        mk("nbiot", "NB-IoT", 71, "makeNbiotSynth", kOpt, kUnv),
        mk("halow", "Wi-Fi HaLow", 72, "makeHalowSynth", kOpt, kUnv),
        mk("codar", "CODAR", 74, "makeCodarSynth", kOpt, kUnv),
        mk("datawell", "Datawell", 76, "makeDatawellSynth", kOpt, kUnv),
        mk("multitone", "Multitone paging", 77, "makeMultitoneSynth", kOpt, kUnv),
        mk("ant", "ANT+", 79, "makeAntSynth", kOpt, kUnv),
        mk("tetrapol", "TETRAPOL", 81, "makeTetrapolSynth", kOpt, kUnv),
        mk("ndb", "NDB beacons", 31, "makeNdbSynth", kOpt, kUnv),
        mk("elektro", "Elektro-L", 82, "makeElektroSynth", kOpt, kUnv),
        mk("lbj", "LBJ", 83, "makeLbjSynth", kOpt, kUnv),
        mk("dvbsh", "DVB-SH", 748, "makeDvbshSynth", kOpt, kUnv),
        mk("isdbs", "ISDB-S", 156, "makeIsdbsSynth", kOpt, kUnv),
        mk("sigfox", "Sigfox", 155, "makeSigfoxSynth", kOpt, kUnv),
        mk("espnow", "ESP-NOW", 900, "makeEspnowSynth", kOpt, kUnv),
        mk("nrf24", "nRF24", 212, "makeNrf24Synth", kOpt, kUnv),
        mk("ssdv", "SSDV", 208, "makeSsdvSynth", kOpt, kUnv),
        mk("atis", "ATIS", 213, "makeAtisSynth", kOpt, kUnv),
        mk("vdl3", "VDL Mode 3", 642, "makeVdl3Synth", kOpt, kUnv),
        mk("argos", "Argos", 154, "makeArgosSynth", kOpt, kUnv),
        mk("bgan", "Inmarsat BGAN", 247, "makeBganSynth", kOpt, kUnv),
        mk("cdma", "CDMA", 662, "makeCdmaSynth", kOpt, kUnv),
        mk("fbr", "FBR", 872, "makeFbrSynth", kOpt, kUnv),
        mk("btc", "BTC", 382, "makeBtcSynth", kOpt, kUnv),
        mk("ebicab", "EBICAB", 209, "makeEbicabSynth", kOpt, kUnv),
        mk("pactor", "Pactor", 205, "makePactorSynth", kOpt, kUnv),
        mk("roshf", "ROS HF", 207, "makeRoshfSynth", kOpt, kUnv),
        mk("rpr", "RPR", 901, "makeRprSynth", kOpt, kUnv),
        mk("kait", "KAIT", 133, "makeKaitTxGenerator (kait::planBurst: wavelet image stream in layers, 10 s burst, sweeps, pilots)", "callsign, a PNG or PPM picture (empty: the demo picture), profile 0 balanced / 1 robust / 2 quality / 3 direct", kUnv, 0, 632000, false, 400000),
        mk("kaal", "KAAL", 124, "makeKaalTxGenerator (kaal::VoiceTx: 16 kbit/s voice codec, 16-QAM LDPC, beacon slice)", "callsign, grid, position, power, bio text, beacon on or off; the voice from a microphone or a WAV file", kUnv, 0, 48000, false, 48000),
        mk("kavb", "KAVB", 125, "makeKavbTxGenerator (kavb::Transmitter: 16-QAM / 64-QAM LDPC frames with the V sweep, container packets in FEC groups)", "callsign, a file of bytes or the synthetic test stream, profile A to D (700 / 1050 / 1400 ksym/s), FEC profile, test stream seconds", kUnv, 0, 2.8e6, false, 1.12e6),
        mk("kapp", "KAPP", 126, "makeKappTxGenerator (kapp::buildBurst: BPSK to 1024-QAM LDPC bursts of selective-repeat blocks, sent one-way and repeated)", "callsign, message text or a file, profile 0 to 8, passes", kUnv, 0, 250000, false, 125000),
        mk("kaft", "KAFT", 127, "makeKaftTxGenerator (kaft::buildBurst: OPEN, data frames of LDPC blocks with CRC-32, FINISH; one-way and repeated)", "callsign, file, width 200 kHz / 500 kHz / 1 MHz, profile 0 to 9, passes", kUnv, 0, 2.4e6, false, 250000),
        mk("kaws", "KAWS", 135, "makeKawsTxGenerator (kaws::buildBurst: HF weak-signal chat and beacon bursts of LDPC blocks in UTC slots, as upper-sideband audio IQ, sent one-way and repeated)", "callsign, grid, recipient, message text, kind chat / short beacon / full beacon, profile 0 to 5, passes", kUnv, 0, 12000, false, 12000),
        mk("cp16", "CP16", 882, "makeCp16TxGenerator (16 on-off carriers from the text, as sideband IQ; the text is sent once)", "text, seconds a character, spacing, lowest carrier, sideband", "tests/cp16/test_cp16_all.cpp (loop-back through the receiver)"),
        mk("esubghz", "Flipper Zero Sub-GHz chat", 206, "makeEsubghzTxGenerator (CC1101 GFSK 9.99 kbaud, packets of 60 octets; the line is sent once)", "the text of one plain chat line; encrypted lines are sent from the mode's Chat screen", "tests/esubghz/test_esubghz_rx.cpp (generator into the receiver)", 0, 2e6, false, 200e3),
        mk("winlinkpkt", "Winlink over packet (AX.25)", 26, "makeWinlinkTxGenerator (wl_modem.h: the AX.25 frames of the Winlink screen's session at 1200 or 9600 baud, once, then it ends)", "none here: the Winlink screen fills it (empty: one test frame)", "tests/winlink/test_winlink_modem.cpp (whole session through the generator and the receiver)"),
        mk("winlinkardop", "Winlink over ARDOP", 142, "makeWinlinkTxGenerator (wl_modem.h: the ARDOP frames of the Winlink screen's session, once, then it ends)", "none here: the Winlink screen fills it (empty: one test frame)", "tests/winlink/test_winlink_modem.cpp (whole session through the generator and the receiver)"),
    };
}
}

const std::vector<TxModeSpec>& txModes() {
    static const std::vector<TxModeSpec> t = makeTxTable();
    return t;
}

const TxModeSpec* txModeById(const std::string& id) {
    for (const auto& m : txModes()) if (id == m.id) return &m;
    return nullptr;
}

std::unique_ptr<ModeSynth> makeTxPayloadSynth(const TxModeSpec& mode, const TxRequest& r, const SynthConfig& clean, double rateHz);

const TxModeSpec* txModeFor(int stdMode, int dvbVariant) {
    if (stdMode == 1) return txModeById("dvbt2");
    if (stdMode == 2) return txModeById("dvbt");
    for (const auto& m : txModes()) {
        if (m.stdMode != stdMode) continue;
        if (stdMode == 0 && m.variant != (dvbVariant == 2 ? 2 : 1)) continue;
        return &m;
    }
    return nullptr;
}

std::string txRefusalReason(int stdMode) {
    // the only reason left: there is no generator for the mode (nothing else is refused: no mode, frequency or power limit)
    if (txModeFor(stdMode, 1)) return {};
    return "this mode has no transmit generator";
}

int txEngineStd(int family) {
    if (family >= 6) return family + 2;
    if (family == 1) return 3;
    if (family == 2) return 4;
    if (family == 3) return 5;
    if (family == 4) return 6;
    if (family == 5) return 7;
    return 0;
}

const TxModeSpec* txModeForList(int family, const char* subId, int dvbVariant) {
    if (subId && *subId) {
        if (const TxModeSpec* m = txModeById(subId)) return m;
        const std::string s = subId;
        if (s == "pocsag" || s == "flex") return txModeById("pager");
        if (s == "navtex" || s == "dsc" || s == "wefax") return txModeById("marine");
        if (s == "vor" || s == "ils") return txModeById("vorils");
        if (s == "lorawan" || s == "meshtastic" || s == "meshcore" || s == "meshcom") return txModeById("mesh");
    }
    if (family == 0) return txModeFor(0, dvbVariant == 2 ? 2 : 1);
    return txModeFor(txEngineStd(family), dvbVariant);
}

TxPayloadKind txPayloadKind(const std::string& id) {
    if (id == "dvbt2" || id == "dvbt" || id == "atsc" || id == "atsc3" || id == "isdbt" || id == "dvbs" || id == "dtmb" || id == "dvbc" || id == "dvbc2")
        return TxPayloadKind::TvFile;
    if (id == "atv") return TxPayloadKind::AnalogTv;
    if (id == "dab" || id == "drm" || id == "hdr" || id == "cdr") return TxPayloadKind::BroadcastAudio;
    if (id == "ft8" || id == "ft4" || id == "wspr" || id == "ft2" || id == "jt65" || id == "jt9" || id == "q65" || id == "fst4" || id == "msk144")
        return TxPayloadKind::Ftx;
    if (id == "rtty") return TxPayloadKind::Rtty;
    if (id == "olivia" || id == "contestia" || id == "mfsk" || id == "thor" || id == "dominoex" || id == "hell") return TxPayloadKind::Keyboard;
    if (id == "cw") return TxPayloadKind::Cw;
    if (id == "psk") return TxPayloadKind::Psk;
    if (id == "js8") return TxPayloadKind::Js8;
    if (id == "hamdrm") return TxPayloadKind::Hamdrm;
    if (id == "sstv") return TxPayloadKind::Sstv;
    if (id == "freedv") return TxPayloadKind::Freedv;
    if (id == "pager") return TxPayloadKind::Pager;
    if (id == "packet") return TxPayloadKind::Packet;
    if (id == "ais") return TxPayloadKind::Ais;
    if (id == "adsb") return TxPayloadKind::AdsB;
    if (id == "fm") return TxPayloadKind::VoiceFm;
    if (id == "airband") return TxPayloadKind::VoiceAir;
    if (id == "m17" || id == "dmr" || id == "p25" || id == "nxdn" || id == "dpmr" || id == "dstar" || id == "tetra") return TxPayloadKind::VoiceDigital;
    if (id == "qo100") return TxPayloadKind::Qo100;
    if (id == "marine") return TxPayloadKind::Marine;
    if (id == "acars" || id == "vdl2" || id == "hfdl") return TxPayloadKind::AcarsFamily;
    if (id == "sonde") return TxPayloadKind::Sonde;
    if (id == "same") return TxPayloadKind::Same;
    if (id == "ale") return TxPayloadKind::Ale;
    if (id == "vorils") return TxPayloadKind::VorIls;
    if (id == "loraraw") return TxPayloadKind::LoraRaw;
    if (id == "dect") return TxPayloadKind::Dect;
    if (id == "cubesat") return TxPayloadKind::CubeSat;
    if (id == "meteor" || id == "goes" || id == "hrpt") return TxPayloadKind::WeatherScene;
    if (id == "inmc" || id == "aero" || id == "iridium" || id == "orbcomm" || id == "globalstar") return TxPayloadKind::SatScene;
    if (id == "flarm") return TxPayloadKind::Flarm;
    if (id == "zigbee") return TxPayloadKind::Zigbee;
    if (id == "dji") return TxPayloadKind::Dji;
    if (id == "hfbeacon") return TxPayloadKind::HfBeacon;
    if (id == "vdes") return TxPayloadKind::Vdes;
    if (id == "uplink") return TxPayloadKind::Uplink;
    if (id == "mesh") return TxPayloadKind::Mesh;
    if (id == "loraaprs") return TxPayloadKind::LoraAprs;
    if (id == "mac") return TxPayloadKind::Mac;
    if (id == "kaal") return TxPayloadKind::Kaal;
    if (id == "kait") return TxPayloadKind::Kait;
    if (id == "kavb") return TxPayloadKind::Kavb;
    if (id == "kapp") return TxPayloadKind::Kapp;
    if (id == "kaft") return TxPayloadKind::Kaft;
    if (id == "kaws") return TxPayloadKind::Kaws;
    if (id == "esubghz") return TxPayloadKind::Keyboard;   // one chat line of text
    if (id == "cp16") return TxPayloadKind::Keyboard;      // the text to draw on the waterfall
    if (id == "meshcore") return TxPayloadKind::Keyboard;  // one Public channel line; the MeshCore screen sends the rest
    if (id == "vdl4" || id == "uat" || id == "wisun" || id == "zwave") return TxPayloadKind::SatScene;   // demo-traffic generators, no custom message
    return TxPayloadKind::SatScene;   // never a generic callsign dump; unknown ids are treated as a test scene
}

bool txCanEncodeVoice(const TxModeSpec& m) {
    const std::string id = m.id ? m.id : "";
    if (id == "m17") return m17Codec2Available();
    if (id == "freedv") return hfdigFreedvLibrary();
    return false;
}

std::string txVocoderNote(const TxModeSpec& m) {
    const std::string id = m.id ? m.id : "";
    if (id == "m17") {
        return m17Codec2Available()
            ? "Live voice is encoded with Codec 2 (libcodec2)."
            : "libcodec2 is not loaded: live encode is off. Destination callsigns still go on the air; voice bits are the known test pattern. A 1 kHz tone, silence or a WAV/MP3 can still be sent as analog NFM.";
    }
    if (id == "freedv") {
        return hfdigFreedvLibrary()
            ? "Live voice is encoded with Codec 2 (FreeDV)."
            : "libcodec2 is not loaded: live encode is off. A 1 kHz tone, silence or a WAV/MP3 can still be sent.";
    }
    if (id == "dmr" || id == "p25" || id == "nxdn" || id == "dpmr" || id == "dstar")
        return "This vocoder cannot encode: OnAir SDR loads mbelib for decode only (AMBE/IMBE). Destination ID / talkgroup / colour code still go on the air; voice bits are the test pattern. A 1 kHz tone, silence or a WAV/MP3 can be sent as analog NFM instead.";
    if (id == "tetra")
        return "TETRA ACELP is not encoded here. Colour code and IDs are shown; the downlink test pattern is sent. A 1 kHz tone, silence or a WAV/MP3 can be sent as analog NFM instead.";
    return {};
}

bool txModeFinite(const TxModeSpec& m) { return m.id && (std::string(m.id) == "kapp" || std::string(m.id) == "kaft" || std::string(m.id) == "kavb" || std::string(m.id) == "kaws" || std::string(m.id) == "esubghz" || std::string(m.id) == "cp16" || std::string(m.id) == "meshcore" || std::string(m.id) == "winlinkpkt" || std::string(m.id) == "winlinkardop"); }

bool txModeNeedsAudio(const TxModeSpec& m, const TxRequest& r) {
    if (r.carrierTune) return false;
    const std::string id = m.id ? m.id : "";
    if (id == "kaal") return true;   // the speech comes from the audio input
    if (r.analogVoice) return true;
    if (id == "qo100" && r.variant == 1) return false;
    if (id == "fm" || id == "airband" || id == "qo100") return true;
    if (id == "atv") return r.audioSrc == 0 || r.audioSrc == 1;
    if ((id == "m17" || id == "freedv") && txCanEncodeVoice(m)) return true;
    return false;
}

bool txClaimRadio(const DeviceInfo& d, std::string& err) {
    txReleaseRadio();
    if (d.txFullDuplex) return true;   // receiving and transmitting on the same radio is allowed: no claim
    int holder = 0;
    if (claimDevice(d, kTxClaimOwner, &holder)) return true;
    err = d.name + " is in use by " + deviceHolderText(holder) + ", and it cannot receive and transmit at the same time. Choose another radio for transmitting, or stop " +
          deviceHolderText(holder) + " first.";
    return false;
}
void txReleaseRadio() { releaseDevice(kTxClaimOwner); }

// ---------------------------------------------------------------- generators

namespace {

// a stream of samples built up block by block from a frame generator
class FrameGen : public TxGenerator {
public:
    FrameGen(double rate, std::function<void(std::vector<cf32>&)> next, float gain) : rate_(rate), next_(std::move(next)), gain_(gain) {}
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        while (pending_.size() - pos_ < n) {
            frame_.clear();
            next_(frame_);
            pending_.insert(pending_.end(), frame_.begin(), frame_.end());
        }
        for (size_t i = 0; i < n; i++) out[i] = pending_[pos_ + i] * gain_;
        pos_ += n;
        if (pos_ > (1u << 20)) { pending_.erase(pending_.begin(), pending_.begin() + (long)pos_); pos_ = 0; }
    }
private:
    double rate_;
    std::function<void(std::vector<cf32>&)> next_;
    float gain_;
    std::vector<cf32> pending_, frame_;
    size_t pos_ = 0;
};

class AtscGen : public TxGenerator {
public:
    AtscGen(double rate, std::function<void(uint8_t*)> ts) : rate_(rate) {
        atsc::ChannelConfig cc;   // snrDb 99: no noise worth the name
        cc.snrDb = 200;
        g_ = std::make_unique<atsc::Generator>(ts ? std::move(ts) : demoTsSource(19.39e6, DemoTsIdentity()), cc, rate);
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        tmp_.clear();
        g_->generate(n, tmp_);
        const float g = 0.22f / 6.7f;   // the 8-VSB signal has an rms of about 6.7 units
        for (size_t i = 0; i < n; i++) out[i] = tmp_[i] * g;
    }
private:
    double rate_;
    std::unique_ptr<atsc::Generator> g_;
    std::vector<cf32> tmp_;
};

// ModeSynth modes are already at the rate asked for
class SynthGen : public TxGenerator {
public:
    SynthGen(std::unique_ptr<ModeSynth> s, double rate) : s_(std::move(s)), rate_(rate) {}
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override { s_->generate(out, n); }
    bool finished() const override { return s_->finished(); }
private:
    std::unique_ptr<ModeSynth> s_;
    double rate_;
};

// a generator at its own rate, played at another one
class ResampledGen : public TxGenerator {
public:
    ResampledGen(std::unique_ptr<TxGenerator> in, double outRate) : in_(std::move(in)), out_(outRate) {}
    bool configure() { return rs_.configure(in_->sampleRate(), out_); }
    double sampleRate() const override { return out_; }
    bool finished() const override { return in_->finished(); }
    void generate(cf32* out, size_t n) override {
        if (in_buf_.empty()) in_buf_.resize(1 << 14);
        while (pending_.size() - pos_ < n) {
            in_->generate(in_buf_.data(), in_buf_.size());
            rs_.process(in_buf_.data(), in_buf_.size(), pending_);
        }
        std::copy(pending_.begin() + (long)pos_, pending_.begin() + (long)(pos_ + n), out);
        pos_ += n;
        if (pos_ > (1u << 20)) { pending_.erase(pending_.begin(), pending_.begin() + (long)pos_); pos_ = 0; }
    }
private:
    std::unique_ptr<TxGenerator> in_;
    double out_;
    ExactResampler rs_;
    std::vector<cf32> pending_, in_buf_;
    size_t pos_ = 0;
};

// Switches between the payload and an unmodulated carrier (amplitude 1.0). The change is a 512-sample raised-cosine cross-fade, not a step, so that
// pressing "Carrier tune" does not splatter. While the payload is on (the normal case) the samples pass through untouched.
class CarrierGate : public TxGenerator {
public:
    CarrierGate(std::unique_ptr<TxGenerator> inner, std::atomic<bool>* flag, double rate)
        : inner_(std::move(inner)), flag_(flag), rate_(rate) {}
    double sampleRate() const override { return inner_ ? inner_->sampleRate() : rate_; }
    bool finished() const override { return inner_ && inner_->finished() && !carrier_; }   // a finite transmission ends the session; a carrier tune keeps it
    void generate(cf32* out, size_t n) override {
        const bool want = flag_ && flag_->load(std::memory_order_relaxed);
        if (want == carrier_ && fade_ >= kFade) {
            if (carrier_) { for (size_t i = 0; i < n; i++) out[i] = cf32(1.f, 0.f); return; }
            if (inner_) inner_->generate(out, n);
            else for (size_t i = 0; i < n; i++) out[i] = cf32(1.f, 0.f);
            return;
        }
        if (want != carrier_) { carrier_ = want; fade_ = 0; }
        if (inner_) inner_->generate(out, n);   // the payload keeps running while it is faded out, so it resumes where it would be
        else for (size_t i = 0; i < n; i++) out[i] = cf32(1.f, 0.f);
        for (size_t i = 0; i < n; i++) {
            float w = 1.f;   // weight of the carrier
            if (fade_ < kFade) { const float t = (float)fade_ / (float)kFade; w = 0.5f - 0.5f * std::cos(t * 3.14159265f); fade_++; }
            const float wc = carrier_ ? w : 1.f - w;
            out[i] = out[i] * (1.f - wc) + cf32(wc, 0.f);
        }
    }
private:
    static constexpr int kFade = 512;
    std::unique_ptr<TxGenerator> inner_;
    std::atomic<bool>* flag_;
    double rate_;
    bool carrier_ = false;
    int fade_ = kFade;
};

// A transport stream file sent over a channel (#722). The generator takes one packet per channel slot, so the file's packets are spaced
// by the file's own PCR clock (null packets in between): a file at 3 Mbit/s on an 8 Mbit/s channel then plays at normal speed, and its
// sound and picture stay together. When the file ends it starts again with PCR, PTS and DTS carried on and the continuity counters continued,
// so the receiver sees one unbroken stream.
class TsFileLoop {
public:
    TsFileLoop(const std::string& path, int stride, int syncOff) : stride_(stride), syncOff_(syncOff) {
        f_ = fopen(path.c_str(), "rb");
        if (f_) index();
    }
    ~TsFileLoop() { if (f_) fclose(f_); }
    bool ok() const { return f_ != nullptr; }
    bool canPace() const { return D_ > 0; }
    double fileBps() const { return D_ > 0 ? (double)n_ * 188 * 8 * 27e6 / (double)D_ : 0; }
    void setChannel(double bps) { step_ = bps > 1e5 ? 188.0 * 8 * 27e6 / bps : 0; }

    void next(uint8_t* pkt) {
        if (D_ <= 0 || step_ <= 0) { plain(pkt); return; }
        if (!have_) {
            if (!read(pend_)) {
                if (!rewind()) { null(pkt); slot_ += step_; return; }
                pass_++; idx_ = 0; seg_ = 0;
                if (!read(pend_)) { null(pkt); slot_ += step_; return; }
            }
            sched_ = (double)pass_ * (double)D_ + sched(idx_);
            have_ = true;
        }
        if (slot_ + 1e-6 >= sched_) {
            memcpy(pkt, pend_, 188);
            have_ = false; idx_++;
            stamp(pkt);
        } else null(pkt);
        slot_ += step_;
    }

private:
    bool read(uint8_t* pkt) {
        uint8_t raw[192];
        for (;;) {
            if (fread(raw, 1, (size_t)stride_, f_) != (size_t)stride_) return false;
            if (raw[syncOff_] == 0x47) { memcpy(pkt, raw + syncOff_, 188); return true; }
            fseek(f_, -(stride_ - 1), SEEK_CUR);
        }
    }
    bool rewind() { return fseek(f_, 0, SEEK_SET) == 0; }
    static void null(uint8_t* p) { memset(p, 0xFF, 188); p[0] = 0x47; p[1] = 0x1F; p[2] = 0xFF; p[3] = 0x10; }
    void plain(uint8_t* pkt) {
        if (read(pkt)) return;
        if (rewind() && read(pkt)) return;
        null(pkt);
    }
    void index() {   // the PCR packets: where in the file, and what time
        uint8_t p[188];
        int64_t prev = -1, unwrap = 0;
        uint64_t i = 0;
        while (read(p)) {
            const int pid = ((p[1] & 0x1F) << 8) | p[2];
            if ((p[3] & 0x20) && p[4] >= 7 && (p[5] & 0x10) && (pcrPid_ < 0 || pcrPid_ == pid)) {
                pcrPid_ = pid;
                const int64_t base = ((int64_t)p[6] << 25) | ((int64_t)p[7] << 17) | ((int64_t)p[8] << 9) | ((int64_t)p[9] << 1) | (p[10] >> 7);
                int64_t t = base * 300 + (((p[10] & 1) << 8) | p[11]) + unwrap;
                if (prev >= 0 && t < prev - kWrap / 2) { unwrap += kWrap; t += kWrap; }
                if (prev < 0 || (t > prev && t - prev < 27000000 * 5)) { pcr_.push_back({i, t}); prev = t; }
            }
            i++;
        }
        n_ = i;
        rewind();
        if (pcr_.size() < 2 || pcr_.back().second <= pcr_.front().second) { pcr_.clear(); return; }
        const double d = sched(n_);
        D_ = ((int64_t)std::llround(d) / 300) * 300;
    }
    double sched(uint64_t i) {   // ticks of the file's PCR clock at which packet i is due, from the first PCR
        if (i <= pcr_.front().first) return 0;
        size_t s = i < pcr_[seg_].first ? 0 : seg_;
        while (s + 2 < pcr_.size() && i >= pcr_[s + 1].first) s++;
        seg_ = s;
        const auto& a = pcr_[s]; const auto& b = pcr_[s + 1];
        const double slope = (double)(b.second - a.second) / (double)(b.first - a.first);
        return (double)(a.second - pcr_.front().second) + (double)(i - a.first) * slope;
    }
    void stamp(uint8_t* p) {
        const int pid = ((p[1] & 0x1F) << 8) | p[2];
        const int afc = (p[3] >> 4) & 3;
        if (pass_ == 0) { if (pid != 0x1FFF && (afc & 1)) cc_[pid] = (uint8_t)(p[3] & 15); return; }
        const int64_t off = (int64_t)pass_ * D_;
        if (pid != 0x1FFF) {
            uint8_t c = cc_[pid];
            if (afc & 1) c = (uint8_t)((c + 1) & 15);
            cc_[pid] = c;
            p[3] = (uint8_t)((p[3] & 0xF0) | c);
        }
        int pos = 4;
        if (afc & 2) {
            const int al = p[4];
            if (al >= 7 && (p[5] & 0x10)) {
                const int64_t base = ((int64_t)p[6] << 25) | ((int64_t)p[7] << 17) | ((int64_t)p[8] << 9) | ((int64_t)p[9] << 1) | (p[10] >> 7);
                int64_t t = (base * 300 + (((p[10] & 1) << 8) | p[11]) + off) % kWrap;
                const int64_t nb = t / 300, ne = t % 300;
                p[6] = (uint8_t)(nb >> 25); p[7] = (uint8_t)(nb >> 17); p[8] = (uint8_t)(nb >> 9); p[9] = (uint8_t)(nb >> 1);
                p[10] = (uint8_t)(((nb & 1) << 7) | 0x7E | (ne >> 8)); p[11] = (uint8_t)(ne & 0xFF);
            }
            pos = 5 + al;
        }
        if (!(p[1] & 0x40) || !(afc & 1) || pos + 19 > 188 || p[pos] != 0 || p[pos + 1] != 0 || p[pos + 2] != 1) return;
        const int sid = p[pos + 3];
        if (sid == 0xBC || sid == 0xBE || sid == 0xBF || sid == 0xF0 || sid == 0xF1 || sid == 0xFF || sid == 0xF2 || sid == 0xF8) return;
        if ((p[pos + 6] & 0xC0) != 0x80) return;
        const int fl = p[pos + 7] >> 6;
        if (fl >= 2) restampTime(p + pos + 9, off / 300);
        if (fl == 3) restampTime(p + pos + 14, off / 300);
    }
    static void restampTime(uint8_t* q, int64_t add) {
        const int64_t v = (((int64_t)(q[0] >> 1) & 7) << 30) | ((int64_t)q[1] << 22) | (((int64_t)q[2] >> 1) << 15) | ((int64_t)q[3] << 7) | (q[4] >> 1);
        const int64_t t = (v + add) & ((1LL << 33) - 1);
        q[0] = (uint8_t)((q[0] & 0xF0) | (((t >> 30) & 7) << 1) | 1);
        q[1] = (uint8_t)(t >> 22); q[2] = (uint8_t)((((t >> 15) & 0x7F) << 1) | 1);
        q[3] = (uint8_t)(t >> 7); q[4] = (uint8_t)(((t & 0x7F) << 1) | 1);
    }
    static constexpr int64_t kWrap = (1LL << 33) * 300;
    FILE* f_ = nullptr;
    int stride_, syncOff_;
    int pcrPid_ = -1;
    std::vector<std::pair<uint64_t, int64_t>> pcr_;
    uint64_t n_ = 0, idx_ = 0;
    int64_t D_ = 0;
    size_t seg_ = 0;
    int64_t pass_ = 0;
    double step_ = 0, slot_ = 0, sched_ = 0;
    bool have_ = false;
    uint8_t pend_[188] = {};
    uint8_t cc_[8192] = {};
};

// factory: the file's packets spaced for a channel of the given bit rate
std::function<void(uint8_t*)> loopingTsFile(const std::string& path, int stride, int syncOff, double channelBps, double* fileBps = nullptr) {
    auto l = std::make_shared<TsFileLoop>(path, stride, syncOff);
    if (!l->ok()) return {};
    if (fileBps) *fileBps = l->fileBps();
    l->setChannel(l->canPace() ? channelBps : 0);
    return [l](uint8_t* pkt) { l->next(pkt); };
}

bool looksLikeMpegTs(const std::string& path, int& stride, int& syncOff) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t b[192 * 4] = {};
    const size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    auto hits = [&](int st, int off) {
        int ok = 0, need = 0;
        for (size_t i = (size_t)off; i + 188 <= n; i += (size_t)st) { need++; if (b[i] == 0x47) ok++; }
        return need >= 3 && ok == need;
    };
    if (hits(188, 0)) { stride = 188; syncOff = 0; return true; }
    if (hits(192, 4)) { stride = 192; syncOff = 4; return true; }
    return false;
}

} // namespace

static bool remuxToMpegTs(const std::string& in, const std::string& out, std::string& err) {
    AVFormatContext* ic = nullptr;
    if (avformat_open_input(&ic, in.c_str(), nullptr, nullptr) < 0) { err = "could not open the file"; return false; }
    if (avformat_find_stream_info(ic, nullptr) < 0) { avformat_close_input(&ic); err = "could not read the file"; return false; }
    AVFormatContext* oc = nullptr;
    if (avformat_alloc_output_context2(&oc, nullptr, "mpegts", out.c_str()) < 0 || !oc) {
        avformat_close_input(&ic); err = "MPEG-TS muxer is not in this FFmpeg build"; return false;
    }
    std::vector<int> map(ic->nb_streams, -1);
    int nOut = 0;
    for (unsigned i = 0; i < ic->nb_streams; i++) {
        AVStream* is = ic->streams[i];
        const AVMediaType t = is->codecpar->codec_type;
        if (t != AVMEDIA_TYPE_VIDEO && t != AVMEDIA_TYPE_AUDIO) continue;
        AVStream* os = avformat_new_stream(oc, nullptr);
        if (!os || avcodec_parameters_copy(os->codecpar, is->codecpar) < 0) continue;
        os->codecpar->codec_tag = 0;
        map[i] = nOut++;
    }
    if (nOut == 0) {
        avformat_free_context(oc); avformat_close_input(&ic);
        err = "the file has no video or audio stream to remux"; return false;
    }
    if (!(oc->oformat->flags & AVFMT_NOFILE) && avio_open(&oc->pb, out.c_str(), AVIO_FLAG_WRITE) < 0) {
        avformat_free_context(oc); avformat_close_input(&ic);
        err = "could not write the remuxed transport stream"; return false;
    }
    if (avformat_write_header(oc, nullptr) < 0) {
        avio_closep(&oc->pb); avformat_free_context(oc); avformat_close_input(&ic);
        err = "could not write an MPEG-TS header (the codecs may need a full encode)"; return false;
    }
    AVPacket* pkt = av_packet_alloc();
    int rc = 0;
    while ((rc = av_read_frame(ic, pkt)) >= 0) {
        const int oi = pkt->stream_index >= 0 && pkt->stream_index < (int)map.size() ? map[(size_t)pkt->stream_index] : -1;
        if (oi < 0) { av_packet_unref(pkt); continue; }
        AVStream* is = ic->streams[pkt->stream_index];
        AVStream* os = oc->streams[oi];
        pkt->stream_index = oi;
        av_packet_rescale_ts(pkt, is->time_base, os->time_base);
        pkt->pos = -1;
        if (av_interleaved_write_frame(oc, pkt) < 0) { av_packet_unref(pkt); rc = -1; break; }
        av_packet_unref(pkt);
    }
    av_write_trailer(oc);
    av_packet_free(&pkt);
    avio_closep(&oc->pb);
    avformat_free_context(oc);
    avformat_close_input(&ic);
    if (rc < 0 && rc != AVERROR_EOF) { err = "remux stopped before the end of the file"; return false; }
    return true;
}

bool txOpenMpegTs(const std::string& path, std::function<void(uint8_t*)>& outTs, std::string& note, TsFilePace* pace) {
    outTs = {};
    if (path.empty()) { note = "empty: the built-in demo programme"; return false; }
    if (int gid = 0; vgen::parseGeneratorSpec(path, gid)) {   // a running Digital video generator (Output: Transmitter): its stream, live
        if (!vgen::generatorTsSource(gid, outTs)) { note = "no such video generator"; return false; }
        note = "video generator " + std::to_string(gid) + " (live; null packets while it is not running)";
        return true;
    }
    if (isTsUdpSpec(path)) {   // a live transport stream sent to this computer (OBS, ffmpeg, VLC ...): udp://@:1234, a multicast group, or RTP
        std::string err;
        if (!tsUdpOpen(path, outTs, err)) { note = err; return false; }
        const TsUdpStats us = tsUdpLastStats();
        note = "live UDP stream on " + us.address + " (null packets while nothing arrives)";
        return true;
    }
    int stride = 188, syncOff = 0;
    if (looksLikeMpegTs(path, stride, syncOff)) {
        outTs = loopingTsFile(path, stride, syncOff, 0, pace ? &pace->fileBps : nullptr);
        if (pace) pace->atRate = [path, stride, syncOff](double bps) { return loopingTsFile(path, stride, syncOff, bps); };
        note = "this file is used as a transport stream";
        return (bool)outTs;
    }
    char tmp[512];
#ifdef _WIN32
    snprintf(tmp, sizeof tmp, "%s\\onair_tx_remux.ts", getenv("TEMP") ? getenv("TEMP") : ".");
#else
    snprintf(tmp, sizeof tmp, "/tmp/onair_tx_remux_%d.ts", (int)getpid());
#endif
    std::string err;
    if (!remuxToMpegTs(path, tmp, err)) { note = err; return false; }
    outTs = loopingTsFile(tmp, 188, 0, 0, pace ? &pace->fileBps : nullptr);
    if (pace) { const std::string t = tmp; pace->atRate = [t](double bps) { return loopingTsFile(t, 188, 0, bps); }; }
    note = "remuxed to MPEG-TS for the transmitter";
    return (bool)outTs;
}

void txSpectrumDb(const cf32* x, size_t n, int nfft, std::vector<float>& db) {
    db.assign((size_t)nfft, -120.f);
    if (!x || n == 0 || nfft < 8) return;
    int log2n = 0;
    while ((1 << log2n) < nfft) log2n++;
    nfft = 1 << log2n;
    db.assign((size_t)nfft, -120.f);
    std::vector<float> re((size_t)nfft), im((size_t)nfft);
    const size_t use = std::min(n, (size_t)nfft);
    for (int i = 0; i < nfft; i++) {
        const float w = i < (int)use ? (float)(0.5 - 0.5 * std::cos(2 * dect2::math::kPi * i / (double)use)) : 0.f;
        const cf32 s = i < (int)use ? x[i] : cf32(0.f, 0.f);
        re[(size_t)i] = s.real() * w;
        im[(size_t)i] = s.imag() * w;
    }
    fftSplit(re.data(), im.data(), log2n, false);
    float peak = 1e-20f;
    for (int i = 0; i < nfft; i++) {
        const float p = re[(size_t)i] * re[(size_t)i] + im[(size_t)i] * im[(size_t)i];
        peak = std::max(peak, p);
        db[(size_t)i] = 10.f * std::log10(std::max(p, 1e-20f) / (float)nfft);
    }
    (void)peak;
}

static SynthConfig cleanSynth(const SynthConfig& c, int stdMode) {
    SynthConfig s = c;
    s.snrDb = 200;            // no noise, no carrier or clock offset, no echo: a transmitter makes the clean signal
    s.cfoHz = 0;
    s.sroPpm = 0; s.echoDb = 0;
    s.gainModel = false;
    s.pace = 1.0;
    s.mode = stdMode;
    return s;
}

double txModeTuneOffsetHz(const TxModeSpec& m) {
    switch (m.stdMode) {   // their own generators: the frequency plan is theirs (KAAL, KAVB, KAPP, KAFT, KAWS, KAIT, NFC, Flipper Sub-GHz)
    case 124: case 125: case 126: case 127: case 135: case 133: case 150: case 206: case 882: return 0;
    default: break;
    }
    const ModeTuning* mt = modeTuning(m.stdMode);
    return mt ? mt->tuneOffsetHz : 0;
}

double txOwnIfTuneOffsetHz(const TxModeSpec& m, double ifHz) { return -ifHz - txModeTuneOffsetHz(m); }

// The Multiplex services whose source is a Digital video generator (#492): their live streams remuxed into one multiplex, each its own
// programme (ts_remux.h). Empty when no service names a generator. The other services are not in it (they are encoded test cards).
static std::function<void(uint8_t*)> generatorMux(const TxRequest& r, double br) {
    std::vector<int> ids;
    std::vector<std::string> names;
    int others = 0;
    for (const auto& p : r.mux) {
        if (p.generator > 0) { ids.push_back(p.generator); names.push_back(p.name); }
        else others++;
    }
    if (ids.empty()) return {};
    auto src = vgen::generatorMuxSource(ids, names, r.provider, r.serviceId > 0 ? r.serviceId : 1, br);
    if (!src) return {};
    double sum = 0;
    std::string list, idle;
    for (int id : ids) {
        const double g = vgen::generatorRate(id);
        sum += g;
        list += (list.empty() ? "" : ", ") + std::to_string(id);
        if (g <= 0) idle += (idle.empty() ? "" : ", ") + std::to_string(id);
    }
    std::array<char, 64> b{};
    snprintf(b.data(), b.size(), "%.2f of %.2f Mbit/s", sum / 1e6, br / 1e6);
    std::string note = "multiplex of video generators " + list + " (live, each its own programme): the running ones use " + b.data();
    if (sum > br * 0.98) note += ". Too much for this channel: lower their mux rates, or pictures will break up";
    if (!idle.empty()) note += ". Not running yet: " + idle + " (they join when started with Output: Transmitter)";
    if (others > 0) note += ". " + std::to_string(others) + " service(s) without a generator are left out";
    const_cast<TxRequest&>(r).fileNote = note;
    return src;
}

std::unique_ptr<TxGenerator> makeTxGenerator(const TxModeSpec& m, const TxRequest& r, double rateHz, std::string& err) {
    if (m.stdMode == 125) return makeKavbTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // KAVB: its own video-container transmitter at the radio's rate
    if (m.stdMode == 126) return makeKappTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // KAPP: its own burst transmitter at the radio's rate
    if (m.stdMode == 127) return makeKaftTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // KAFT: its own file transmitter at the radio's rate
    if (m.stdMode == 124) return makeKaalTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // KAAL: its own transmitter chain at the radio's rate
    if (m.stdMode == 135) return makeKawsTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // KAWS: HF chat / beacon bursts as upper-sideband IQ at the radio's rate
    if (m.id && (std::string(m.id) == "winlinkpkt" || std::string(m.id) == "winlinkardop")) return winlink::makeWinlinkTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // Winlink: one burst of link frames, then it ends
    if (m.id && std::string(m.id) == "meshcore") return makeMeshCoreTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // MeshCore: the node's frames once, then it ends
    if (m.stdMode == 882) return makeCp16TxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // CP16: the text once, as sideband IQ
    if (m.stdMode == 206) return makeEsubghzTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // Flipper Zero Sub-GHz chat: one message, then it ends
    if (m.stdMode == 133) return makeKaitTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // KAIT: a picture burst at the radio's rate
    if (m.stdMode == 150) return makeNfcReaderTxGenerator(r, rateHz > 0 ? rateHz : m.nominalRateHz, err);   // NFC active reader: 100% ASK Miller on a continuous 13.56 MHz carrier (Phase 2, gated)
    const SynthConfig s = cleanSynth(r.synth, m.stdMode);
    std::unique_ptr<TxGenerator> g;
    double native = 0;
    std::function<void(uint8_t*)> fileTs;
    TsFilePace filePace;
    std::string fileNote;
    const bool wantTs = m.stdMode == 0 || m.stdMode == 3 || m.stdMode == 6 || m.stdMode == 8 || m.stdMode == 9 || m.stdMode == 42 || m.stdMode == 743;
    if (wantTs && !r.file.empty()) {
        if (!txOpenMpegTs(r.file, fileTs, fileNote, &filePace)) {
            if (fileNote.empty()) fileNote = "could not use this file as a transport stream; the demo programme is sent";
        }
    } else if (wantTs) fileNote = r.services.empty() && r.name.empty() ? "empty: the built-in demo programme" : "built-in test card with your service names";
    const_cast<TxRequest&>(r).fileNote = fileNote;
    auto ident = [](const TxRequest& r) {
        DemoTsIdentity id;
        if (!r.provider.empty()) id.provider = r.provider;
        if (!r.network.empty()) id.network = r.network;
        id.serviceId = r.serviceId > 0 ? r.serviceId : 1;
        id.programmes = r.mux;
        id.services = r.services;
        if (id.services.empty() && !r.name.empty()) id.services.push_back(r.name);
        return id;
    };
    auto namedTs = [&](std::function<void(uint8_t*)> file, double br) {
        if (file) {   // #722: the file's own timing against the channel: spaced by its PCR with null packets, not played at the channel's speed
            if (!filePace.atRate) return file;
            if (filePace.fileBps > br * 1.001 && br > 1e6) {
                char t[200];
                snprintf(t, sizeof t, ". Warning: the file is %.2f Mbit/s and the channel carries %.2f: it plays slower than real time", filePace.fileBps / 1e6, br / 1e6);
                const_cast<TxRequest&>(r).fileNote += t;
            }
            return filePace.atRate(br > 1e6 ? br : 20e6);
        }
        if (auto gm = generatorMux(r, br > 1e6 ? br : 20e6)) return gm;
        {   // #458: the programmes' video and audio rates against the channel
            std::vector<MuxEncode> e;
            for (const auto& p : r.mux) e.push_back(p.enc);
            const MuxBudget mb = muxBudget(br > 1e6 ? br : 20e6, e);
            if (mb.over) {
                char t[160];
                snprintf(t, sizeof t, ". Warning: the programmes ask for %.2f Mbit/s, the channel carries %.2f: lower their bit rates, or pictures will lag and break up", mb.needBps / 1e6, mb.capBps / 1e6);
                const_cast<TxRequest&>(r).fileNote += t;
            }
        }
        return demoTsSource(br > 1e6 ? br : 20e6, ident(r));
    };
    if (m.stdMode == 0) {
        const double bw = r.bandwidthMhz > 0 ? r.bandwidthMhz : 8;
        native = nativeRateHz(bw);
        if (m.variant == 2) {
            dvbt::Params tp;
            tp.mode = std::clamp(s.dvbtMode, 0, 2); tp.guard = s.dvbtGuard; tp.mod = s.dvbtMod; tp.crHp = tp.crLp = s.dvbtRate;
            tp.hier = std::clamp(s.dvbtHier, 0, 3);
            if (tp.hier) { tp.crLp = std::clamp(s.dvbtRateLp, 0, 4); tp.mod = std::max(tp.mod, (int)dvbt::k16Qam); }   // a hierarchy needs 16-QAM or 64-QAM
            tp.cellIdLength = s.dvbtCellOn; tp.cellId = s.dvbtCellId & 0xFFFF;
            tp.indepth = s.dvbtInDepth && tp.mode != dvbt::k8K;   // annex F: 2K and 4K only
            tp.dvbh = s.dvbtDvbh; tp.timeSlicing = s.dvbtTimeSlicing; tp.mpeFec = s.dvbtMpeFec;
            auto gen = std::make_shared<dvbt::Generator>(tp, namedTs(fileTs, dvbt::netBitrate(tp, native)));
            if (tp.hier) gen->setLpSource(dvbt::testTsSourceNamed(2, r.serviceId > 0 ? r.serviceId + 100 : 101, "ONAIR LP"));   // the low-priority stream: a second test service
            g = std::make_unique<FrameGen>(native, [gen](std::vector<cf32>& f) { gen->nextSymbol(f); }, 0.25f);
        } else {
            // the frame within 250 ms, and T2-Lite within its 4 Mbit/s and time-interleaver memory (t2TxPlan)
            const T2TxPlan plan = t2TxPlan(s.tx, bw);
            TxParams tp = plan.params;
            auto ts = std::make_shared<std::function<void(uint8_t*)>>();   // the padding needs the bit rate, which the generator knows once built
            tp.tsSource = [ts](uint8_t* pk) { (*ts)(pk); };
            auto gen = std::make_shared<T2Generator>(tp);
            *ts = namedTs(fileTs, gen->tsBitrate(native));
            if (plan.capped) {
                std::array<char, 256> b{};
                snprintf(b.data(), b.size(), "T2-Lite: the PLP is held to %.2f Mbit/s (%d of %d FEC blocks a frame: 4 Mbit/s and 2^18 time-interleaver cells, EN 302 755 I.10 and I.8), a transport stream of %.2f Mbit/s",
                         plan.plpBps / 1e6, plan.blocks, plan.blocksFit, plan.tsBps / 1e6);
                const_cast<TxRequest&>(r).fileNote += std::string(r.fileNote.empty() ? "" : "; ") + b.data();
            }
            g = std::make_unique<FrameGen>(native, [gen](std::vector<cf32>& f) { gen->nextFrame(f); }, 0.25f);
        }
    } else if (m.stdMode == 3) {
        const double rr = rateHz > 0 ? rateHz : m.nominalRateHz;
        if (rr < 6.5e6) { err = "ATSC needs at least 6.5 Msps"; return nullptr; }
        g = std::make_unique<AtscGen>(rr, namedTs(fileTs, 19.39e6));
        native = rr;
    } else if (m.stdMode == 8) {
        const double rr = rateHz > 0 ? rateHz : m.nominalRateHz;
        auto ms = makeDvbsSynth(s, rr, namedTs(fileTs, dvbsNetBitrate(dvbs::dvbsConfigFromSynth(s, rr).tx)));
        if (!ms) { char b[200]; snprintf(b, sizeof b, "the %s generator cannot make a signal at %.3f Msps with these options", m.name, rr / 1e6); err = b; return nullptr; }
        g = std::make_unique<SynthGen>(std::move(ms), rr);
        native = rr;
    } else if (m.stdMode == 9) {
        const double rr = rateHz > 0 ? rateHz : m.nominalRateHz;
        auto ms = makeDtmbSynth(s, rr, namedTs(fileTs, dtmbSynthNetBitrate(s)));
        if (!ms) { char b[200]; snprintf(b, sizeof b, "the %s generator cannot make a signal at %.3f Msps with these options", m.name, rr / 1e6); err = b; return nullptr; }
        g = std::make_unique<SynthGen>(std::move(ms), rr);
        native = rr;
    } else if (m.stdMode == 42) {
        const double rr = rateHz > 0 ? rateHz : m.nominalRateHz;
        auto ms = makeDvbcSynth(s, rr, namedTs(fileTs, dvbcSynthNetBitrate(s, rr)));
        if (!ms) { char b[200]; snprintf(b, sizeof b, "the %s generator cannot make a signal at %.3f Msps with these options", m.name, rr / 1e6); err = b; return nullptr; }
        g = std::make_unique<SynthGen>(std::move(ms), rr);
        native = rr;
    } else if (m.stdMode == 743) {
        const double rr = rateHz > 0 ? rateHz : m.nominalRateHz;
        auto ms = makeDvbc2Synth(s, rr, namedTs(fileTs, dvbc2SynthNetBitrate(s)));
        if (!ms) { char b[200]; snprintf(b, sizeof b, "the %s generator cannot make a signal at %.3f Msps with these options", m.name, rr / 1e6); err = b; return nullptr; }
        g = std::make_unique<SynthGen>(std::move(ms), rr);
        native = rr;
    } else if (m.stdMode == 55 && r.variant == 1) {
        const double rr = rateHz > 0 ? rateHz : m.nominalRateHz;
        std::function<void(uint8_t*)> ts;
        std::string note;
        if (!r.file.empty()) txOpenMpegTs(r.file, ts, note, &filePace);
        const_cast<TxRequest&>(r).fileNote = note;
        auto ms = makeDvbsSynth(s, rr, namedTs(ts, dvbsNetBitrate(dvbs::dvbsConfigFromSynth(s, rr).tx)));
        if (!ms) ms = makeModeSynth(m.stdMode, s, rr);
        if (!ms) { err = "QO-100 DATV could not start"; return nullptr; }
        g = std::make_unique<SynthGen>(std::move(ms), rr);
        native = rr;
    } else if (m.stdMode == 6) {
        const double rr = rateHz > 0 ? rateHz : m.nominalRateHz;
        isdbt::Params p;
        p.mode = s.isdbtMode >= 1 && s.isdbtMode <= 3 ? s.isdbtMode : 3; p.guard = s.isdbtGuard >= 0 && s.isdbtGuard <= 3 ? s.isdbtGuard : (int)isdbt::kGi8; p.partial = true;
        p.layer[0].segments = 1; p.layer[0].mod = isdbt::kQpsk; p.layer[0].rate = isdbt::kR23; p.layer[0].ti = 2;
        p.layer[1].segments = 12; p.layer[1].mod = s.isdbtMod >= 0 && s.isdbtMod <= 3 ? s.isdbtMod : (int)isdbt::k64Qam; p.layer[1].rate = s.isdbtRate >= 0 && s.isdbtRate <= 4 ? s.isdbtRate : (int)isdbt::kR34; p.layer[1].ti = 1;
        p.bwMhz = s.isdbtBwMhz == 7 || s.isdbtBwMhz == 8 ? s.isdbtBwMhz : 6;
        auto src = isdbt::singleLayerSource(1, namedTs(fileTs, isdbt::layerBitrate(p, 1) * 0.9));
        auto gen = std::make_shared<isdbt::Generator>(p, src, 1);
        const double nativeIsdb = isdbt::sampleRateFor(p.bwMhz);
        g = std::make_unique<FrameGen>(nativeIsdb, [gen](std::vector<cf32>& f) { gen->nextFrame(f); }, 0.22f);
        native = nativeIsdb;
        if (rr > 0 && std::fabs(rr - native) > 0.5) {
            auto rg = std::make_unique<ResampledGen>(std::move(g), rr);
            if (!rg->configure()) { char b[160]; snprintf(b, sizeof b, "%s cannot be resampled from %.3f to %.3f Msps", m.name, native / 1e6, rr / 1e6); err = b; return nullptr; }
            return rg;
        }
        return g;
    } else {
        const double rr = rateHz > 0 ? rateHz : m.nominalRateHz;
        if (const double need = txMinRateHz(m, r, r.basebandSink); need > 0 && rr < need) { char b[160]; snprintf(b, sizeof b, "%s needs at least %.3g Msps; the radio runs %.3g Msps", m.name, need / 1e6, rr / 1e6); err = b; return nullptr; }
        auto ms = makeTxPayloadSynth(m, r, s, rr);
        if (!ms && m.stdMode == 27 && txPayloadKind(m.id) == TxPayloadKind::Ftx && !txFtxMessage(r).empty()) {
            err = std::string("the message \"") + txFtxMessage(r) + "\" cannot be sent as " + m.name +
                  ": a standard callsign is a prefix, one digit and at most three letters (N0ABC, LY2XYZ), a grid has four characters (KO24), free text is at most 13 characters";
            return nullptr;
        }
        if (!ms && m.stdMode == 27) {   // the HF digital family's demo: the mode chosen (its variant), not whatever modeOpt[0] another mode left (FT8 sent RTTY)
            SynthConfig hs = s;
            hs.modeOpt[0] = m.variant;
            if (auto audio = makeHfdigTestAudio(m.variant, hs))   // a band of several stations: at most 0.5, so that their sum stays under the limiter's knee
                ms = makeHfdigSynthFromAudio(std::move(audio), hs, rr, false, 0.5f);
            if (!ms) ms = makeModeSynth(m.stdMode, hs, rr);
        }
        if (!ms) ms = makeModeSynth(m.stdMode, s, rr);
        if (!ms) { char b[200]; snprintf(b, sizeof b, "the %s generator cannot make a signal at %.3f Msps with these options", m.name, rr / 1e6); err = b; return nullptr; }
        g = std::make_unique<SynthGen>(std::move(ms), rr);
        if (const double ramp = txBurstRampSec(m.id); ramp > 0) g = std::make_unique<TxBurstShaper>(std::move(g), ramp);   // hard-keyed bursts get ramps (tx_shape.h)
        native = rr;
    }
    if (rateHz > 0 && std::fabs(rateHz - native) > 0.5) {
        auto rg = std::make_unique<ResampledGen>(std::move(g), rateHz);
        if (!rg->configure()) { char b[160]; snprintf(b, sizeof b, "%s cannot be resampled from %.3f to %.3f Msps", m.name, native / 1e6, rateHz / 1e6); err = b; return nullptr; }
        return rg;
    }
    return g;
}

double txRequestRate(const TxModeSpec& m, const TxRequest& r, const TxRateLimits& lim) {
    if (r.tune.sampleRate != 0) return r.tune.sampleRate;
    double rate = m.stdMode == 0 ? nativeRateHz(r.bandwidthMhz > 0 ? r.bandwidthMhz : 8) : m.nominalRateHz;
    if (m.stdMode == 6) rate = std::max(rate, (r.synth.isdbtBwMhz >= 7 ? r.synth.isdbtBwMhz : 6) * 1e6 * 1.34);
    if (lim.minHz > 0 && rate < lim.minHz) rate = lim.minHz;
    if (lim.maxHz > 0 && rate > lim.maxHz) rate = lim.maxHz;
    return rate;
}

// ---------------------------------------------------------------- the session


// ---------------------------------------------------------------- level helpers

float txSoftLimit(cf32* x, size_t n, size_t* limited) {
    constexpr float kKnee = 0.9f, kRoom = 1.f - kKnee;
    float peak2 = 0;
    size_t lim = 0;
    for (size_t i = 0; i < n; i++) {
        const float re = x[i].real(), im = x[i].imag();
        if (!std::isfinite(re) || !std::isfinite(im)) { x[i] = cf32(0.f, 0.f); continue; }   // a NaN would reach the DAC as an undefined byte
        const float m2 = re * re + im * im;
        if (m2 > peak2) peak2 = m2;
        if (m2 <= kKnee * kKnee) continue;
        const float m = std::sqrt(m2);
        const float k = (kKnee + kRoom * std::tanh((m - kKnee) / kRoom)) / m;
        x[i] = cf32(re * k, im * k);
        lim++;
    }
    if (limited) *limited = lim;
    return std::sqrt(peak2);
}

TxLevel txMeasure(const cf32* x, size_t n) {
    TxLevel l;
    if (!x || !n) return l;
    double acc = 0;
    float pk = 0;
    for (size_t i = 0; i < n; i++) {
        const float m2 = x[i].real() * x[i].real() + x[i].imag() * x[i].imag();
        acc += m2;
        if (m2 > pk) pk = m2;
    }
    l.peak = std::sqrt(pk);
    l.rms = (float)std::sqrt(acc / (double)n);
    return l;
}

double txOccupiedBandwidthHz(const std::vector<float>& db, double rateHz) {
    const size_t n = db.size();
    if (n < 8 || rateHz <= 0) return 0;
    std::vector<double> p(n);
    double tot = 0;
    for (size_t i = 0; i < n; i++) { p[i] = std::pow(10.0, db[i] / 10.0); tot += p[i]; }
    if (tot <= 0) return 0;
    // 99%: drop 0.5% of the power from each edge of the span (DC at bin 0: bins n/2.. are negative frequencies)
    std::vector<double> q(n);   // in frequency order, lowest first
    for (size_t i = 0; i < n; i++) q[i] = p[(i + n / 2) % n];
    double lo = 0, hi = 0;
    size_t a = 0, b = n - 1;
    while (a < b && lo + q[a] <= tot * 0.005) lo += q[a++];
    while (b > a && hi + q[b] <= tot * 0.005) hi += q[b--];
    return (double)(b - a + 1) / (double)n * rateHz;
}

std::string txRangeInfo(const DeviceInfo& d, double hz) {
    if (d.maxFreqHz <= d.minFreqHz || hz <= 0) return "";
    if (hz >= d.minFreqHz && hz <= d.maxFreqHz) return "";
    char b[256];
    snprintf(b, sizeof b, "%s is specified for %.3f to %.3f MHz; %.6f MHz is outside that. It is sent anyway: the radio decides what comes out.", d.name.c_str(), d.minFreqHz / 1e6, d.maxFreqHz / 1e6, hz / 1e6);
    return b;
}

std::string txRadioLabel(const DeviceInfo& d) {
    std::string n = !d.txName.empty() ? d.txName : d.name;
    for (const char* suf : {" (native, experimental)", " (native)"}) {
        const std::string t = suf;
        if (n.size() > t.size() && n.compare(n.size() - t.size(), t.size(), suf) == 0) n.erase(n.size() - t.size());
    }
    return n;
}

std::string txUnavailableReason(const DeviceInfo& d) {
    if (d.canTransmit) return "";
    const std::string n = txRadioLabel(d);
    switch (d.kind) {
    case DeviceInfo::Synthetic: return "the test signal is not a radio";
    case DeviceInfo::File: return "a recording is not a radio";
    case DeviceInfo::Audio: return "a sound card is not a radio";
    case DeviceInfo::Hamlib: return n + " is controlled through CAT only: OnAir SDR has no transmit path for it";
    default: break;
    }
    const std::string& b = d.board;
    if (b == "rtlsdr" || b == "rtltcp") return "RTL-SDR dongles can only receive";
    if (b == "airspy" || b == "airspyhf") return n + " cannot transmit: Airspy radios are receive-only";
    if (b == "sdrplay" || b == "mirics") return n + " cannot transmit: SDRplay radios and Mirics sticks are receive-only";
    if (b == "usrp") return n + " cannot transmit in this build: the installed UHD has no transmit functions (UHD 3.15 or newer is needed)";
    if (b == "bladerf" || b == "lime") return n + " cannot transmit through its native driver here: it is receive-only in OnAir SDR; install its SoapySDR module to transmit";
    if (d.kind == DeviceInfo::HackRF) return n + " cannot transmit in this build: no transmit path for this driver";
    return n + " cannot transmit in this build: it is receive-only in OnAir SDR (no transmit channel was found)";
}

std::vector<int> txRadioChoices(const std::vector<DeviceInfo>& devs) {
    std::vector<int> v;
    std::vector<std::string> seen;
    for (int i = 0; i < (int)devs.size(); i++) {
        const DeviceInfo& d = devs[(size_t)i];
        if (!d.isRadio() || !d.canTransmit) continue;
        if (!d.txName.empty()) {   // several receive entries of one device: listed once
            const std::string key = d.txName + "|" + d.nativeArgs.substr(0, d.nativeArgs.find('#'));
            if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
            seen.push_back(key);
        }
        v.push_back(i);
    }
    return v;
}

std::vector<int> txReceiveOnlyRadios(const std::vector<DeviceInfo>& devs) {
    std::vector<int> v;
    std::vector<std::string> seen;
    for (int i = 0; i < (int)devs.size(); i++) {
        const DeviceInfo& d = devs[(size_t)i];
        if (!d.isRadio() || d.canTransmit) continue;
        const std::string key = txRadioLabel(d);   // the RX inputs of one radio are one radio
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        v.push_back(i);
    }
    return v;
}

namespace {
// takes samples at the pace of the rate it was opened with and sends them nowhere
class NullTxSink : public TxSink {
public:
    bool open(const TxTune& t, std::string&) override { rate_ = t.sampleRate > 0 ? t.sampleRate : 1e6; next_ = std::chrono::steady_clock::now(); open_ = true; return true; }
    bool write(const cf32*, size_t n, std::string&) override {
        const auto now = std::chrono::steady_clock::now();
        if (next_ < now - std::chrono::milliseconds(200)) next_ = now;   // do not "catch up" after a stall
        next_ += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>((double)n / rate_));
        std::this_thread::sleep_until(next_);
        return true;
    }
    bool retune(const TxTune&, std::string&) override { return true; }
    void close() override { open_ = false; }
    double sampleRate() const override { return rate_; }
    std::string name() const override { return "test (no RF)"; }
private:
    double rate_ = 1e6;
    bool open_ = false;
    std::chrono::steady_clock::time_point next_;
};
}
std::unique_ptr<TxSink> makeNullTxSink() { return std::make_unique<NullTxSink>(); }

// ---------------------------------------------------------------- the session

namespace {
constexpr size_t kBlock = 1 << 15;
std::string mhzText(double hz) { char b[48]; snprintf(b, sizeof b, "%.6f MHz", hz / 1e6); return b; }
}
double txMinRateHz(const TxModeSpec& m, const TxRequest& r, bool baseband) {
    double minimum = m.minRateHz;
    // Generators that refuse a rate below their own (checked at 48 kHz, tests/source/test_tx_rate.cpp): the narrow rule does not apply to them
    const bool ownMinimum = m.stdMode == 11 || m.stdMode == 17 || m.stdMode == 26 || m.stdMode == 63 || m.stdMode == 81;   // DMR 1 Msps, marine, APRS / packet / Winlink packet, CubeSat, TETRAPOL
    if (baseband && !ownMinimum && m.stdMode != 0 && m.stdMode != 6) {   // the radio's minimum is an SDR rule: the signal needs only its own bandwidth
        if (const ModeTuning* mt = modeTuning(m.stdMode); mt && mt->bandwidthMhz > 0) minimum = std::min(minimum, mt->bandwidthMhz * 1e6 * 1.1);
    }
    if (m.stdMode == 0) minimum = std::max(minimum, (r.bandwidthMhz > 0 ? r.bandwidthMhz : 8) * 1e6);
    if (m.stdMode == 6) minimum = std::max(minimum, (r.synth.isdbtBwMhz >= 7 ? r.synth.isdbtBwMhz : 6) * 1e6);
    return minimum;
}
namespace {
std::string manualRateProblem(const TxModeSpec& m, const TxRequest& r, const TxRateLimits& lim) {
    const double rate = r.tune.sampleRate;
    if (rate == 0) return {};
    if (!std::isfinite(rate) || rate <= 0) return "TX sample rate must be a finite positive number, or 0 for automatic";
    char b[256];
    if ((lim.minHz > 0 && rate < lim.minHz) || (lim.maxHz > 0 && rate > lim.maxHz)) {
        snprintf(b, sizeof b, "requested TX rate %.6g Msps is outside the radio's range (minimum %.6g, maximum %.6g Msps; 0 means unknown)", rate / 1e6, lim.minHz / 1e6, lim.maxHz / 1e6);
        return b;
    }
    const double minimum = txMinRateHz(m, r, r.basebandSink);
    if (!r.carrierTune && rate < minimum) {
        snprintf(b, sizeof b, "%s needs at least %.6g Msps; requested TX rate is %.6g Msps", m.name, minimum / 1e6, rate / 1e6);
        return b;
    }
    return {};
}
}

void TxSession::note(const std::string& s) {
    std::function<void(const std::string&)> cb;
    std::string line;
    {
        std::lock_guard<std::mutex> lk(mu_);
        const time_t now = time(nullptr);
        char b[32];
        struct tm tmv;
        dect2::localTime(now, &tmv);
        strftime(b, sizeof b, "%H:%M:%S ", &tmv);
        line = std::string(b) + s;
        log_.push_back(line);
        if (log_.size() > 500) log_.erase(log_.begin(), log_.begin() + 100);
        cb = cb_;
    }
    if (cb) cb(line);
}

void TxSession::fail(const std::string& why) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (failed_) return;
        error_ = why;
        failed_ = true;
    }
    note("TRANSMISSION STOPPED: " + why);
}

// closes the radio once (the sender thread does it when a pass ends, stop() does it otherwise)
void TxSession::closeSink() {
    if (sink_ && !sinkClosed_.exchange(true)) {
        sink_->close();
        if (rfOn_.exchange(false)) dect2::mapguard::txEnd();   // the map guard holds uploads for 10 minutes from now
    }
}

bool TxSession::start(std::unique_ptr<TxSink> sink, const TxRequest& r, const TxRateLimits& lim, std::string& err) {
    stop();
    std::lock_guard<std::mutex> ctl(ctl_);
    if (!sink) { err = "this radio has no transmit path in OnAir SDR"; return false; }
    const TxModeSpec* mode = txModeById(r.modeId);
    if (!mode) { err = "this mode cannot be transmitted by OnAir SDR"; return false; }
    dry_ = sink->name() == "test (no RF)";
    sink_ = std::move(sink);
    req_ = r;
    carrierTune_ = r.carrierTune;
    audio_.reset();
    video_.reset();
    stop_ = false; genDone_ = false; failed_ = false; finished_ = false; sent_ = 0; under_ = 0; limited_ = 0; madeTotal_ = 0; error_.clear();
    senderDone_ = false; sinkClosed_ = false; peak_ = 0; rms_ = 0; audioPeak_ = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        q_.clear(); pool_.clear();
        tap_.clear(); tapPos_ = 0; tapHave_ = 0;
        log_.clear();
    }
    {
        std::lock_guard<std::mutex> lk(rtMu_);
        rtPending_ = false; rtDone_ = false;
    }
    req_.basebandSink = sink_->basebandOnly();
    const std::string rateProblem = manualRateProblem(*mode, req_, lim);
    if (!rateProblem.empty()) { err = rateProblem; note("could not start: " + err); sink_.reset(); return false; }
    TxTune t = r.tune;
    t.sampleRate = txRequestRate(*mode, r, lim);
    if (sink_->takesIq()) t.offsetHz += txModeTuneOffsetHz(*mode);   // the signal sits tuneOffsetHz below the radio's centre: the dial frequency (#351)
    if (!sink_->open(t, err)) { note("could not start: " + err); sink_.reset(); return false; }
    rate_ = sink_->sampleRate() > 0 ? sink_->sampleRate() : t.sampleRate;
    iq_.reset();
    if (const TxIqStreamConfig ic = txIqStreamConfig(); ic.enabled) {   // the IQ on TCP (also in a dry run); a problem here is a warning, never a refusal
        auto st = std::make_unique<TxIqStream>();
        std::string ie;
        if (st->start(ic, rate_, r.tune.centerHz, r.modeId, ie)) { iq_ = std::move(st); note("IQ stream on TCP port " + std::to_string(iq_->port()) + " (" + txIqFormatName(ic.format) + ")" + (ie.empty() ? "" : "; " + ie)); }
        else note("warning: the IQ stream on TCP port " + std::to_string(ic.port) + " could not start: " + ie);
    }
    // Allow small hardware rounding, but never silently replace a manual Fs with
    // a different clock (for example the faster rate of an already-running RX).
    if (r.tune.sampleRate != 0 && std::fabs(rate_ - t.sampleRate) > std::max(1.0, t.sampleRate * 1e-4)) {
        char b[256];
        snprintf(b, sizeof b, "the radio runs at %.6g Msps, not the requested TX rate %.6g Msps; select a supported rate (if RX shares this radio, use its rate)", rate_ / 1e6, t.sampleRate / 1e6);
        err = b; note("could not start: " + err); sink_->close(); sink_.reset(); return false;
    }
    if (txModeNeedsAudio(*mode, req_) && !req_.carrierTune) {
        audio_ = std::make_unique<AudioIn>();
        AudioIn::Kind k = AudioIn::Tone;
        if (req_.audioSrc == 0) k = AudioIn::Mic;
        else if (req_.audioSrc == 1) k = AudioIn::File;
        else if (req_.audioSrc == 3) k = AudioIn::Silence;
        std::string aerr;
        const std::string arg = k == AudioIn::Mic ? req_.audioDevice : req_.file;
        if (k == AudioIn::File && arg.empty()) aerr = "no audio file was chosen";
        if (!aerr.empty() || !audio_->start(k, 48000, arg, req_.toneHz > 0 ? req_.toneHz : 1000, aerr)) {
            if (k == AudioIn::Mic) { err = aerr; note("could not start: " + err); closeSink(); sink_.reset(); audio_.reset(); return false; }
            if (k == AudioIn::File) note("audio file not used: " + aerr + "; a 1 kHz tone is sent instead");
            audio_->start(AudioIn::Tone, 48000, {}, req_.toneHz > 0 ? req_.toneHz : 1000, aerr);
        }
        if (int gid = 0; audio_->kind() == AudioIn::File && vgen::parseGeneratorSpec(arg, gid))
            note("sound: video generator " + std::to_string(gid) + " (live; silence while it is not sending to the transmitter)");
        audio_->setMuted(req_.audioMute);
        audio_->setGain(req_.micGain > 0 ? req_.micGain : 1.f);
        if (audio_->kind() == AudioIn::File && sink_->name() == "IQ file" && audio_->fileSeconds() > 0) {   // into a file: the audio file is sent once, then the file is closed
            req_.loop = false;
            req_.onceSeconds = audio_->fileSeconds() + 1.5;
            note("IQ file: the audio file is sent once");
        }
        req_.pullAudio = [this](float* st, int n) { return audio_ ? audio_->read(st, n) : 0; };
    }
    if (!req_.carrierTune && mode->stdMode == 10 && req_.videoSrc > 0) {
        video_ = std::make_unique<VideoIn>();
        std::string verr;
        const VideoIn::Kind vk = req_.videoSrc == 2 ? VideoIn::Camera : VideoIn::File;
        const std::string varg = vk == VideoIn::Camera ? req_.videoDevice : req_.file;
        if (!video_->start(vk, varg, verr)) {
            if (vk == VideoIn::Camera) { err = verr; note("could not start: " + err); closeSink(); sink_.reset(); audio_.reset(); video_.reset(); return false; }
            video_.reset();
            note("video file not used: " + verr + "; the test card is sent instead");
        } else {
            const int waitMs = sink_->name() == "IQ file" ? 500 : 0;   // into a file the signal runs ahead of the clock: the picture waits for its frame
            req_.pullVideo = [this, waitMs](double t, int w, int h, float* y, float* u, float* v) { if (!video_) return false; video_->setClock(t, waitMs); return video_->copyYuv(w, h, y, u, v); };
            req_.pullAspect = [this]() { return video_ && video_->height() > 0 ? (double)video_->width() / (double)video_->height() : 0.0; };
        }
    }
    try {
        gen_ = makeTxGenerator(*mode, req_, rate_, err);
    } catch (const std::exception& e) {
        gen_.reset();
        err = std::string("the generator failed to start: ") + e.what();
    }
    if (!gen_ && req_.carrierTune) { err.clear(); gen_.reset(); }
    if (!gen_ && !req_.carrierTune) {
        note("could not start: " + err);
        closeSink(); sink_.reset();
        if (audio_) { audio_->stop(); audio_.reset(); }
        if (video_) { video_->stop(); video_.reset(); }
        return false;
    }
    gen_ = std::make_unique<CarrierGate>(std::move(gen_), &carrierTune_, rate_);
    maxQ_ = std::max<size_t>(8, (size_t)(rate_ * 0.25 / kBlock));
    running_ = true;
    started_ = true;
    if (!dry_ && sink_->name() != "IQ file") {   // a real transmission: the map guard holds the uploads and remembers what was sent (net/map_guard.h)
        rfOn_ = true;
        dect2::mapguard::txBegin();
        for (const auto& id : dect2::mapguard::identitiesOf(req_.callsign, req_.dest, req_.name, req_.address, req_.text)) dect2::mapguard::noteSent(id);
    }
    char b[400];
    snprintf(b, sizeof b, "%s %s on %s, %.3f Msps, gain %.1f dB%s, %s", dry_ ? "TEST (no RF)" : "TRANSMITTING", mode->name, mhzText(r.tune.centerHz).c_str(), rate_ / 1e6, r.tune.gainDb, r.tune.ampOn ? " + amplifier" : "",
             r.loop ? "until stopped" : (std::to_string(r.onceSeconds).substr(0, std::to_string(r.onceSeconds).find('.') + 2) + " s, one pass").c_str());
    note(b);
    if (req_.carrierTune) note("CARRIER TUNE (unmodulated, for adjusting the transmission — not a message)");
    gen_t_ = dect2::namedThread("onair-txgen", [this] { generatorLoop(); });
    send_t_ = dect2::namedThread("onair-txsend", [this] { senderLoop(); });
    return true;
}

// the output stage every mode shares (out.* keys): a trim in dB, a raised-cosine fade-in over the first samples so that the key-up does not
// click (kTxDefaultRampMs when the key is not set), and an I / Q swap that mirrors the spectrum
void txOutputStage(const TxRequest& r, cf32* x, size_t n, uint64_t firstSample, double rateHz) {
    const float trim = (float)std::pow(10.0, r.o("out.trimDb", 0) / 20.0);
    const uint64_t ramp = (uint64_t)std::max(0.0, r.o("out.rampMs", kTxDefaultRampMs) * 1e-3 * rateHz);
    const bool swapIq = r.o("out.swapIq", 0) > 0.5;
    if (!(trim == 1.f && (!ramp || firstSample >= ramp) && !swapIq)) {
        for (size_t i = 0; i < n; i++) {
            float g = trim;
            if (firstSample + i < ramp) g *= 0.5f - 0.5f * (float)std::cos(math::kPi * (double)(firstSample + i) / (double)ramp);
            const cf32 v = x[i] * g;
            x[i] = swapIq ? cf32(v.imag(), v.real()) : v;
        }
    }
    // the IQ correction of the radio (its calibration or the Advanced values): last, so it corrects the radio's own mixer whatever the signal and the trim are
    txIqCorrect(x, n, r.o("out.iqGainDb", 0), r.o("out.iqPhaseDeg", 0), r.o("out.dcI", 0), r.o("out.dcQ", 0));
}

void TxSession::generatorLoop() {
    uint64_t limit = req_.loop ? ~0ull : (uint64_t)(std::max(0.1, req_.onceSeconds) * rate_);
    if (const double tot = txTimeoutSec(req_); tot > 0) {   // the operator's timeout timer (tx_control.h): ends any transmission, with the key-down fade
        const uint64_t totN = (uint64_t)std::max<double>(1.0, tot * rate_);
        if (totN < limit) { limit = totN; note("timeout timer: the transmission ends after " + std::to_string((int)std::lround(tot)) + " s"); }
    }
    uint64_t made = 0;
    try {
        while (!stop_ && !senderDone_ && made < limit) {
            const size_t n = (size_t)std::min<uint64_t>(kBlock, limit - made);
            std::vector<cf32> blk;
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (!pool_.empty()) { blk = std::move(pool_.back()); pool_.pop_back(); }
            }
            blk.resize(n);
            gen_->generate(blk.data(), n);
            txOutputStage(req_, blk.data(), n, made, rate_);
            if (limit != ~0ull) {   // one pass or the timeout: the same raised-cosine fade at the end, so that the key-down does not click either
                const uint64_t fade = (uint64_t)(std::min(500.0, std::max(0.0, req_.o("out.rampMs", kTxDefaultRampMs))) * 1e-3 * rate_);   // a long soft start does not make a long key-down
                for (size_t i = 0; i < n; i++) {
                    const uint64_t left = limit - (made + i);   // samples still to come, this one included (>= 1)
                    if (left <= fade) blk[i] *= 0.5f - 0.5f * (float)std::cos(math::kPi * (double)(left - 1) / (double)fade);
                }
            }
            size_t lim = 0;
            txSoftLimit(blk.data(), n, &lim);   // never above full scale, never NaN, at the last step before the radio
            const TxLevel lv = txMeasure(blk.data(), n);
            peak_ = std::max(lv.peak, peak_.load() * 0.97f);
            rms_ = rms_.load() * 0.7f + lv.rms * 0.3f;
            limited_ += lim;
            madeTotal_ += n;
            if (audio_) audioPeak_ = audio_->peak();
            tapWrite(blk.data(), n);
            made += n;
            std::unique_lock<std::mutex> lk(mu_);
            cvIn_.wait(lk, [&] { return stop_ || senderDone_ || q_.size() < maxQ_; });
            if (stop_ || senderDone_) break;
            q_.push_back(std::move(blk));
            cvOut_.notify_one();
            if (gen_->finished()) break;   // a finite transmission (KAPP, KAFT) has made its last sample
        }
    } catch (const std::exception& e) {
        fail(std::string("the generator stopped: ") + e.what());
    } catch (...) {
        fail("the generator stopped unexpectedly");
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        genDone_ = true;
    }
    cvOut_.notify_all();
}

void TxSession::senderLoop() {
    const bool rt = sink_->realtime();
    // the radio is written in pieces of about 40 ms so that Stop and a retune are heard quickly, whatever the rate
    const size_t piece = std::max<size_t>(1024, std::min<size_t>(kBlock, (size_t)(rate_ * 0.04)));
    {   // fill the queue before the first sample goes out, so that the start is not an underrun: about 150 ms of signal (at least 4 blocks, at most half the queue)
        const size_t need = std::min<size_t>(maxQ_ / 2 + 1, std::max<size_t>(4, (size_t)std::ceil(rate_ * 0.15 / kBlock)));
        std::unique_lock<std::mutex> lk(mu_);
        cvOut_.wait_for(lk, std::chrono::seconds(5), [&] { return stop_ || genDone_ || q_.size() >= need; });
    }
    uint64_t lastReported = 0;
    auto lastReport = std::chrono::steady_clock::now();
    bool ok = true;
    auto applyRetune = [&] {
        TxTune t;
        {
            std::lock_guard<std::mutex> lk(rtMu_);
            if (!rtPending_) return;
            t = rtTune_;
        }
        std::string e;
        const bool r = sink_->retune(t, e);
        {
            std::lock_guard<std::mutex> lk(rtMu_);
            rtPending_ = false; rtDone_ = true; rtOk_ = r; rtErr_ = e;
        }
        rtCv_.notify_all();
    };
    cf32 last(0.f, 0.f);   // the last sample the radio was given
    while (!stop_ && ok) {
        applyRetune();
        std::vector<cf32> blk;
        bool underrun = false;
        {
            std::unique_lock<std::mutex> lk(mu_);
            for (;;) {
                if (stop_) break;
                if (!q_.empty()) { blk = std::move(q_.front()); q_.pop_front(); cvIn_.notify_one(); break; }
                if (genDone_) break;
                if (rt) { underrun = true; break; }   // the radio runs on: what it gets when nothing is ready is silence, counted
                cvOut_.wait_for(lk, std::chrono::milliseconds(5));
            }
        }
        if (stop_) break;
        if (blk.empty() && !underrun) break;   // the generator is done and the queue is empty: one pass finished
        if (underrun) { blk.assign(kBlock / 8, cf32(0.f, 0.f)); under_++; }
        for (size_t off = 0; off < blk.size() && !stop_; off += piece) {
            const size_t m = std::min(piece, blk.size() - off);
            std::string e;
            if (!sink_->write(blk.data() + off, m, e)) { fail(e); ok = false; break; }
            if (iq_) iq_->push(blk.data() + off, m);
            if (!underrun) sent_ += m;
            last = blk[off + m - 1];
            applyRetune();
        }
        if (!underrun && !blk.empty()) {   // give the block back for the generator to refill (no allocation per block)
            std::lock_guard<std::mutex> lk(mu_);
            if (pool_.size() < 4) pool_.push_back(std::move(blk));
        }
        const auto now = std::chrono::steady_clock::now();
        if (under_ != lastReported && now - lastReport > std::chrono::seconds(2)) {
            note("the generator fell behind: " + std::to_string(under_.load() - lastReported) + " gap(s) of silence sent");
            lastReported = under_;
            lastReport = now;
        }
    }
    if (stop_ && ok && rt && std::norm(last) > 0) {   // Stop on a radio: a 2 ms raised-cosine fade from the last sample, not a step (stop() returns after it)
        std::vector<cf32> tail((size_t)std::max(16.0, std::min(8192.0, rate_ * 0.002)));
        for (size_t i = 0; i < tail.size(); i++) tail[i] = last * (0.5f + 0.5f * (float)std::cos(math::kPi * (double)(i + 1) / (double)tail.size()));
        std::string e;
        sink_->write(tail.data(), tail.size(), e);
    }
    if (!stop_) {   // finished or failed on its own: the transmitter goes off now
        closeSink();
        if (!failed_) {
            char b[160];
            snprintf(b, sizeof b, "transmission finished: %.1f s sent", (double)sent_ / rate_);
            note(b);
            std::lock_guard<std::mutex> lk(mu_);
            finished_ = true;
        }
        running_ = false;
    }
    senderDone_ = true;
    {   // a retune waiting for this thread is answered
        std::lock_guard<std::mutex> lk(rtMu_);
        if (rtPending_) { rtPending_ = false; rtDone_ = true; rtOk_ = false; rtErr_ = "the transmission has ended"; }
    }
    rtCv_.notify_all();
    cvIn_.notify_all();
}

bool TxSession::retune(const TxTune& t, std::string& err) {
    std::lock_guard<std::mutex> ctl(ctl_);
    if (!started_ || !running_ || senderDone_) { err = "nothing is being sent"; return false; }
    std::unique_lock<std::mutex> lk(rtMu_);
    rtTune_ = t; rtTune_.sampleRate = rate_;
    if (const TxModeSpec* md = txModeById(req_.modeId); md && sink_ && sink_->takesIq()) rtTune_.offsetHz += txModeTuneOffsetHz(*md);   // as at start (#351)
    rtPending_ = true; rtDone_ = false;
    if (!rtCv_.wait_for(lk, std::chrono::seconds(3), [&] { return rtDone_; })) { rtPending_ = false; err = "the radio did not answer the change in time"; return false; }
    err = rtErr_;
    if (rtOk_) {
        char b[160];
        snprintf(b, sizeof b, "retuned: %s, gain %.1f dB", mhzText(t.centerHz).c_str(), t.gainDb);
        lk.unlock();
        req_.tune = t;
        note(b);
    }
    return rtOk_;
}

void TxSession::stop() {
    std::lock_guard<std::mutex> ctl(ctl_);
    if (!started_) { sink_.reset(); return; }
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cvIn_.notify_all();
    cvOut_.notify_all();
    rtCv_.notify_all();
    if (gen_t_.joinable()) gen_t_.join();
    if (send_t_.joinable()) send_t_.join();
    const bool wasRunning = running_.exchange(false);
    closeSink();     // no sample goes out after this
    if (wasRunning && !failed_) {
        char b[160];
        snprintf(b, sizeof b, "transmission stopped: %.1f s sent, %llu gap(s) of silence", rate_ > 0 ? (double)sent_ / rate_ : 0.0, (unsigned long long)under_.load());
        note(b);
    }
    sink_.reset();
    iq_.reset();
    gen_.reset();
    if (audio_) { audio_->stop(); audio_.reset(); }
    if (video_) { video_->stop(); video_.reset(); }
    carrierTune_ = false;
    started_ = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        tap_.clear(); tap_.shrink_to_fit(); tapPos_ = 0; tapHave_ = 0;
        q_.clear(); pool_.clear(); pool_.shrink_to_fit();
    }
}

void TxSession::tapWrite(const cf32* x, size_t n) {
    if (!x || !n || rate_ <= 0) return;
    const size_t cap = (size_t)std::max<double>(n, std::min(rate_ * 0.5, 1e6));
    std::lock_guard<std::mutex> lk(mu_);
    if (tap_.size() != cap) { tap_.assign(cap, cf32(0.f, 0.f)); tapPos_ = 0; tapHave_ = 0; }
    if (n >= cap) { x += n - cap; n = cap; }   // only the newest cap samples can matter
    const size_t first = std::min(n, cap - tapPos_);
    std::memcpy(tap_.data() + tapPos_, x, first * sizeof(cf32));
    if (n > first) std::memcpy(tap_.data(), x + first, (n - first) * sizeof(cf32));
    tapPos_ = (tapPos_ + n) % cap;
    tapHave_ = std::min(cap, tapHave_ + n);
}

void TxSession::copyTap(std::vector<cf32>& out, double& rateHz) const {
    std::lock_guard<std::mutex> lk(mu_);
    rateHz = rate_;
    if (!tapHave_ || tap_.empty()) { out.clear(); return; }
    out.resize(tapHave_);
    const size_t cap = tap_.size();
    const size_t start = tapHave_ < cap ? 0 : tapPos_;
    const size_t first = std::min(tapHave_, cap - start);
    std::memcpy(out.data(), tap_.data() + start, first * sizeof(cf32));
    if (tapHave_ > first) std::memcpy(out.data() + first, tap_.data(), (tapHave_ - first) * sizeof(cf32));
}

void TxSession::setCarrierTune(bool on) {
    const bool was = carrierTune_.exchange(on);
    if (on && !was) note("CARRIER TUNE (unmodulated, for adjusting the transmission — not a message)");
    else if (!on && was) note("carrier tune off: payload resumed");
}

TxSession::Stats TxSession::stats() const {
    Stats s;
    s.samples = sent_;
    s.underruns = under_;
    s.rateHz = rate_;
    s.seconds = rate_ > 0 ? (double)sent_ / rate_ : 0;
    s.peak = peak_;
    s.rms = rms_;
    s.audioPeak = audioPeak_;
    const uint64_t made = madeTotal_;
    s.limitedPct = made ? 100.0 * (double)limited_.load() / (double)made : 0;
    std::lock_guard<std::mutex> lk(mu_);
    s.queued = q_.size();
    s.queueMax = maxQ_;
    s.failed = failed_;
    s.finished = finished_;
    s.error = error_;
    s.carrierTune = carrierTune_.load();
    s.fileNote = req_.fileNote;
    return s;
}

std::vector<std::string> TxSession::log() const {
    std::lock_guard<std::mutex> lk(mu_);
    return log_;
}

} // namespace dect2
