// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// "Also send to": a copy of the sound every mode plays goes to a second output device, for example a virtual audio cable that fldigi, WSJT-X or
// DSD reads. The copy is taken from the mode's own sound before the speaker chain (squelch, tone, AGC) and before the volume slider, so a
// listening setting does not change what a decoder reads. The second device has its own volume, and the speaker can be silenced. Monitor
// outputs (audio_monitor.h) are not copied; the monitor has its own second output.
#pragma once
#include <functional>
#include <memory>
#include <string>

namespace dect2 {

struct AudioMirrorConfig {
    bool on = false;
    std::string device;           // "" = the system default output
    float volume = 1.f;           // 0..1, the copy's level
    bool muteSpeaker = false;     // silence the speaker; the sound still goes to the second device
    bool operator==(const AudioMirrorConfig& o) const {
        return on == o.on && device == o.device && volume == o.volume && muteSpeaker == o.muteSpeaker;
    }
};

class AudioMirror {
public:
    // Applied from the preferences every UI frame (audio_control_ui.cpp); reopens the device only when the device or on/off changes.
    static void configure(const AudioMirrorConfig& c);
    static AudioMirrorConfig config();
    static std::string error();   // why the second device did not open ("" when fine)
    // AudioOut::write() hook for non-monitor outputs: interleaved stereo at `rate`, the mode's sound before volume and chain.
    static void offer(const float* stereo, int frames, int rate);
    // true only while the copy is running and the speaker is to be silent (AudioOut::write() then writes silence to the speaker ring).
    static bool speakerMuted();
    // Tests: the copies go to `sink` (interleaved stereo, frames, rate) instead of a device. An empty function removes it.
    static void setSink(std::function<void(const float*, int, int)> sink);
};

}  // namespace dect2
