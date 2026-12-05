// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Speech for screen reader users (#667), macOS: AVSpeechSynthesizer speaks in the system voice.
#include "a11y_speech.h"
#include "a11y_options.h"
#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>

namespace a11y {
bool systemScreenReaderRunning() { return [[NSWorkspace sharedWorkspace] isVoiceOverEnabled]; }

bool speak(const std::string& text, bool interrupt) {
    static AVSpeechSynthesizer* synth = [[AVSpeechSynthesizer alloc] init];
    if (text.empty()) return true;
    if (interrupt) [synth stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
    NSString* s = [NSString stringWithUTF8String:text.c_str()];
    if (!s) return true;
    AVSpeechUtterance* u = [AVSpeechUtterance speechUtteranceWithString:s];
    u.rate = avRate(speechParams().speed);   // Settings > Accessibility: speech speed and volume
    u.volume = clampVolume(speechParams().volume) / 100.0f;
    [synth speakUtterance:u];
    return true;
}
}  // namespace a11y
