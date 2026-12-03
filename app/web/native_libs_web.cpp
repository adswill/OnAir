// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Browser build: the radio libraries are linked into the page (tools/web/build_deps.sh builds them, patched for WebUSB), and the drivers
// (core/src/source/source_rtlsdr.cpp, source_airspy.cpp, source_airspyhf.cpp) find them as on the desktop, through dlopen / dlsym: the
// browser link wraps those (core/src/codec/wasm_libs.cpp), and a dlsym on one of these libraries answers with the function here.
// Desktop builds: nothing.
#ifdef __EMSCRIPTEN__
#include <rtl-sdr.h>
#include <libairspy/airspy.h>
#include <libairspyhf/airspyhf.h>
#include <cstring>

namespace {
struct E { const char* n; void* f; };
#define F(x) {#x, (void*)&x}
const E kRtl[] = {
    F(rtlsdr_get_device_count), F(rtlsdr_get_device_name), F(rtlsdr_get_device_usb_strings), F(rtlsdr_open), F(rtlsdr_close),
    F(rtlsdr_set_center_freq), F(rtlsdr_set_freq_correction), F(rtlsdr_get_tuner_type), F(rtlsdr_get_tuner_gains),
    F(rtlsdr_set_tuner_gain), F(rtlsdr_set_tuner_if_gain), F(rtlsdr_set_tuner_gain_mode), F(rtlsdr_set_sample_rate),
    F(rtlsdr_get_sample_rate), F(rtlsdr_set_agc_mode), F(rtlsdr_set_direct_sampling), F(rtlsdr_set_offset_tuning),
    F(rtlsdr_reset_buffer), F(rtlsdr_read_sync), F(rtlsdr_read_async), F(rtlsdr_cancel_async), F(rtlsdr_set_bias_tee),
    F(rtlsdr_get_center_freq), F(rtlsdr_get_freq_correction), F(rtlsdr_get_index_by_serial), F(rtlsdr_set_testmode),
    F(rtlsdr_set_xtal_freq), F(rtlsdr_get_xtal_freq), F(rtlsdr_get_usb_strings), F(rtlsdr_set_tuner_bandwidth),
};
const E kAirspy[] = {
    F(airspy_init), F(airspy_exit), F(airspy_list_devices), F(airspy_open), F(airspy_open_sn), F(airspy_open_fd), F(airspy_close),
    F(airspy_error_name), F(airspy_get_samplerates), F(airspy_set_samplerate), F(airspy_set_sample_type), F(airspy_set_packing),
    F(airspy_set_freq), F(airspy_set_lna_gain), F(airspy_set_mixer_gain), F(airspy_set_vga_gain), F(airspy_set_linearity_gain),
    F(airspy_set_sensitivity_gain), F(airspy_set_rf_bias), F(airspy_start_rx), F(airspy_stop_rx), F(airspy_is_streaming),
    F(airspy_version_string_read),
};
const E kAirspyHf[] = {
    F(airspyhf_list_devices), F(airspyhf_open_sn), F(airspyhf_open_fd), F(airspyhf_close), F(airspyhf_get_samplerates),
    F(airspyhf_set_samplerate), F(airspyhf_set_freq), F(airspyhf_start), F(airspyhf_stop), F(airspyhf_is_streaming),
    F(airspyhf_get_calibration), F(airspyhf_set_calibration), F(airspyhf_set_hf_agc), F(airspyhf_set_hf_agc_threshold),
    F(airspyhf_set_hf_att), F(airspyhf_set_hf_lna), F(airspyhf_set_lib_dsp), F(airspyhf_set_bias_tee), F(airspyhf_get_bias_tee_count),
};
#undef F
template <size_t N> void* find(const E (&t)[N], const char* name) {
    for (const E& e : t) if (std::strcmp(e.n, name) == 0) return e.f;
    return nullptr;
}
}  // namespace

// lib: "rtlsdr", "airspy" or "airspyhf". A function the library does not have (a fork's addition) answers nullptr: the driver does without.
extern "C" void* onair_native_web_symbol(const char* lib, const char* name) {
    if (std::strcmp(lib, "rtlsdr") == 0) return find(kRtl, name);
    if (std::strcmp(lib, "airspy") == 0) return find(kAirspy, name);
    if (std::strcmp(lib, "airspyhf") == 0) return find(kAirspyHf, name);
    return nullptr;
}
#endif
