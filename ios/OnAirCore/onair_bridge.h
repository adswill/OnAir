// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Plain C bridge between the iPhone app (Swift) and the receiver core (dect2::Engine). One engine per process. Receive only.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
// Creates the engine (once). resultsDir may be NULL. Returns 1.
int onair_init(const char* resultsDir);
// "fm" (WFM broadcast) or a sub-mode id such as "am". Returns 1 when known. Call before starting a source.
int onair_set_mode(const char* modeId);
// Each start stops a running source first. centreHz: the radio's centre frequency. Return NULL on success, else the error text (valid until the next call).
const char* onair_start_synthetic(double centreHz);
const char* onair_start_rtltcp(const char* host, int port, double centreHz);
const char* onair_start_spyserver(const char* host, int port, double centreHz);
void onair_stop(void);
int onair_running(void);
void onair_tune(double hz);
// Copies the newest spectrum line, max-decimated to n bins (dBFS). meta (4 doubles, may be NULL): centre Hz, span Hz, rms dBFS, clip fraction.
// Returns 1 when a new line was copied, 0 when nothing is new.
int onair_spectrum(float* out, int n, double* meta);
// The telemetry JSON of the active mode; NULL when nothing new. The caller frees the string with onair_free.
char* onair_telemetry_json(void);
void onair_free(char* p);
void onair_set_volume(float v, int mute);
// Audio for the AVAudioEngine source node: audio_ios.h dect2_ios_audio_pull().
int onair_audio_pull(float* out, uint32_t frames, int channels);
#ifdef __cplusplus
}
#endif
