// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Placing and configuring one receiver inside a running engine (configureReceiver, muteReceiver, placeReceiver...) and the
// rules for which modes may run as the second receiver.
#include "dect2/engine/engine.h"
#include "engine_internal.h"
#include "dect2/source/converter.h"
#include "dect2/net/share.h"
#include "dect2/engine/device_claims.h"
#include "dect2/hfdig/hfdig_ftx.h"
#include "dect2/hfdig/hfdig_kbd.h"
#include "dect2/engine/rate_choice.h"
#include "dect2/dvbt/dvbt.h"
#include "dect2/isdbt/isdbt.h"
#include "dect2/engine/modes.h"
#include "dect2/t2/t2rx.h"
#include <chrono>
#include "dect2/common/platform.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstdint>
#include <map>
#include <mutex>
#include <atomic>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace dect2 {

bool Engine::secondaryAllowed(int m) {
    switch (m) {
    case 11: case 13: case 15: case 16: case 17: case 18: case 19: case 20: case 22: case 25: case 26: case 27: case 28: case 29: case 30: case 31:
    case 32: case 33: case 35: case 36: case 37: case 38: case 39: case 40: case 45: case 47: case 48: case 51: case 52: case 57: case 60:
    case 61: case 63:
    // the narrow-channel modes added later (each has its configureReceiver / placeReceiver / pollMode case and a test signal that decodes beside another mode)
    case 65: case 67: case 68: case 71: case 72: case 73: case 74: case 76: case 77: case 78: case 79: case 80: case 81: case 82: case 83: case 84:
    case 182:   // P25 Phase 2: the voice channel the trunking follower opens beside the Phase 1 control channel
        return true;
    default:
        return false;
    }
}

bool Engine::secondaryAllowed(int m, int pri) { return secondaryAllowed(m) || (m == 8 && pri == 55); }

std::string Engine::secondaryCheck(int pri, int sec, double centreHz, double rateHz, double secHz, double chanHz) {
    const ModeTuning* st = modeTuning(sec);
    const ModeTuning* pt = modeTuning(pri);
    const std::string name = st ? st->name : "This mode";
    if (!secondaryAllowed(sec, pri) || !st) {
        const char* why;
        switch (sec) {
        case 8:
            why = "its transport stream and picture belong to the first mode, except beside QO-100"; break;
        case 14: case 34: case 41: case 43: case 44: case 50: case 53: case 54: case 59: case 69:
            why = "it tunes the radio, scans or takes the whole capture by itself"; break;
        case 7: case 12: case 23: case 24:
            why = "its station list and sound belong to the first mode"; break;
        case 21: case 46: case 55: case 56: case 58: case 64: case 70: case 75:
            why = "it needs the radio's whole band for itself"; break;
        default:
            why = "it makes a transport stream or a picture, which only the first mode can show"; break;
        }
        return name + " cannot run as a second mode: " + why;
    }
    if (pri == sec || activeStdFor(pri) == activeStdFor(sec)) return name + " is already the first mode";
    if (pri == 44 || pri == 50) return std::string("no second mode beside ") + (pt ? pt->name : "this mode") + ": it retunes the radio itself";
    char b[400];
    if (rateHz > 0 && rateHz < st->minSampleRate - 1) {
        snprintf(b, sizeof b, "%s needs at least %.2f Msps (the radio runs at %.2f Msps)", name.c_str(), st->minSampleRate / 1e6, rateHz / 1e6);
        return b;
    }
    // the channel (its width around its frequency) inside the part of the capture the filters keep
    const double off = std::fabs(secHz - centreHz);
    const double need = off + (chanHz > 0 ? chanHz : st->bandwidthMhz * 1e6) * 0.5;
    if (rateHz > 0 && need > 0.45 * rateHz) {
        snprintf(b, sizeof b, "%s at %.3f MHz lies %.3f MHz from the centre of the capture (%.3f MHz): it needs %.1f Msps or more, the radio runs at %.2f Msps. "
                 "Raise the sample rate or tune the first mode nearer", name.c_str(), secHz / 1e6, off / 1e6, centreHz / 1e6, need / 0.45 / 1e6, rateHz / 1e6);
        return b;
    }
    return "";
}

void Engine::setDecodeShiftHz(double hz) {
    if (std::fabs(hz - decodeShiftHz_.load()) < 0.5) return;
    decodeShiftHz_ = hz;
    decodeMix_.set(hz, rate_.load());   // after the offset resampler: at the receiver's rate
    resetReq_ = true;
}

// A recording: the tune frequency is the VFO; its offset from the recording's centre is the decode shift, kept inside the usable span
void Engine::fileFollowVfo(const TuneSettings& t) {
    const double c = fileCentreHz_.load(), r = rate_.load();
    if (c <= 0) return;
    const double lim = 0.45 * r;
    setDecodeShiftHz(r > 0 ? std::min(lim, std::max(-lim, t.centerHz - c)) : 0.0);
}

