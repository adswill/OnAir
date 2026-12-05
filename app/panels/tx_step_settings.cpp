// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Basic block of the transmit panel: the radio and the test switch, the output level, what to send (the signal's own options) and, folded below, the
// Advanced block (tx_params.cpp). The frequency is in the top bar, like the receiver's. Nothing here limits a value: a frequency or level outside the radio's
// range is sent to the driver as typed, with a note. While a transmission runs only the frequency and the level can be changed, and "Apply" retunes the radio.
#include "tx_state.h"
#include "../ui/typography.h"
#include "../ui/icons.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "../platform/platform.h"
#include "dect2/tx/tx_plan.h"
#include "dect2/audio/audioout.h"

using namespace txui;

namespace {

// "70 MHz to 6 GHz" style text of a range (empty when unknown)
std::string rangeText(double lo, double hi) {
    if (hi <= lo) return "";
    auto f = [](double hz) {
        char b[32];
        if (hz >= 1e9) snprintf(b, sizeof b, "%g GHz", hz / 1e9);
        else snprintf(b, sizeof b, "%g MHz", hz / 1e6);
        return std::string(b);
    };
    return f(lo) + " - " + f(hi);
}

// the radio choice and what to tell when there is none (receive-only radios are named with the reason)
void radioRow(App& a, TxUi& s, const DeviceInfo*& radio, bool running) {
    const std::vector<int> radios = txRadios(a);
    ImGui::BeginDisabled(running || noRadio(s));
    ImGui::SetNextItemWidth(std::max(160.f * gUi, ImGui::GetContentRegionAvail().x - 150 * gUi));
    if (ImGui::BeginCombo(tr("Transmit radio"), radio ? txRadioLabel(*radio).c_str() : tr("Choose a radio to transmit with."))) {
        for (int i : radios) {
            const DeviceInfo& d = a.devices[(size_t)i];
            const int h = rxHolder(d);
            char nm[256];
            if (h) snprintf(nm, sizeof nm, tr("%s (in use by RX %d)"), txRadioLabel(d).c_str(), h); else snprintf(nm, sizeof nm, "%s", txRadioLabel(d).c_str());
            if (ImGui::Selectable(nm, radio == &d)) { s.radioKey = deviceClaimKey(d); radio = &d; s.gainSet = false; txArm(s, false); }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (radios.empty() && !noRadio(s)) {
        banner(Note::Info, tr("No radio that can transmit was found. Plug one in (HackRF, PlutoSDR, or a SoapySDR radio with a transmitter) and refresh the radio list. The test below needs no radio."));
    }
    // receive-only radios: a short line with a toggle, not a wall of grey text
    const std::vector<int> rxOnly = txReceiveOnlyRadios(a.devices);
    if (!rxOnly.empty() && radios.empty() && !noRadio(s)) {
        static bool showRxOnly = false;
        ImGui::TextDisabled(rxOnly.size() == 1 ? tr("1 receive-only radio hidden") : tr("%d receive-only radios hidden"), (int)rxOnly.size());
        ImGui::SameLine();
        if (ImGui::SmallButton(showRxOnly ? tr("hide##rxonly") : tr("show##rxonly"))) showRxOnly = !showRxOnly;
        if (showRxOnly)
            for (int i : rxOnly) ImGui::TextDisabled("%s", txUnavailableReason(a.devices[(size_t)i]).c_str());
    }
}

// the radio's own range as information (never a block) for the frequency in the top bar
void rangeNote(TxUi& s, const DeviceInfo* radio) {
    if (!radio) return;
    const std::string r = rangeText(radio->minFreqHz, radio->maxFreqHz);
    if (!r.empty()) ImGui::TextDisabled(tr("radio range %s"), r.c_str());
    if (!noRadio(s)) {
        const std::string note = txRangeInfo(*radio, s.freqMhz * 1e6);
        if (!note.empty()) banner(Note::Info, note.c_str());
        // frequency plan check (warning only, never blocks): the carrier or a harmonic lands on a protected band
        const auto plan = dect2::planCheck(s.freqMhz);
        for (const auto& w : plan) {
            char b[200]; std::snprintf(b, sizeof b, "%.3f MHz: %s", w.mhz, w.what.c_str());
            banner(Note::Warn, b);
        }
    }
}

// the output level: a slider in dB with the radio's own stage names under it
void levelRow(TxUi& s, const DeviceInfo* radio) {
    const bool hasRange = radio && radio->txGainMaxDb > radio->txGainMinDb;
    if (radio && (!s.gainSet || s.gainDb < radio->txGainMinDb - 1e-3 || (hasRange && s.gainDb > radio->txGainMaxDb + 1e-3))) {
        s.gainDb = (float)(hasRange ? radio->txGainMinDb : 0);
        s.gainSet = true;
    }
    ImGui::SetNextItemWidth(hasRange ? std::max(160.f * gUi, ImGui::GetContentRegionAvail().x - 150 * gUi) : 120 * gUi);
    if (hasRange) ImGui::SliderFloat(tr("Output level (dB)"), &s.gainDb, (float)radio->txGainMinDb, (float)radio->txGainMaxDb, "%.1f dB");
    else ImGui::InputFloat(tr("Output level (dB)"), &s.gainDb, 0, 0, "%.1f");
    if (radio) {
        if (!radio->txGainNote.empty()) ImGui::TextDisabled("%s", tr(radio->txGainNote.c_str()));
        if (radio->kind == DeviceInfo::HackRF) ImGui::Checkbox(tr("+14 dB amplifier"), &s.ampOn);
        powerReadout(s, radio);   // the predicted output power from this radio's measured table (tx_control_ui.cpp)
        planReadouts(s, radio);   // 4.0: link budget, ramp steps, SWR advice (app/d40/d40_tx_ui.cpp)
        // the output choice: a radio with one output has no choice; txChannels 0 means not known until it has been opened
        int nOut = radio->txChannels;
        if (nOut <= 0) nOut = radio->board == "uhd" ? 4 : 2;
        if (radio->txChannels == 1) s.txCh = 0;
        else {
            if (s.txCh < 0 || s.txCh >= nOut) s.txCh = 0;
            char cur[16];
            snprintf(cur, sizeof cur, "TX%d", s.txCh + 1);
            ImGui::SetNextItemWidth(90 * gUi);
            if (ImGui::BeginCombo(tr("TX channel"), cur)) {
                for (int c = 0; c < nOut; c++) {
                    char lab[32];
                    snprintf(lab, sizeof lab, "TX%d", c + 1);
                    if (ImGui::Selectable(lab, s.txCh == c)) s.txCh = c;
                }
                ImGui::EndCombo();
            }
        }
    }
}

} // namespace

namespace txui {

// Where the signal goes: a radio, or an IQ file (no radio is opened or claimed, none of the radio notices apply). The folder, the format and the sample
// rate of the file, and what has been written so far.
void destinationPanel(TxUi& s, const TxModeSpec& mode, bool running) {
    plat::Prefs& pr = plat::basePrefs();
    const double bbMin = txMinRateHz(mode, TxRequest{}, true);   // what the mode's own bandwidth needs: a file, the network and a sound card are not an SDR radio
    ImGui::BeginDisabled(running);
    if (s.destKind == 1) {
        ImGui::SetNextItemWidth(std::max(160.f * gUi, ImGui::GetContentRegionAvail().x - 190 * gUi));
        if (ImGui::InputText("Folder##ifp", s.ifPath, sizeof s.ifPath)) pr.setS("tx.ifPath", s.ifPath);
        ImGui::SameLine();
        if (ImGui::Button("Browse...##ifp")) { const std::string d = plat::openFolderDialog(); if (!d.empty()) { snprintf(s.ifPath, sizeof s.ifPath, "%s", d.c_str()); pr.setS("tx.ifPath", s.ifPath); } }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "The folder for the file. The name is made from the mode, the frequency, the rate and the time. Empty: the current folder.");
        ImGui::SetNextItemWidth(250 * gUi);
        const int fi = std::max(0, std::min(kIqFileFormats - 1, s.ifFormat));
        if (ImGui::BeginCombo("Format", iqFileFormatName((IqFileFormat)fi))) {
            for (int i = 0; i < kIqFileFormats; i++) if (ImGui::Selectable(iqFileFormatName((IqFileFormat)i), fi == i)) { s.ifFormat = i; pr.setI("tx.ifFormat", i); }
            ImGui::EndCombo();
        }
        int nr = 0;
        const double* rates = iqFileRates(nr);
        char cur[48];
        snprintf(cur, sizeof cur, "%g ksps", s.ifRateHz / 1e3);
        ImGui::SetNextItemWidth(160 * gUi);
        if (ImGui::BeginCombo("Sample rate", cur)) {
            for (int i = 0; i < nr; i++) {
                if (rates[i] < bbMin - 1 || (rates[i] < 13000 && bbMin <= 0)) continue;   // below what the mode's generator works at
                char lab[48];
                snprintf(lab, sizeof lab, "%g ksps", rates[i] / 1e3);
                if (ImGui::Selectable(lab, std::fabs(s.ifRateHz - rates[i]) < 1)) { s.ifRateHz = rates[i]; pr.setD("tx.ifRateHz", s.ifRateHz); }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "The sample rate of the file. The signal is made at this rate (or resampled to it). The centre frequency written to a SigMF file is the frequency above.");
        ImGui::TextDisabled("%s", "A microphone is written at its own speed; a WAV file is written as fast as it is made and the file is closed at its end.");
    }
    if (s.destKind == 2) {   // the network: a receiver of OnAir with the source "OnAir TX" takes it; the defaults need no typing on one computer
        if (ImGui::RadioButton("UDP##nettx", s.netUdp)) { s.netUdp = true; pr.setB("tx.netUdp", true); }
        ImGui::SameLine();
        if (ImGui::RadioButton("TCP##nettx", !s.netUdp)) { s.netUdp = false; pr.setB("tx.netUdp", false); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("UDP: sent to the address below, the receiver listens (start order does not matter). TCP: served on the address below, the receiver connects."));
        ImGui::SetNextItemWidth(160 * gUi);
        if (ImGui::InputText(s.netUdp ? "Send to##nettx" : "Serve on##nettx", s.netHost, sizeof s.netHost)) pr.setS("tx.netHost", s.netHost);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", s.netUdp ? tr("127.0.0.1: the receiver on this computer. Another computer: its address.") : tr("127.0.0.1: this computer only. 0.0.0.0: any computer on the network can connect."));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90 * gUi);
        int port = s.netPort;
        if (ImGui::InputInt("Port##nettx", &port, 0, 0)) { s.netPort = std::max(1, std::min(65535, port)); pr.setI("tx.netPort", s.netPort); }
        char cur[48];
        if (s.netRateHz > 0) snprintf(cur, sizeof cur, "%g ksps", s.netRateHz / 1e3); else snprintf(cur, sizeof cur, "%s", tr("Automatic"));
        ImGui::SetNextItemWidth(160 * gUi);
        if (ImGui::BeginCombo("Sample rate##nettx", cur)) {
            if (ImGui::Selectable(tr("Automatic"), s.netRateHz <= 0)) { s.netRateHz = 0; pr.setD("tx.netRateHz", 0); }
            int nr = 0;
            const double* rates = iqFileRates(nr);
            for (int i = 0; i < nr; i++) {
                if (rates[i] < bbMin - 1 || (rates[i] < 13000 && bbMin <= 0)) continue;
                char lab[48];
                snprintf(lab, sizeof lab, "%g ksps", rates[i] / 1e3);
                if (ImGui::Selectable(lab, std::fabs(s.netRateHz - rates[i]) < 1)) { s.netRateHz = rates[i]; pr.setD("tx.netRateHz", s.netRateHz); }
            }
            ImGui::EndCombo();
        }
        ImGui::TextDisabled("%s", tr("On the receiver choose the source OnAir SDR TX (UDP or TCP). The frequency above and the sample rate go with the signal."));
    }
    if (s.destKind == 3) {   // a sound card (a cable into another radio, or a virtual audio cable)
        const std::vector<std::string> devs = AudioOut::devices();
        ImGui::SetNextItemWidth(std::max(160.f * gUi, ImGui::GetContentRegionAvail().x - 120 * gUi));
        if (ImGui::BeginCombo("Output##sndtx", s.soundDevice.empty() ? tr("System default") : s.soundDevice.c_str())) {
            if (ImGui::Selectable(tr("System default"), s.soundDevice.empty())) { s.soundDevice.clear(); pr.setS("tx.soundDevice", ""); }
            for (const auto& d : devs) {
                if (d.empty()) continue;
                if (ImGui::Selectable(d.c_str(), d == s.soundDevice)) { s.soundDevice = d; pr.setS("tx.soundDevice", d.c_str()); }
            }
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(120 * gUi);
        char cur[32];
        snprintf(cur, sizeof cur, "%g kHz", s.soundRateHz / 1e3);
        if (ImGui::BeginCombo("Sample rate##sndtx", cur)) {
            for (int r : {8000, 11025, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000}) {
                if (r < bbMin - 1) continue;   // below what the mode's own bandwidth needs
                snprintf(cur, sizeof cur, "%g kHz", r / 1e3);
                if (ImGui::Selectable(cur, s.soundRateHz == r)) { s.soundRateHz = r; pr.setI("tx.soundRateHz", r); }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("The signal is made at this rate. A mode that needs a wider signal than the card can play is not offered here: use the network or an IQ file."));
        ImGui::SameLine();
        if (ImGui::Checkbox("Mono (real signal)##sndtx", &s.soundMono)) pr.setB("tx.soundMono", s.soundMono);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Off: left channel = I, right = Q (for an SDR or a program that takes IQ). On: the real part on both channels (a plain audio signal)."));
        ImGui::SetNextItemWidth(160 * gUi);
        float lv = s.soundLevel * 100.f;
        if (ImGui::SliderFloat("Level##sndtx", &lv, 5.f, 100.f, "%.0f %%")) { s.soundLevel = lv / 100.f; pr.setD("tx.soundLevel", s.soundLevel); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("The volume of the signal on the cable. Keep it low enough that the radio on the other end is not overdriven."));
    }
    ImGui::EndDisabled();
    if ((s.destKind == 2 || s.destKind == 3) && (running || s.sinkCounters)) {
        if (const TxSinkCounters* c = s.sinkCounters.get()) {
            const double sec = c->seconds();
            if (s.destKind == 2 && !s.netUdp) ImGui::Text("%s %d:%02d, %d %s", running ? "Sending:" : "Sent:", (int)sec / 60, (int)sec % 60, c->clients.load(), c->clients.load() == 1 ? "receiver connected" : "receivers connected");
            else ImGui::Text("%s %d:%02d", running ? "Sending:" : "Sent:", (int)sec / 60, (int)sec % 60);
        }
    }
    if (s.destKind == 1 && (running || s.ifCounters)) {
        const IqFileTxCounters* c = s.ifCounters.get();
        if (c) {
            const double mb = (double)c->bytes.load() / 1048576.0;
            const double sec = c->seconds();
            ImGui::Text("%s %.2f MB, %d:%02d.%d", running ? "Writing:" : "Written:", mb, (int)sec / 60, (int)sec % 60, (int)(sec * 10) % 10);
            if (!s.ifPathUsed.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", s.ifPathUsed.c_str()); }
        }
    }
}

// The IQ of the transmission on a TCP socket (tx_iqstream.h): for GNU Radio and other programs, on the radio, the file or the test path alike
TxIqStreamConfig txIqStreamFromPrefs() {
    plat::Prefs& p = plat::basePrefs();
    TxIqStreamConfig c;
    c.enabled = p.getB("tx.iqTcp", false);
    c.port = std::max(1, std::min(65534, (int)p.getI("tx.iqTcpPort", 7355)));
    c.bindAddr = p.getS("tx.iqTcpBind", "127.0.0.1");
    c.format = (TxIqFormat)std::max(0, std::min(4, (int)p.getI("tx.iqTcpFmt", 0)));
    c.headerLine = p.getB("tx.iqTcpHeader", false);
    return c;
}

void iqStreamPanel(TxUi& s, bool running) {
    plat::Prefs& pr = plat::basePrefs();
    (void)s;
    TxIqStreamConfig c = txIqStreamFromPrefs();
    ImGui::BeginDisabled(running);
    if (ImGui::Checkbox("Send the IQ over TCP##iqtcp", &c.enabled)) pr.setB("tx.iqTcp", c.enabled);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "Serves the IQ of the transmission on a TCP port while it runs (also in a test or into a file), for GNU Radio: a TCP source client, complex samples. It never stops a transmission; if the port cannot be opened the log says so.");
    if (c.enabled) {
        ImGui::SetNextItemWidth(100 * gUi);
        int port = c.port;
        if (ImGui::InputInt("Port##iqtcp", &port, 0, 0)) pr.setI("tx.iqTcpPort", std::max(1, std::min(65534, port)));
        ImGui::SameLine();
        char bind[64];
        snprintf(bind, sizeof bind, "%s", c.bindAddr.c_str());
        ImGui::SetNextItemWidth(130 * gUi);
        if (ImGui::InputText("Bind address##iqtcp", bind, sizeof bind)) pr.setS("tx.iqTcpBind", bind);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "127.0.0.1: this computer only (default). 0.0.0.0: any computer on the network can read the IQ.");
        const char* fm[] = {"cf32", "cs16", "ci16", "cs8", "cu8"};
        ImGui::SetNextItemWidth(100 * gUi);
        if (ImGui::BeginCombo("Format##iqtcp", fm[(int)c.format])) {
            for (int i = 0; i < 5; i++) if (ImGui::Selectable(fm[i], (int)c.format == i)) pr.setI("tx.iqTcpFmt", i);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Checkbox("JSON line first##iqtcp", &c.headerLine)) pr.setB("tx.iqTcpHeader", c.headerLine);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "Put one line of JSON (format, sample_rate, center_freq, mode) before the samples. Off: raw samples only; read the same line from port + 1.");
        ImGui::TextDisabled("Sample rate and centre frequency: connect to port %d and read one JSON line (it also works while nothing is sent).", c.port + 1);
    }
    ImGui::EndDisabled();
}

// External PTT: key a Hamlib rig of the radio list while the SDR transmits (an amplifier, a transverter or a sequencer), by the rig's own PTT method
void externalPttPanel(App& a, TxUi& s, bool running) {
    ImGui::BeginDisabled(running || s.dryRun);
    ImGui::Checkbox(tr("Key a rig's PTT while transmitting"), &s.pttRigOn);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", tr("For an amplifier, transverter or sequencer behind the SDR: the rig's PTT (CAT, RTS, DTR or VOX, as set up for the rig in the Ham view) is keyed just before the RF starts and released right after it stops. If the rig does not answer, the transmission goes on and a note says so."));
    if (s.pttRigOn) {
        if (a.hamlibRigs.empty()) ImGui::TextDisabled("%s", tr("No Hamlib rig in the radio list: add one with Add Hamlib rig."));
        else {
            s.pttRigIdx = std::max(0, std::min((int)a.hamlibRigs.size() - 1, s.pttRigIdx));
            auto name = [](const HamlibRig& r) { return !r.label.empty() ? r.label : r.path; };
            ImGui::SetNextItemWidth(260 * gUi);
            if (ImGui::BeginCombo(tr("Rig"), name(a.hamlibRigs[(size_t)s.pttRigIdx]).c_str())) {
                for (int i = 0; i < (int)a.hamlibRigs.size(); i++) if (ImGui::Selectable(name(a.hamlibRigs[(size_t)i]).c_str(), i == s.pttRigIdx)) s.pttRigIdx = i;
                ImGui::EndCombo();
            }
            static const char* const ptt[] = {"CAT", "RTS", "DTR", "VOX"};
            const int pt = std::max(0, std::min(3, a.hamlibRigs[(size_t)s.pttRigIdx].pttType));
            ImGui::TextDisabled(tr("PTT by %s (the rig's profile in the Ham view)."), ptt[pt]);
        }
    }
    ImGui::EndDisabled();
}

// The Basic block: radio, level, what to send; then Advanced (folded)
void stepSettings(App& a, TxUi& s, const DeviceInfo* radio, int conflict, const TxModeSpec* mode, bool running) {
    if (!mode) { ImGui::TextDisabled("%s", tr("Choose a signal in the list.")); return; }
    // 1. what to send (the Simple rows of the mode's table), 2. where it goes and how strong, 3. ARM and TRANSMIT in the header above
    ImGui::BeginDisabled(running);
    payloadPanel(s, *mode, running);
    ImGui::EndDisabled();
    ImGui::Spacing();
    // where the signal goes: one choice of three. A radio needs ARM; the dummy load (a test: the generator runs into nothing) and the IQ file do not.
    typo::separatorText(tr("Send to"));
    ImGui::BeginDisabled(running);
    {
        const int cur = s.destKind == 1 ? 2 : s.destKind == 2 ? 3 : s.destKind == 3 ? 4 : s.dryRun ? 1 : 0;
        const char* names[] = {tr("Radio"), tr("Dummy load (test, no RF)"), tr("IQ file"), tr("Network (to RX)"), tr("Sound card")};
        const char* tips[] = {tr("The signal goes to the transmit radio below. TRANSMIT needs ARM first."),
                              tr("Runs the signal generator at the radio's sample rate into nothing: no radio is opened and nothing is sent. The preview, meters and log show what would go out."),
                              tr("Writes the same IQ to a file instead (SigMF, WAV, raw ...): no radio is needed."),
                              tr("Sends the IQ over UDP or TCP to a receiver of OnAir SDR (on this computer or another): pick the source OnAir SDR TX there. The frequency and sample rate go along, so it tunes by itself."),
                              tr("Plays the signal on a sound card or a virtual audio cable (left = I, right = Q), for a cable into another radio.")};
        for (int i = 0; i < 5; i++) {
            if (i) ImGui::SameLine();
            if (ImGui::RadioButton(names[i], cur == i) && cur != i) {
                s.dryRun = i == 1;
                s.destKind = i == 2 ? 1 : i == 3 ? 2 : i == 4 ? 3 : 0;
                plat::basePrefs().setB("tx.dryRun", s.dryRun);
                plat::basePrefs().setI("tx.destKind", s.destKind);
                txArm(s, false);   // a new destination is armed again on purpose
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tips[i]);
        }
    }
    ImGui::EndDisabled();

    scheduleStatus(s);   // a planned start: when, and Cancel
    destinationPanel(s, *mode, running);
    if (!noRadio(s)) radioRow(a, s, radio, running);
    if (conflict && !noRadio(s)) {
        char b[400];
        snprintf(b, sizeof b, tr("%s is in use by RX %d, and this radio cannot receive and transmit at the same time. Choose another radio for transmitting, or stop that receiver first."), radio->name.c_str(), conflict);
        banner(Note::Warn, b);
    }
    if (s.destKind == 0) { rangeNote(s, radio); levelRow(s, radio); }
    if (running && s.destKind == 0) {   // a running radio can be retuned: the frequency and the level are live
        const bool differs = std::fabs(s.freqMhz - s.appliedMhz) > 1e-9 || std::fabs(s.gainDb - s.appliedGain) > 1e-3f;
        ImGui::BeginDisabled(!differs);
        if (ImGui::Button(tr("Apply frequency and level now"))) {
            std::string err;
            TxTune t = makeReq(s, *mode, false).tune;
            if (s.session.retune(t, err)) { s.appliedMhz = s.freqMhz; s.appliedGain = s.gainDb; s.freqSent = t.centerHz; s.error.clear(); }
            else s.error = err;
        }
        ImGui::EndDisabled();
    }


    ImGui::Spacing();
    ImGui::SetNextItemOpen(s.advOpen, ImGuiCond_Appearing);
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(1, 1, 1, 0.045f));
    s.advOpen = ImGui::CollapsingHeader(trw("Advanced"));
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Every setting of this signal: modulation, audio, filters, output and timing. The defaults are sensible; open this only to change them."));
    if (!s.advOpen) return;
    advancedPanel(s, *mode, running);
    // the test scene's own settings, for the generators whose table says so (the same widget as the receiver's test signal). Every other mode has its
    // settings in the table above: there the receiver's widget is not shown, because its noise, offset and fading controls do not belong to a transmitter.
    if (const ModeUi* mu = modeUi(familyOf(*mode)); mu && mu->synth && txParamFind(s.params, "scene.options")) {
        ImGui::BeginDisabled(running);
        if (ImGui::TreeNode(trw("Test scene settings (shared with the receiver's test signal)"))) {
            ImGui::TextDisabled("%s", tr("Noise, SNR and frequency offsets here are for the receiver's test signal: the transmitter always sends the clean signal."));
            const SynthConfig saved = a.tune.synth;
            a.tune.synth = s.synth;
            bool changed = false;
            mu->synth(a, changed);
            s.synth = a.tune.synth;
            a.tune.synth = saved;
            ImGui::TreePop();
        }
        ImGui::EndDisabled();
    }
    auto section = [](const char* name) { ImGui::Spacing(); ImGui::TextDisabled("%s", name); ImGui::Separator(); };
    if (s.destKind == 0) { section(tr("Radio")); radioControlPanel(s, radio, running); externalPttPanel(a, s, running); }
    section(tr("Schedule"));
    schedulePanel(s, running);
    section(tr("Other programs"));
    iqStreamPanel(s, running);
    if (s.destKind == 0) {
        ImGui::Spacing();
        if (ImGui::TreeNode(trw("Calibration of this radio"))) { calibrationPanel(a, s, radio, running); ImGui::TreePop(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("This radio's frequency correction, I/Q balance, carrier leak and measured output power. Saved per radio and applied to every transmission on it."));
    }
}

} // namespace txui
