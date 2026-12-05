// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Speech for screen reader users (#667), Windows and Linux. Windows: SAPI through COM late binding ("SAPI.SpVoice", no SAPI headers needed).
// Linux: speech-dispatcher (libspeechd.so.2) opened at run time, nothing to link; silent when it is not installed.
#include "a11y_speech.h"
#include "a11y_options.h"
#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#else
#include <dlfcn.h>
#endif

namespace a11y {
#ifdef _WIN32
bool speak(const std::string& text, bool interrupt) {
    static IDispatch* voice = nullptr;
    static bool tried = false;
    static DISPID speakId = 0;
    if (!tried) {
        tried = true;
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        CLSID clsid;
        if (SUCCEEDED(CLSIDFromProgID(L"SAPI.SpVoice", &clsid)) && SUCCEEDED(CoCreateInstance(clsid, nullptr, CLSCTX_ALL, IID_IDispatch, reinterpret_cast<void**>(&voice)))) {
            OLECHAR* n = const_cast<OLECHAR*>(L"Speak");
            if (FAILED(voice->GetIDsOfNames(IID_NULL, &n, 1, LOCALE_USER_DEFAULT, &speakId))) { voice->Release(); voice = nullptr; }
        } else voice = nullptr;
    }
    if (!voice || text.empty()) return voice != nullptr;
    static float lastSpeed = -1, lastVol = -1;   // Settings > Accessibility: the SpVoice Rate (-10..10) and Volume (0..100) properties, set when they change
    if (speechParams().speed != lastSpeed || speechParams().volume != lastVol) {
        lastSpeed = speechParams().speed; lastVol = speechParams().volume;
        const struct { const wchar_t* name; int v; } props[2] = {{L"Rate", sapiRate(lastSpeed)}, {L"Volume", clampVolume(lastVol)}};
        for (const auto& pr : props) {
            DISPID id = 0, put = DISPID_PROPERTYPUT;
            OLECHAR* nm = const_cast<OLECHAR*>(pr.name);
            if (FAILED(voice->GetIDsOfNames(IID_NULL, &nm, 1, LOCALE_USER_DEFAULT, &id))) continue;
            VARIANT arg; VariantInit(&arg); arg.vt = VT_I4; arg.lVal = pr.v;
            DISPPARAMS pp = {&arg, &put, 1, 1};
            voice->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUT, &pp, nullptr, nullptr, nullptr);
        }
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (n <= 0) return true;
    BSTR b = SysAllocStringLen(nullptr, static_cast<UINT>(n - 1));
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, b, n);
    VARIANT args[2];   // Invoke takes the arguments in reverse order: Flags, then Text. 1 = asynchronous, 2 = purge what is being spoken
    VariantInit(&args[0]); args[0].vt = VT_I4; args[0].lVal = interrupt ? 3 : 1;
    VariantInit(&args[1]); args[1].vt = VT_BSTR; args[1].bstrVal = b;
    DISPPARAMS dp = {args, nullptr, 2, 0};
    VARIANT res; VariantInit(&res);
    voice->Invoke(speakId, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &dp, &res, nullptr, nullptr);
    SysFreeString(b);
    return true;
}
#else
namespace {
typedef void* (*OpenFn)(const char*, const char*, const char*, int, int*);
typedef int (*SayFn)(void*, int, const char*);
typedef int (*CancelFn)(void*);
typedef int (*SetIntFn)(void*, int);
}
bool speak(const std::string& text, bool interrupt) {
    static void* conn = nullptr;
    static SayFn say = nullptr;
    static CancelFn cancel = nullptr;
    static SetIntFn setRate = nullptr, setVol = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        void* lib = dlopen("libspeechd.so.2", RTLD_LAZY);
        if (lib) {
            OpenFn open = reinterpret_cast<OpenFn>(dlsym(lib, "spd_open"));
            say = reinterpret_cast<SayFn>(dlsym(lib, "spd_say"));
            cancel = reinterpret_cast<CancelFn>(dlsym(lib, "spd_cancel"));
            setRate = reinterpret_cast<SetIntFn>(dlsym(lib, "spd_set_voice_rate"));
            setVol = reinterpret_cast<SetIntFn>(dlsym(lib, "spd_set_volume"));
            if (open && say) conn = open("onair", "main", nullptr, 0 /* SPD_MODE_SINGLE */, nullptr);
        }
    }
    if (!conn || !say || text.empty()) return conn != nullptr && say != nullptr;
    static float lastSpeed = -1, lastVol = -1;   // Settings > Accessibility: speech speed and volume
    if (speechParams().speed != lastSpeed || speechParams().volume != lastVol) {
        lastSpeed = speechParams().speed; lastVol = speechParams().volume;
        if (setRate) setRate(conn, spdRate(lastSpeed));
        if (setVol) setVol(conn, spdVolume(lastVol));
    }
    if (interrupt && cancel) cancel(conn);
    say(conn, 2 /* SPD_MESSAGE */, text.c_str());
    return true;
}
#endif

#ifdef _WIN32
bool systemScreenReaderRunning() { BOOL on = FALSE; return SystemParametersInfoW(SPI_GETSCREENREADER, 0, &on, 0) && on; }
#else
bool systemScreenReaderRunning() { return false; }   // no query on Linux: the Settings switch decides
#endif
}  // namespace a11y