void Engine::setFileVfoHz(double hz) {
    if (fileCentreHz_.load() <= 0) return;
    TuneSettings t;
    { std::lock_guard<std::mutex> lk(tuneMu_); lastTune_.centerHz = hz; t = lastTune_; }
    fileFollowVfo(t);
}

void Engine::setFileCentreHz(double hz) {
    if (!(hz > 0) || fileCentreHz_.load() <= 0) return;
    TuneSettings t;
    { std::lock_guard<std::mutex> lk(tuneMu_); t = lastTune_; }
    fileCentreHz_ = hz;
    t.centerHz = hz + decodeShiftHz_.load();
    { std::lock_guard<std::mutex> lk(tuneMu_); lastTune_ = t; }
}

double Engine::captureCentreHz() const {
    TuneSettings t;
    DeviceInfo::Kind k;
    { std::lock_guard<std::mutex> lk(tuneMu_); t = lastTune_; k = lastDev_.kind; }
    if (k == DeviceInfo::File && fileCentreHz_.load() > 0) return fileCentreHz_.load();   // a recording: its own centre, whatever the VFO
    if (k == DeviceInfo::File || k == DeviceInfo::Audio || k == DeviceInfo::Hamlib) return t.centerHz;   // dial frequency (sound card / Hamlib + audio IQ)
    const ModeTuning* mt = modeTuning(stdMode_.load());
    return t.centerHz + (mt && !noTuneOffset_.load() ? mt->tuneOffsetHz : 0);   // the radio's centre (with offset tuning the samples are shifted back to it)
}

