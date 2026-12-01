// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The few functions and constants of Signal Hound's three device APIs that source_signalhound.cpp uses: the BB API (bb_api, for the
// BB60A / BB60C / BB60D), the SP API (sp_api, for the SP145) and the SM API (sm_api, for the SM200 and SM435). They are declared here
// from the API manuals of Signal Hound's SDK, so that nothing of Signal Hound's is needed to build OnAir. The libraries themselves are
// the user's to install; they are loaded at run time. docs/SIGNAL-HOUND.md
#pragma once
#include <cstdint>

namespace dect2 {
namespace sighound {

// Every function returns a status: 0 is "no error", a negative value an error, a positive one a warning (the call was carried out).
typedef int Status;
constexpr Status kNoError = 0;
constexpr Status kBbAdcOverflow = 2;   // bbADCOverflow: returned with a block whose samples were clipped at the input
constexpr Status kSpAdcOverflow = 3;   // spADCOverflow
constexpr Status kSmAdcOverflow = 2;   // smAdcOverflow

constexpr int kAuto = -1;              // gain and attenuation: chosen by the API from the reference level
constexpr int kData32fc = 0;           // float32 I/Q pairs, scaled so that I*I + Q*Q is the power in mW
constexpr int kFalse = 0, kTrue = 1;   // SpBool, SmBool
constexpr int kRefInternal = 0, kRefExternal = 1;   // SpReference, SmReference: the 10 MHz in port

// ---- BB API
constexpr int kBbMaxDevices = 8;
constexpr int kBbTypeBb60a = 1, kBbTypeBb60c = 2, kBbTypeBb60d = 3;
constexpr uint32_t kBbStreaming = 4, kBbStreamIq = 0;   // bbInitiate: mode, flag
constexpr uint32_t kBb60cPort1RefIn = 0x8;              // bbConfigureIO, BB60C: port 1 takes an external 10 MHz (0: the internal one)
constexpr uint32_t kBb60dPort1RefIn = 1;                // bbConfigureIO, BB60D: the same (0: port 1 off)

// ---- SP API
constexpr int kSpMaxDevices = 9;
constexpr int kSpModeIqStreaming = 3;                   // spConfigure
constexpr int kSpTypeSp145a = 0, kSpTypeSp145b = 1;

// ---- SM API
constexpr int kSmMaxDevices = 16;
constexpr int kSmModeIqStreaming = 3;                   // smConfigure
constexpr int kSmBaseRateNative = 0;                    // smSetIQBaseSampleRate: 50 Msps over USB
constexpr int kSmTypeSm200a = 0, kSmTypeSm200b = 1, kSmTypeSm200c = 2, kSmTypeSm435b = 3, kSmTypeSm435c = 4;

// The functions, as the libraries export them (C linkage, the platform's default calling convention). `device` is the handle an open
// call hands out.
extern "C" {
typedef const char* (*ErrorStringFn)(Status);                          // bbGetErrorString, spGetErrorString, smGetErrorString
typedef const char* (*VersionFn)(void);                                // bbGetAPIVersion, spGetAPIVersion, smGetAPIVersion
typedef Status (*OpenBySerialFn)(int* device, int serial);             // bbOpenDeviceBySerialNumber, spOpenDeviceBySerial, smOpenDeviceBySerial
typedef Status (*DeviceFn)(int device);                                // ...CloseDevice, ...Abort
typedef Status (*SetIntFn)(int device, int value);                     // attenuator, decimation, data type, reference, mode ...
typedef Status (*SetDoubleFn)(int device, double value);               // reference level, centre frequency, bandwidth
typedef Status (*GetIntFn)(int device, int* value);                    // bbGetDeviceType, spGetDeviceType
typedef Status (*GetIqParametersFn)(int device, double* sampleRate, double* bandwidth);   // bbQueryIQParameters, spGetIQParameters, smGetIQParameters

typedef Status (*BbListFn)(int serials[kBbMaxDevices], int types[kBbMaxDevices], int* count);   // bbGetSerialNumberList2
typedef Status (*BbGainAttenFn)(int device, int gain, int atten);      // bbConfigureGainAtten
typedef Status (*BbConfigureIqFn)(int device, int decimation, double bandwidth);   // bbConfigureIQ
typedef Status (*BbTwoWordsFn)(int device, uint32_t a, uint32_t b);    // bbInitiate (mode, flag), bbConfigureIO (port 1, port 2)
typedef Status (*BbGetIqFn)(int device, void* iq, int pairs, int* triggers, int triggerCount, int purge, int* remaining, int* sampleLoss, int* sec, int* nano);   // bbGetIQUnpacked

typedef Status (*SpListFn)(int* serials, int* count);                  // spGetDeviceList: count is the size of the array on the way in
typedef Status (*SmListFn)(int* serials, int* types, int* count);      // smGetDeviceList2 (USB devices only)
typedef Status (*SmBandwidthFn)(int device, int softwareFilter, double bandwidth);   // smSetIQBandwidth
// spGetIQ, smGetIQ: blocks until the pairs are there
typedef Status (*GetIqFn)(int device, void* iq, int pairs, double* triggers, int triggerCount, int64_t* nsSinceEpoch, int purge, int* sampleLoss, int* remaining);
}

} // namespace sighound
} // namespace dect2
