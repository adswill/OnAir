// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The optional libxaac session (core/include/dect2/drm/xaac_lib.h) against a fake ixheaacd_dec_api: the order of the libxaac calls,
// the AudioSpecificConfig as the first input, the access unit as the input of DO_EXECUTE, a refused set-up, and the fall-through
// when no library is there. No real libxaac is needed.
#include "dect2/drm/xaac_lib.h"
#include "../common/test_util.h"
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace dect2::drm;

namespace {
std::vector<int32_t> gCmds;          // command codes, in call order
std::vector<uint8_t> gSetInputFirst; // first byte of the input block at each SET_INPUT_BYTES
void* gInPtr = nullptr;              // the input block (memory index 0, IA_MEMTYPE_INPUT)
int gExecFirst = -1;                 // first byte of the input block at DO_EXECUTE
int32_t gFatalOn = -1;               // command that gets a fatal status

int32_t fakeApi(void*, int32_t cmd, int32_t idx, void* v) {
    gCmds.push_back(cmd);
    if (cmd == 0x0004 && cmd == gFatalOn) return static_cast<int32_t>(0x80000000u);
    switch (cmd) {
    case 0x0002: *static_cast<uint32_t*>(v) = 256; break;                       // GET_API_SIZE
    case 0x0006: *static_cast<uint32_t*>(v) = 64; break;                        // GET_MEMTABS_SIZE
    case 0x0008: *static_cast<uint32_t*>(v) = 2; break;                         // GET_N_MEMTABS
    case 0x0011: *static_cast<uint32_t*>(v) = 32; break;                        // GET_MEM_INFO_SIZE
    case 0x0012: *static_cast<uint32_t*>(v) = 8; break;                         // GET_MEM_INFO_ALIGNMENT
    case 0x0013: *static_cast<uint32_t*>(v) = idx == 0 ? 0x02 : 0x03; break;   // GET_MEM_INFO_TYPE: input, output
    case 0x0016: if (idx == 0) gInPtr = v; break;                               // SET_MEM_PTR
    case 0x000C: gSetInputFirst.push_back(gInPtr ? *static_cast<uint8_t*>(gInPtr) : 0); break;  // SET_INPUT_BYTES
    case 0x0009: if (idx == 0x0100) gExecFirst = gInPtr ? *static_cast<uint8_t*>(gInPtr) : -1; break;  // EXECUTE DO_EXECUTE
    case 0x000D: *static_cast<uint32_t*>(v) = 8; break;                         // GET_OUTPUT_BYTES: four 16-bit samples
    case 0x0005:                                                                // GET_CONFIG_PARAM
        if (idx == 0x0001) *static_cast<int32_t*>(v) = 48000;                   // SAMP_FREQ
        if (idx == 0x0002) *static_cast<int32_t*>(v) = 2;                       // NUM_CHANNELS
        break;
    case 0x0003: if (idx == 0x0400) *static_cast<uint32_t*>(v) = 1; break;     // INIT_DONE_QUERY: done at once
    default: break;
    }
    return 0;
}

void* resolveFake(const char* s) { return std::string(s) == "ixheaacd_dec_api" ? reinterpret_cast<void*>(&fakeApi) : nullptr; }
} // namespace

int main() {
    const std::vector<uint8_t> asc{0x5A, 0x12}, au{0x80, 0x01, 0x02};

    // The library resolves through the seam; a missing symbol makes it unusable; a missing file must not crash.
    const XaacLib lib = XaacLib::fromResolver(resolveFake);
    CHECK(lib.ok(), "ixheaacd_dec_api was not resolved");
    CHECK(!XaacLib::fromResolver([](const char*) -> void* { return nullptr; }).ok(), "a missing symbol made a usable library");
    (void)XaacLib::load("/nonexistent/libxaacdec-none.so");

    // Open and one access unit: the call order, the ASC as the first input, the AU as the input of DO_EXECUTE.
    {
        XaacSession s(lib);
        CHECK(s.open(asc), "open refused at %s (0x%x)", s.lastStep(), (unsigned)s.lastError());
        const std::vector<int32_t> want = {0x0002, 0x0003, 0x0004, 0x0006, 0x0007, 0x0003, 0x0008,
                                           0x0011, 0x0012, 0x0013, 0x0016, 0x0011, 0x0012, 0x0013, 0x0016,
                                           0x000C, 0x0003, 0x0003, 0x0005, 0x0005};
        CHECK(gCmds == want, "open call order differs: %zu calls, expected %zu", gCmds.size(), want.size());
        CHECK(!gSetInputFirst.empty() && gSetInputFirst[0] == asc[0], "the ASC is not the first input");

        gCmds.clear();
        std::vector<int16_t> pcm; int rate = 0, ch = 0;
        CHECK(s.decode(au, pcm, rate, ch), "decode refused at %s", s.lastStep());
        const std::vector<int32_t> decodeWant = {0x000C, 0x0009, 0x000D};
        CHECK(gCmds == decodeWant, "decode call order differs (%zu calls)", gCmds.size());
        CHECK(gExecFirst == au[0], "the access unit was not the input of DO_EXECUTE (first byte %d)", gExecFirst);
        CHECK(rate == 48000 && ch == 2, "rate %d channels %d", rate, ch);
        CHECK(pcm.size() == 4, "%zu samples, expected 4", pcm.size());
    }

    // A fatal status while setting the MP4 flag refuses the session, names the step and leaves nothing open.
    {
        gCmds.clear(); gFatalOn = 0x0004;
        XaacSession bad(lib);
        CHECK(!bad.open(asc), "a fatal status at SET_CONFIG was accepted");
        CHECK(std::string(bad.lastStep()) == "SET_CONFIG_MP4FLAG", "refusal named step %s", bad.lastStep());
        CHECK(!bad.isOpen(), "a refused session is open");
        gFatalOn = -1;
    }

    // Fall-through: with no library there is nothing to open and no call is made.
    {
        XaacLib::setSharedForTest(XaacLib());
        CHECK(!XaacLib::shared().ok(), "a cleared shared library reports ok");
        gCmds.clear();
        XaacSession none(XaacLib::shared());
        CHECK(!none.open(asc) && !none.isOpen(), "a session on no library opened");
        CHECK(gCmds.empty(), "a session on no library made %zu calls", gCmds.size());
        XaacLib::setSharedForTest(lib);
        CHECK(XaacLib::shared().ok(), "the shared library did not take the test library");
        XaacLib::setSharedForTest(XaacLib());
    }
    return testSummary("drm_xhe_xaac");
}
