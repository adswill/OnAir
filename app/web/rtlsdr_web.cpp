// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Browser build: librtlsdr is linked into the page (tools/web/build_deps.sh builds it, patched for WebUSB), and the RTL-SDR driver
// (core/src/source/source_rtlsdr.cpp) finds it as on the desktop, through dlopen / dlsym: the browser link wraps those
// (core/src/codec/wasm_libs.cpp), and a dlsym on librtlsdr answers with the function here. Desktop builds: nothing.
#ifdef __EMSCRIPTEN__
#include <rtl-sdr.h>
#include <cstring>

extern "C" void* onair_rtlsdr_web_symbol(const char* name) {
    struct E { const char* n; void* f; };
#define F(x) {#x, (void*)&x}
    static const E t[] = {
        F(rtlsdr_get_device_count), F(rtlsdr_get_device_name), F(rtlsdr_get_device_usb_strings), F(rtlsdr_open), F(rtlsdr_close),
        F(rtlsdr_set_center_freq), F(rtlsdr_set_freq_correction), F(rtlsdr_get_tuner_type), F(rtlsdr_get_tuner_gains),
        F(rtlsdr_set_tuner_gain), F(rtlsdr_set_tuner_if_gain), F(rtlsdr_set_tuner_gain_mode), F(rtlsdr_set_sample_rate),
        F(rtlsdr_get_sample_rate), F(rtlsdr_set_agc_mode), F(rtlsdr_set_direct_sampling), F(rtlsdr_set_offset_tuning),
        F(rtlsdr_reset_buffer), F(rtlsdr_read_sync), F(rtlsdr_read_async), F(rtlsdr_cancel_async), F(rtlsdr_set_bias_tee),
        F(rtlsdr_get_center_freq), F(rtlsdr_get_freq_correction), F(rtlsdr_get_index_by_serial), F(rtlsdr_set_testmode),
        F(rtlsdr_set_xtal_freq), F(rtlsdr_get_xtal_freq), F(rtlsdr_get_usb_strings), F(rtlsdr_set_tuner_bandwidth),
    };
#undef F
    for (const E& e : t) if (std::strcmp(e.n, name) == 0) return e.f;
    return nullptr;   // (rtlsdr_check_dongle_model and the other additions of forks: not in this library, the driver does without)
}
#endif
