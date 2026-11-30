// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Optional USAC (xHE-AAC) decoder that the user installs: libxaac (ittiam-systems/libxaac, Apache-2.0), found and loaded at run time.
// It is never shipped or linked. It is tried before libfdk-aac (drm_usac_lib.h). Only its one entry point, ixheaacd_dec_api, is used,
// in MP4 mode: the first input is the raw AudioSpecificConfig, then one raw access unit per execute.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace dect2 { namespace drm {

struct XaacLib {
    // ixheaacd_dec_api(obj, cmd, idx, value): the libxaac command interface (ixheaacd_apicmd_standards.h)
    typedef int32_t (*ApiFn)(void* obj, int32_t cmd, int32_t idx, void* value);
    ApiFn api = nullptr;
    bool ok() const { return api != nullptr; }

    // Resolves ixheaacd_dec_api through `sym` (name -> address or null).
    static XaacLib fromResolver(const std::function<void*(const char*)>& sym);
    // Loads libxaac (or the library named by `path` when not empty; DECT2_XAAC_LIB is tried next).
    static XaacLib load(const std::string& path = std::string());
    static std::vector<std::string> codecFolderCandidates();   // libxaac files in the OnAir codecs folders, in the order tried
    static const char* libraryHint();                          // names to install, for the in-app message

    struct Report {
        bool loaded = false;
        std::string path;                  // the library that loaded (a bare name when the system search found it)
        std::vector<std::string> failed;   // "<file>: <reason>" for files that exist but did not load
    };
    static Report lastReport();
    // The process-wide library: loaded on first use, and again after rescan().
    static XaacLib shared();
    static void rescan();
    static void setSharedForTest(const XaacLib& l);
    static uint64_t generation();
};

// One decoder session on top of XaacLib: open with the ASC, feed raw access units, get 16-bit PCM.
class XaacSession {
public:
    explicit XaacSession(const XaacLib& lib) : lib_(lib) {}
    ~XaacSession() { close(); }
    XaacSession(const XaacSession&) = delete;
    XaacSession& operator=(const XaacSession&) = delete;
    // Runs the libxaac set-up (object, memory tables, MP4 mode, init with the ASC). False + lastStep() when a call refused it.
    bool open(const std::vector<uint8_t>& asc);
    // Interleaved PCM of one access unit. True with lastError() != 0 when libxaac concealed a non-fatal error.
    bool decode(const std::vector<uint8_t>& au, std::vector<int16_t>& pcm, int& rate, int& channels);
    void close();
    bool isOpen() const { return h_ != nullptr; }
    int lastError() const { return err_; }
    const char* lastStep() const { return step_; }
private:
    XaacLib lib_;
    void* h_ = nullptr;                              // the decoder object (obj_)
    std::vector<uint64_t> obj_;                      // the object, 8-byte aligned
    std::vector<uint8_t> memtab_;                    // the table memory
    std::vector<std::vector<uint8_t>> blocks_;       // the memory blocks the library asked for
    uint8_t* in_ = nullptr; uint32_t inSize_ = 0;    // IA_MEMTYPE_INPUT block
    uint8_t* out_ = nullptr; uint32_t outSize_ = 0;  // IA_MEMTYPE_OUTPUT block
    int rate_ = 0, ch_ = 0;                          // IA_XHEAAC_DEC_CONFIG_PARAM_SAMP_FREQ / NUM_CHANNELS after init
    int err_ = 0;
    const char* step_ = "";
};

}} // namespace dect2::drm