// The receivers that can run as the second mode, set up for a sample rate (start() does it for all of them at the capture's)
void Engine::configureReceiver(int a, double r) {
    switch (a) {
    case 7: rxDvbs_.configure(r); break;   // the second mode beside QO-100 only
    case 10: rxDmr_.configure(r); break;
    case 12: rxAdsb_.configure(r); break;
    case 14: rxSonde_.configure(r); break;
    case 15: rxAis_.configure(r); break;
    case 16: rxMarine_.configure(r); break;
    case 17: rxAcars_.configure(r); break;
    case 18: rxInmc_.configure(r); break;
    case 19: rxAero_.configure(r); break;
    case 21: rxMesh_.configure(r); break;
    case 24: rxPager_.configure(r); break;
    case 25: rxPacket_.configure(r); break;
    case 26: rxHfdig_.configure(r); break;
    case 27: rxAirband_.configure(r); break;
    case 28: rxVdl2_.configure(r); break;
    case 29: rxIsm_.configure(r); break;
    case 30: rxNdb_.configure(r); break;
    case 122: rxDme_.configure(r); break;
    case 120: rxSitor_.configure(r); break;
    case 31: rxVor_.configure(r); break;
    case 32: rxM17_.configure(r); break;
    case 34: rxDstar_.configure(r); break;
    case 35: rxCw_.configure(r); break;
    case 36: rxHfdl_.configure(r); break;
    case 37: rxPsk_.configure(r); break;
    case 38: rxJs8_.configure(r); break;
    case 39: rxNxdn_.configure(r); break;
    case 44: rxUplink_.configure(r); break;
    case 46: rxDpmr_.configure(r); break;
    case 47: rxTetra_.configure(r); break;
    case 50: rxAle_.configure(r); break;
    case 51: rxP25_.configure(r); break;
    case 56: rxGeneral_.configure(r); for (auto& g : extraGeneral_) g.configure(r); break;
    case 59: rxTime_.configure(r); break;
    case 60: rxMeteor_.configure(r); break;
    case 62: case 841: case 844: case 847: case 850: case 853: case 856: rxCube_.configure(r); break;
    case 63: rxGs_.configure(r); break;
    case 64: rxVdes_.configure(r); break;
    case 65: rxHrpt_.configure(r); break;
    case 66: rxZb_.configure(r); break;
    case 245: rxTh_.configure(r); break;
    case 67: rxFlarm_.configure(r); break;
    case 301: rxAdsl_.configure(r); rxFlarm_.configure(r); break;
    case 401: case 402: case 403: case 404: case 405: case 406: case 407: case 408: case 409: case 410: case 411: case 412: rxAvRoad_.setVariant(avroad::variantOfActive(a)); rxAvRoad_.configure(r); break;
    case 68: rxHfb_.configure(r); break;
    case 69: rxDji_.configure(r); break;
    case 70: rxNb_.configure(r); break;
    case 71: rxHl_.configure(r); break;
    case 73: rxCd_.configure(r); break;
    case 74: rxWb_.configure(r); break;
    case 75: rxDw_.configure(r); break;
    case 77: rxSame_.configure(r); break;
    case 78: rxAnt_.configure(r); break;
    case 79: rxDect_.configure(r); break;
    case 80: rxTetrapol_.configure(r); break;
    case 81: rxEl_.configure(r); break;
    case 82: rxLbj_.configure(r); break;
    case railway::kKlwActiveStandard: rxKlw_.configure(r); break;
    case railway::kTdcsActiveStandard: rxTdcs_.configure(r); break;
    case horus::kActiveStandard: rxHorus_.configure(r); break;
    case 121: rxDgps_.configure(r); break;
    case 127: rxEloran_.configure(r); break;
    case 149: rxNfc_.configure(r); break;
    case 128: rxMpt_.configure(r); break;
    case 129: rxFusion_.configure(r); break;
    case 141: rxArd_.configure(r); break;
    case 84: rxUat_.configure(r); break;
    case 83: rxVdl4_.configure(r); break;
    case 76: rxMt_.configure(r); break;
    case 72: rxLr_.configure(r); break;
    case 201: rxLw_.configure(r); break;
    case 202: rxLs_.configure(r); break;
    case 204: rxPac_.configure(r); break;
    case 205: rxEsg_.configure(r); break;
    case 206: rxRoshf_.configure(r); break;
    case 207: rxSsdv_.configure(r); break;
    case 208: rxEbi_.configure(r); break;
    case 209: rxInmsat_.configure(r); break;
    case 361: rxRc_.configure(r); break;
    case 601: case 602: rxXlink_.configure(r); break;
    case 621: case 622: case 623: case 624: case 625: case 626: case 627: rxCis_[a - 621].configure(r); break;
    case 801: case 802: case 803: rxW1a_[a - 801].configure(r); break;
    case 211: rxNrf_.configure(r); break;
    case 242: rxSens_.configure(r); break;
    case 246: rxBgan_.configure(r); break;
    case 244: rxSfer_.configure(r); break;
    case 791: rxLtpos_.configure(r); break;
    case 871: rxFbr_.configure(r); break;
    DECT2_X40_ACTIVE_CASES rxX40_.setVariant(x40::variantOfActive(a)); rxX40_.configure(r); break;
    case 212: rxAtis_.configure(r); break;
    case 241: rxSelcal_.configure(r); break;
    case 481: rxUmts_.configure(r); break;
    case 661: rxCdma_.configure(r); break;
    case 662: rxTds_.configure(r); break;
    case 641: rxVdl3_.configure(r); break;
    case 881: rxCp16_.configure(r); break;
    case 236: rxFy3a_.configure(r); break;
    case 291: rxSd3_[0].configure(r); break;
    case 292: rxSd3_[1].configure(r); break;
    case 293: rxSd3_[2].configure(r); break;
    case 294: rxSd3_[3].configure(r); break;
    case 295: rxSd3_[4].configure(r); break;
    case 296: rxSd3_[5].configure(r); break;
    case 297: rxSd3_[6].configure(r); break;
    case 298: rxSd3_[7].configure(r); break;
    case 299: rxSd3_[8].configure(r); break;
    case 300: rxSd3_[9].configure(r); break;
    case 511: rxSd3_[10].configure(r); break;
    case 461: rxHs_[0].configure(r); break;
    case 462: rxHs_[1].configure(r); break;
    case 463: rxHs_[2].configure(r); break;
    case 464: rxHs_[3].configure(r); break;
    case 465: rxHs_[4].configure(r); break;
    case 466: rxHs_[5].configure(r); break;
    case 501: rxHs_[6].configure(r); break;
    case 502: rxHs_[7].configure(r); break;
    case 503: rxHs_[8].configure(r); break;
    case 751: rxHs_[9].configure(r); break;
    case 821: rxHs_[10].configure(r); break;
    case 824: rxHs_[11].configure(r); break;
    case 827: rxHs_[12].configure(r); break;
    case 830: rxHs_[13].configure(r); break;
    case 833: rxHs_[14].configure(r); break;
    case 836: rxHs_[15].configure(r); break;
    case 531: case 532: case 533: case 534: case 535: case 536: case 537: case 538: case 539: case 540:
    case 541: case 542: case 543: case 544: case 545: case 546: case 547: case 548: case 549: case 550: rxXb_[a - 531].configure(r); break;
    case 261: rxWx_[0].configure(r); break;
    case 262: rxWx_[1].configure(r); break;
    case 263: rxWx_[2].configure(r); break;
    case 264: rxWx_[3].configure(r); break;
    case 265: rxWx_[4].configure(r); break;
    case 266: rxWx_[5].configure(r); break;
    case 267: rxWx_[6].configure(r); break;
    case 268: rxWx_[7].configure(r); break;
    case 269: rxWx_[8].configure(r); break;
    case 270: rxWx_[9].configure(r); break;
    case 271: rxWx_[10].configure(r); break;
    case 272: rxWx_[11].configure(r); break;
    case 237: rxFy3m_.configure(r); break;
    case 431: case 432: case 433: case 434: case 435: case 436: case 437: case 438: case 439: case 440: rxHfu_[a - 431].configure(r); break;
    case kHfuHdrFamily + 1: case kHfuAle3gFamily + 1: case kHfuLink11Family + 1: case kHfu4481Family + 1: rxHfm_[a - kHfuExtraActiveFirst].configure(r); break;
    case 901: rxCats_.configure(r); break;
    case 911: rxMobitex_.configure(r); break;
    case 906: rxSidewalk_.configure(r); break;
    case 910: rxP3i_.configure(r); break;
    case 912: rxThuraya_.configure(r); break;
    case 905: rxDvbNip_.configure(r); break;
    case 904: rxLrfhss_.configure(r); break;
    case 903: { double c; { std::lock_guard<std::mutex> lk(tuneMu_); c = lastTune_.centerHz; } rxAuracast_.configure(r, c); break; }   // Auracast: the capture's RF centre
    case 907: rxXf_.configure(r); break;
    case 908: rxWhart_.configure(r); break;
    case 909: rxMuse_.configure(r); break;
    case 900: rxRpr_.configure(r); break;
    case 238: rxPh2_.configure(r); break;
    case 239: rxPh3_.configure(r); break;
    case 240: rxPh4_.configure(r); break;
    case 213: rxSw_.configure(r); break;
    case 231: rxGkL_.configure(r); break;
    case 232: rxGkH_.configure(r); break;
    case 233: case 234: case 235: rxFy_.setLink(fygeoLinkOfActive(a, rxFy_.lritSatellite())); rxFy_.configure(r); break;
    case 203: rxPskd_.configure(r); break;
    case 85: rxWs_.configure(r); break;
    case 99: rxZw_.configure(r); break;
    case 381: rxBtc_.configure(r); break;
    case 86: rxEcz_.configure(r); break;
    case 102: rxFpv_.configure(r); break;
    case 87: rxWmb_.configure(r); break;
    case 90: rxTones_.configure(r); break;
    case 93: rxSar_.configure(r); break;
    case 96: rxMt63_.configure(r); break;
    case 114: rxFsq_.configure(r); break;
    case 117: rxIfkp_.configure(r); break;
    case 123: rxKaal_.configure(r); break;
    case 132: rxKait_.configure(r); break;
    case 134: rxKaws_.configure(r); break;
    case 125: rxKapp_.configure(r); break;
    case 124: rxKavb_.configure(r); break;
    case 126: rxKaft_.configure(r); break;
    case 108: rxCq_.configure(r); break;
    case 105: rxMs_.configure(r); break;
    case 142: rxGd_.configure(r); break;
    case 701: rxHrdcp_.configure(r); break;
    case 143: rxModeAc_.configure(r); break;
    case 144: rxBt_.configure(r); break;
    case 899: rxEspnow_.configure(r); break;
    case 146: rxMilhf_.configure(r); break;
    case 151: rxSbas_.configure(r); break;
    case 152: break;
    case 153: rxArgos_.configure(r); break;
    case 154: rxSfx_.configure(r); break;
    case 145: rxSb_.configure(r); break;
    case 551: case 552: case 553: case 554: case 555: case 556: case 557: case 558: case 559: case 560: case 561: case 563: rxSatd_.setSystem(a + 1); rxSatd_.configure(r); break;
    case 562: rxNavic_.configure(r); break;
    case 731: rxTsb_.configureTsb(r, 6, 0); break;
    case 742: rxC2_.configure(r); break;
    case 155: rxIsdbs_.configure(r); break;
    case 747: rxDvbsh_.configure(r); break;
    case 130: rxLtr_.configure(r); break;
    case 131: rxEdacs_.configure(r); break;
    case 321: rxSmartnet_.configure(r); break;
    case 322: rxTetraDmo_.configure(r); break;
    case 323: rxOpenSky_.configure(r); break;
    case 156: rxMarineVhf_.configure(r); break;
    case 341: case 342: case 343: case 344: case 345: case 346: case 347: case 348: rxChv_.configure(r); rxChv_.setService((chv::Service)(a - 341)); break;   // the service of the mode (see engine_start.cpp)
    case 181: rxP25p2_.configure(r); break;
    default: break;
    }
}

void Engine::muteReceiver(int a, bool m) {
    if (WideModes::supports(a)) wide_.setMuted(m);
    switch (a) {
    case 10: rxDmr_.setMuted(m); break;
    case 181: rxP25p2_.setMuted(m); break;
    case 22: rxHdr_.setMuted(m); break;
    case 26: rxHfdig_.setMuted(m); break;
    case 27: rxAirband_.setMuted(m); break;
    case 30: rxNdb_.setMuted(m); break;
    case 31: rxVor_.setMuted(m); break;
    case 32: rxM17_.setMuted(m); break;
    case 129: rxFusion_.setMuted(m); break;
    case 34: rxDstar_.setMuted(m); break;
    case 35: rxCw_.setMuted(m); break;
    case 37: rxPsk_.setMuted(m); break;
    case 38: rxJs8_.setMuted(m); break;
    case 39: rxNxdn_.setMuted(m); break;
    case 46: rxDpmr_.setMuted(m); break;
    case 50: rxAle_.setMuted(m); break;
    case 51: rxP25_.setMuted(m); break;
    case 77: rxSame_.setMuted(m); break;   // NOAA SAME: "Listen"
    case 56: rxGeneral_.setMuted(m); break;
    case 213: rxSw_.general().setMuted(m); break;
    case 108: rxCq_.setMuted(m); break;
    case 123: rxKaal_.setMuted(m); break;
    case 156: rxMarineVhf_.setMuted(m); break;
    case 341: case 342: case 343: case 344: case 345: case 346: case 347: case 348: rxChv_.setMuted(m); break;
    default: break;   // no sound
    }
}

void Engine::setVoiceScoutExclusiveAudio(bool enabled) {
    hunterExclusiveAudio_.store(enabled, std::memory_order_relaxed);
    // Standard receiver sound is produced independently from wideband VFOs.
    // It must be muted or it remains audible behind Hunter's selected voice.
    muteReceiver(activeStd_.load(), enabled);
    if (secTh_.joinable()) muteReceiver(activeStdFor(secStd_.load()), enabled || !secSound_.load());
}

void Engine::setSecondarySound(bool on) {
    secSound_ = on;
    std::lock_guard<std::mutex> ck(secCtlMu_);
    if (secTh_.joinable()) muteReceiver(activeStdFor(secStd_.load()), !on);
}

void Engine::setWideDecode(bool on, double spanHz) {
    wideDecode_ = on;
    rxCw_.setWide(on, spanHz);
    rxPsk_.setWide(on, spanHz);
    rxHfdig_.setWide(on, spanHz);
}

// Where the receiver of active standard a finds its channel: as start() does for the first mode, one receiver at a time
void Engine::placeReceiver(int a, double o, double centreHz, double dialHz, double chanHz) {
    switch (a) {
    case 14: rxSonde_.setSignalOffset(o); break;
    case 15: rxAis_.setSignalOffset(o); if (lastDev_.isRadio() && centreHz > 0) rxAis_.setCenterHz(centreHz); break;
    case 16: rxMarine_.setSignalOffset(o); break;
    case 120: rxSitor_.setSignalOffset(o); break;
    case 17: rxAcars_.setSignalOffset(o); if (centreHz > 0) rxAcars_.setCenterHz(centreHz); break;
    case 18: rxInmc_.setSignalOffset(o); break;
    case 19: rxAero_.setSignalOffset(o); break;
    case 21: rxMesh_.setSignalOffset(o); break;
    case 24: rxPager_.setSignalOffset(o); break;
    case 25: rxPacket_.setSignalOffset(o); break;
    case 26: rxHfdig_.setSignalOffset(o); rxHfdig_.setDialHz(dialHz); break;
    case 27: rxAirband_.setSignalOffset(o); rxAirband_.setCenterHz(centreHz); break;
    case 28: rxVdl2_.setSignalOffset(o); rxVdl2_.setCenterHz(centreHz); break;
    case 29: rxIsm_.setSignalOffset(o); rxIsm_.setCenterHz(centreHz); break;
    case 30: rxNdb_.setSignalOffset(o); break;
    case 31: rxVor_.setSignalOffset(o); rxVor_.setCenterHz(centreHz); break;
    case 32: rxM17_.setSignalOffset(o); break;
    case 34: rxDstar_.setSignalOffset(o); break;
    case 35: rxCw_.setSignalOffset(o); break;
    case 36: rxHfdl_.setSignalOffset(o); rxHfdl_.setCenterHz(centreHz); break;
    case 37: rxPsk_.setSignalOffset(o); break;
    case 38: rxJs8_.setSignalOffset(o); break;
    case 39: rxNxdn_.setSignalOffset(o); break;
    case 46: rxDpmr_.setSignalOffset(o); rxDpmr_.setChannel(chanHz / 1e6); break;
    case 47: rxTetra_.setSignalOffset(o); rxTetra_.setCenterHz(centreHz); break;
    case 50: rxAle_.setSignalOffset(o); rxAle_.setDialHz(dialHz); break;
    case 51: rxP25_.setSignalOffset(o); break;
    case 56: rxGeneral_.setSignalOffset(o); for (auto& g : extraGeneral_) g.setSignalOffset(o); break;
    case 59: rxTime_.setSignalOffset(o); rxTime_.setDialHz(dialHz); break;
    case 60: rxMeteor_.setSignalOffset(o); break;
    case 62: case 841: case 844: case 847: case 850: case 853: case 856: rxCube_.setSignalOffset(o); rxCube_.setDialHz(dialHz); break;
    case 63: rxGs_.setSignalOffset(o); rxGs_.setDialHz(dialHz); break;
    case 64: rxVdes_.setSignalOffset(o); rxVdes_.setDialHz(dialHz); break;
    case 65: rxHrpt_.setSignalOffset(o); break;
    case 66: rxZb_.setSignalOffset(o); rxZb_.setCenterHz(centreHz); break;
    case 245: rxTh_.setSignalOffset(o); rxTh_.setCenterHz(centreHz); break;
    case 67: rxFlarm_.setSignalOffset(o); break;
    case 401: case 402: case 403: case 404: case 405: case 406: case 407: case 408: case 409: case 410: case 411: case 412: rxAvRoad_.setSignalOffset(o); rxAvRoad_.setCenterHz(centreHz); break;
    case 301: rxAdsl_.setSignalOffset(o); rxAdsl_.setCenterHz(centreHz); rxFlarm_.setSignalOffset(rxAdsl_.flarmOffsetHz()); break;
    case 68: rxHfb_.setSignalOffset(o); rxHfb_.setCenterHz(centreHz); break;
    case 69: rxDji_.setSignalOffset(o); rxDji_.setCenterHz(centreHz); break;
    case 70: rxNb_.setSignalOffset(o); rxNb_.setCenterHz(centreHz); break;
    case 71: rxHl_.setSignalOffset(o); rxHl_.setCenterHz(centreHz); break;
    case 73: rxCd_.setSignalOffset(o); rxCd_.setCenterHz(centreHz); break;
    case 75: rxDw_.setSignalOffset(o); rxDw_.setCenterHz(centreHz); break;
    case 77: rxSame_.setSignalOffset(o); break;
    case 78: rxAnt_.setSignalOffset(o); rxAnt_.setCenterHz(centreHz); break;
    case 79: rxDect_.setSignalOffset(o); rxDect_.setCenterHz(centreHz); break;
    case 80: rxTetrapol_.setSignalOffset(o); rxTetrapol_.setCenterHz(centreHz); break;
    case 81: rxEl_.setSignalOffset(o); break;
    case 82: rxLbj_.setSignalOffset(o); rxLbj_.setCenterHz(centreHz); break;
    case railway::kKlwActiveStandard: rxKlw_.setSignalOffset(o); rxKlw_.setCenterHz(centreHz); break;
    case railway::kTdcsActiveStandard: rxTdcs_.setSignalOffset(o); rxTdcs_.setCenterHz(centreHz); break;
    case horus::kActiveStandard: rxHorus_.setSignalOffset(o); rxHorus_.setCenterHz(dialHz); break;
    case 121: rxDgps_.setSignalOffset(o); rxDgps_.setCenterHz(centreHz); break;
    case 127: rxEloran_.setSignalOffset(o); rxEloran_.setCenterHz(centreHz); break;
    case 149: rxNfc_.setSignalOffset(o); rxNfc_.setCenterHz(centreHz); break;
    case 128: rxMpt_.setSignalOffset(o); rxMpt_.setCenterHz(centreHz); break;
    case 129: rxFusion_.setSignalOffset(o); rxFusion_.setCenterHz(centreHz); break;
    case 141: rxArd_.setSignalOffset(o); break;
    case 84: rxUat_.setSignalOffset(o); break;
    case 83: rxVdl4_.setSignalOffset(o); rxVdl4_.setCenterHz(centreHz); break;
    case 76: rxMt_.setSignalOffset(o); break;
    case 72: rxLr_.setSignalOffset(o); break;
    case 201: rxLw_.setSignalOffset(o); rxLw_.setCenterHz(centreHz); break;
    case 202: rxLs_.setSignalOffset(o); rxLs_.setCenterHz(centreHz); break;
    case 204: rxPac_.setSignalOffset(o); break;
    case 205: rxEsg_.setSignalOffset(o); break;
    case 206: rxRoshf_.setSignalOffset(o); break;
    case 207: rxSsdv_.setSignalOffset(o); break;
    case 208: rxEbi_.setSignalOffset(o); break;
    case 209: rxInmsat_.setSignalOffset(o); rxInmsat_.setCenterFrequency(centreHz); break;
    case 361: rxRc_.setSignalOffset(o); rxRc_.setCenterHz(centreHz); break;
    case 601: case 602: rxXlink_.setSignalOffset(o); rxXlink_.setCenterHz(centreHz); break;
    case 621: case 622: case 623: case 624: case 625: case 626: case 627: rxCis_[a - 621].setSignalOffset(o); break;
    case 801: case 802: case 803: rxW1a_[a - 801].setSignalOffset(o); break;
    case 211: rxNrf_.setSignalOffset(o); break;
    case 242: rxSens_.setSignalOffset(o); rxSens_.setCenterHz(centreHz); break;
    case 246: rxBgan_.setSignalOffset(o); rxBgan_.setCenterHz(centreHz); break;
    case 244: rxSfer_.setSignalOffset(o); rxSfer_.setCenterHz(centreHz); break;
    case 791: rxLtpos_.setCenterHz(centreHz); break;
    DECT2_X40_ACTIVE_CASES rxX40_.setSignalOffset(o); rxX40_.setCenterHz(centreHz); break;
    case 871: rxFbr_.setSignalOffset(o); rxFbr_.setCenterHz(centreHz); break;
    case 212: rxAtis_.setSignalOffset(o); break;
    case 241: rxSelcal_.setSignalOffset(o); rxSelcal_.setDialHz(dialHz); break;
    case 481: rxUmts_.setSignalOffset(o); break;
    case 662: rxTds_.setSignalOffset(o); break;
    case 661: rxCdma_.setSignalOffset(o); rxCdma_.setCenterHz(lastDev_.isRadio() ? centreHz : 0.0); break;
    case 641: rxVdl3_.setSignalOffset(o); rxVdl3_.setCenterHz(centreHz); break;
    case 881: rxCp16_.setSignalOffset(o); break;
    case 236: rxFy3a_.setSignalOffset(o); break;
    case 291: rxSd3_[0].setSignalOffset(o); break;
    case 292: rxSd3_[1].setSignalOffset(o); break;
    case 293: rxSd3_[2].setSignalOffset(o); break;
    case 294: rxSd3_[3].setSignalOffset(o); break;
    case 295: rxSd3_[4].setSignalOffset(o); break;
    case 296: rxSd3_[5].setSignalOffset(o); break;
    case 297: rxSd3_[6].setSignalOffset(o); break;
    case 298: rxSd3_[7].setSignalOffset(o); break;
    case 299: rxSd3_[8].setSignalOffset(o); break;
    case 300: rxSd3_[9].setSignalOffset(o); break;
    case 511: rxSd3_[10].setSignalOffset(o); break;
    case 461: rxHs_[0].setSignalOffset(o); rxHs_[0].setCenterHz(centreHz); break;
    case 462: rxHs_[1].setSignalOffset(o); rxHs_[1].setCenterHz(centreHz); break;
    case 463: rxHs_[2].setSignalOffset(o); rxHs_[2].setCenterHz(centreHz); break;
    case 464: rxHs_[3].setSignalOffset(o); rxHs_[3].setCenterHz(centreHz); break;
    case 465: rxHs_[4].setSignalOffset(o); rxHs_[4].setCenterHz(centreHz); break;
    case 466: rxHs_[5].setSignalOffset(o); rxHs_[5].setCenterHz(centreHz); break;
    case 501: rxHs_[6].setSignalOffset(o); rxHs_[6].setCenterHz(centreHz); break;
    case 502: rxHs_[7].setSignalOffset(o); rxHs_[7].setCenterHz(centreHz); break;
    case 503: rxHs_[8].setSignalOffset(o); rxHs_[8].setCenterHz(centreHz); break;
    case 751: rxHs_[9].setSignalOffset(o); rxHs_[9].setCenterHz(centreHz); break;
    case 821: rxHs_[10].setSignalOffset(o); rxHs_[10].setCenterHz(centreHz); break;
    case 824: rxHs_[11].setSignalOffset(o); rxHs_[11].setCenterHz(centreHz); break;
    case 827: rxHs_[12].setSignalOffset(o); rxHs_[12].setCenterHz(centreHz); break;
    case 830: rxHs_[13].setSignalOffset(o); rxHs_[13].setCenterHz(centreHz); break;
    case 833: rxHs_[14].setSignalOffset(o); rxHs_[14].setCenterHz(centreHz); break;
    case 836: rxHs_[15].setSignalOffset(o); rxHs_[15].setCenterHz(centreHz); break;
    case 531: case 532: case 533: case 534: case 535: case 536: case 537: case 538: case 539: case 540:
    case 541: case 542: case 543: case 544: case 545: case 546: case 547: case 548: case 549: case 550: rxXb_[a - 531].setSignalOffset(o); break;
    case 261: rxWx_[0].setSignalOffset(o); break;
    case 262: rxWx_[1].setSignalOffset(o); break;
    case 263: rxWx_[2].setSignalOffset(o); break;
    case 264: rxWx_[3].setSignalOffset(o); break;
    case 265: rxWx_[4].setSignalOffset(o); break;
    case 266: rxWx_[5].setSignalOffset(o); break;
    case 267: rxWx_[6].setSignalOffset(o); break;
    case 268: rxWx_[7].setSignalOffset(o); break;
    case 269: rxWx_[8].setSignalOffset(o); break;
    case 270: rxWx_[9].setSignalOffset(o); break;
    case 271: rxWx_[10].setSignalOffset(o); break;
    case 272: rxWx_[11].setSignalOffset(o); break;
    case 237: rxFy3m_.setSignalOffset(o); break;
    case 431: case 432: case 433: case 434: case 435: case 436: case 437: case 438: case 439: case 440: rxHfu_[a - 431].setSignalOffset(o); break;
    case kHfuHdrFamily + 1: case kHfuAle3gFamily + 1: case kHfuLink11Family + 1: case kHfu4481Family + 1: rxHfm_[a - kHfuExtraActiveFirst].setSignalOffset(o); break;
    case 901: rxCats_.setSignalOffset(o); break;
    case 911: rxMobitex_.setSignalOffset(o); break;
    case 906: rxSidewalk_.setSignalOffset(o); rxSidewalk_.setCentreHz(centreHz); break;
    case 910: rxP3i_.setSignalOffset(o); break;
    case 912: rxThuraya_.setSignalOffset(o); rxThuraya_.setDialFreqHz(dialHz > 0 ? dialHz : centreHz); break;
    case 904: rxLrfhss_.setSignalOffset(o); break;
    case 903: rxAuracast_.setSignalOffset(o); break;
    case 907: rxXf_.setSignalOffset(o); rxXf_.setCenterHz(centreHz); break;
    case 908: rxWhart_.setCenterHz(lastDev_.isRadio() ? centreHz : 0.0); break;
    case 909: rxMuse_.setSignalOffset(o); break;
    case 900: rxRpr_.setSignalOffset(o); break;
    case 238: rxPh2_.setSignalOffset(o); break;
    case 239: rxPh3_.setSignalOffset(o); break;
    case 240: rxPh4_.setSignalOffset(o); break;
    case 213: rxSw_.setSignalOffset(o); rxSw_.setCenterHz(centreHz); rxSw_.setDialHz(dialHz); break;
    case 231: rxGkL_.setSignalOffset(o); break;
    case 232: rxGkH_.setSignalOffset(o); break;
    case 233: case 234: case 235: rxFy_.setLink(fygeoLinkOfActive(a, rxFy_.lritSatellite())); rxFy_.setSignalOffset(o); break;
    case 203: rxPskd_.setSignalOffset(o); break;
    case 99: rxZw_.setSignalOffset(o); rxZw_.setCenterHz(centreHz); rxZw_.setDialHz(dialHz); break;
    case 381: rxBtc_.setSignalOffset(o); rxBtc_.setCenterHz(centreHz); break;
    case 85: rxWs_.setSignalOffset(o); rxWs_.setCenterHz(centreHz); rxWs_.setDialHz(dialHz); break;
    case 86: rxEcz_.setSignalOffset(o); break;
    case 102: rxFpv_.setSignalOffset(o); rxFpv_.setCenterHz(centreHz); break;
    case 87: rxWmb_.setSignalOffset(o); rxWmb_.setCenterHz(centreHz); break;
    case 90: rxTones_.setSignalOffset(o); break;
    case 93: rxSar_.setSignalOffset(o); break;
    case 96: rxMt63_.setSignalOffset(o); break;
    case 114: rxFsq_.setSignalOffset(o); break;
    case 117: rxIfkp_.setSignalOffset(o); break;
    case 108: rxCq_.setSignalOffset(o); break;
    case 105: rxMs_.setSignalOffset(o); rxMs_.setCenterHz(centreHz); break;
    case 142: rxGd_.setSignalOffset(o); rxGd_.setCenterHz(centreHz); break;
    case 701: rxHrdcp_.setSignalOffset(o); rxHrdcp_.setCenterHz(centreHz); break;
    case 143: rxModeAc_.setSignalOffset(o); break;
    case 144: rxBt_.setSignalOffset(o); rxBt_.setCenterHz(centreHz); break;
    case 899: rxEspnow_.setSignalOffset(o); rxEspnow_.setCenterHz(centreHz); break;
    case 146: rxMilhf_.setSignalOffset(o); rxMilhf_.setCenterHz(centreHz); break;
    case 151: rxSbas_.setSignalOffset(o); rxSbas_.setCenterHz(centreHz); break;
    case 153: rxArgos_.setSignalOffset(o); rxArgos_.setDialHz(dialHz); break;
    case 154: rxSfx_.setSignalOffset(o); rxSfx_.setDialHz(dialHz); break;
    case 145: rxSb_.setSignalOffset(o); rxSb_.setCenterHz(centreHz); break;
    case 551: case 552: case 553: case 554: case 555: case 556: case 557: case 558: case 559: case 560: case 561: case 563: rxSatd_.setCenterHz(centreHz); break;
    case 155: rxIsdbs_.setSignalOffset(o); rxIsdbs_.setCenterHz(centreHz); break;
    case 747: rxDvbsh_.setSignalOffset(o); break;
    case 742: rxC2_.setSignalOffset(o); rxC2_.setCenterHz(centreHz); break;
    case 130: rxLtr_.setSignalOffset(o); rxLtr_.setCenterHz(centreHz); break;
    case 131: rxEdacs_.setSignalOffset(o); rxEdacs_.setCenterHz(centreHz); break;
    case 321: rxSmartnet_.setCenterHz(centreHz); rxSmartnet_.setSignalOffset(o); break;
    case 322: rxTetraDmo_.setSignalOffset(o); break;
    case 323: rxOpenSky_.setSignalOffset(o); break;
    case 156: rxMarineVhf_.setSignalOffset(o); rxMarineVhf_.setCenterHz(centreHz); rxMarineVhf_.setDialHz(dialHz); break;
    case 341: case 342: case 343: case 344: case 345: case 346: case 347: case 348: rxChv_.setSignalOffset(o); rxChv_.setCenterHz(centreHz); rxChv_.setDialHz(dialHz); break;
    case 181: rxP25p2_.setSignalOffset(o); break;
    case 134: rxKaws_.setSignalOffset(o); break;
    default: break;   // DMR, ADS-B, Mode S uplink: the channel on the centre, nothing to place
    }
}

void Engine::placeReceiverAsPrimary(int a) {
    TuneSettings t;
    DeviceInfo::Kind k;
    { std::lock_guard<std::mutex> lk(tuneMu_); t = lastTune_; k = lastDev_.kind; }
    const bool file = k == DeviceInfo::File;
    const bool noOff = file || k == DeviceInfo::Audio || k == DeviceInfo::Hamlib;
    const ModeTuning* mt = modeTuning(stdMode_.load());
    placeReceiver(a, mt && !noOff ? -mt->tuneOffsetHz : 0.0, file ? 0.0 : radioTune(t).centerHz, file ? 0.0 : t.centerHz, t.centerHz);
}

}   // namespace dect2
