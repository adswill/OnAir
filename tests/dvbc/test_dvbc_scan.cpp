// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-C cable scan, pure parts: the raster centres (agreeing with dvbcChannelCentreMhz), the symbol rate and QAM tries per centre, and the
// channel list text: round trip, skipped bad lines, sanitised programme names and save / load through a file.
#include "dect2/dvbc/dvbc_rx.h"
#include "dect2/dvbc/dvbc_scan.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>
using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    // raster: 114 + 8 k up to 858 MHz, 94 centres, each one a fixed point of the receiver's snapping
    const std::vector<double> rc = dvbcRasterCentres();
    CHECK(rc.size() == 94, "raster has %zu centres, want 94", rc.size());
    CHECK(!rc.empty() && rc.front() == 114.0 && rc.back() == 858.0, "raster ends are 114 and 858");
    bool snapOk = true;
    for (double f : rc) if (std::fabs(dvbcChannelCentreMhz(f) - f) > 1e-9) snapOk = false;
    CHECK(snapOk, "every raster centre is a dvbcChannelCentreMhz fixed point");
    const std::vector<double> small = dvbcRasterCentres(114, 122, 8);
    CHECK(small.size() == 2 && small[1] == 122.0, "114..122 gives two centres");
    CHECK(dvbcRasterCentres(858, 114, 8).empty(), "reversed range is empty");
    CHECK(dvbcRasterCentres(114, 858, 0).empty(), "zero step is empty");

    // tries: 94 centres x 2 symbol rates x 2 QAM orders, frequency first
    const std::vector<CableTry> tr = dvbcScanTries(rc);
    CHECK(tr.size() == 94 * 4, "tries = %zu, want 376", tr.size());
    CHECK(tr.size() >= 4 && tr[0].freqMhz == 114 && tr[0].symbolRateKbd == 6900 && tr[0].qam == 64, "first try is 114 MHz 6900 64-QAM");
    CHECK(tr.size() >= 4 && tr[1].qam == 256 && tr[2].symbolRateKbd == 6875 && tr[2].qam == 64, "try order: QAM, then symbol rate");
    CHECK(tr.size() >= 5 && tr[4].freqMhz == 122, "next centre starts after four tries");
    CHECK(dvbcScanTries({}).empty(), "no centres, no tries");

    // list text: round trip keeps frequency, rate, QAM and names; tabs and '|' in a name become spaces
    std::vector<CableChannel> list(2);
    list[0].freqMhz = 474.0;
    list[0].symbolRateKbd = 6900;
    list[0].qam = 64;
    list[0].programmes = {"News 24", "Sport|HD\tone"};
    list[1].freqMhz = 762.0;
    list[1].symbolRateKbd = 6875;
    list[1].qam = 256;
    const std::string text = dvbcScanListText(list);
    const std::vector<CableChannel> back = dvbcScanListParse(text);
    CHECK(back.size() == 2, "round trip has %zu channels, want 2", back.size());
    if (back.size() == 2) {
        CHECK(std::fabs(back[0].freqMhz - 474.0) < 1e-9 && back[0].symbolRateKbd == 6900 && back[0].qam == 64, "channel 1 fields round trip");
        CHECK(back[0].programmes.size() == 2 && back[0].programmes[0] == "News 24" && back[0].programmes[1] == "Sport HD one",
              "programme names: | and tab inside a name become spaces (the format in dvbc_scan.h), the name stays one");
        CHECK(std::fabs(back[1].freqMhz - 762.0) < 1e-9 && back[1].symbolRateKbd == 6875 && back[1].qam == 256 && back[1].programmes.empty(),
              "channel 2 fields round trip with no names");
    }

    // bad lines are skipped, CRLF lines are read, comments and blanks are ignored
    const std::string messy =
        "# comment\n\n"
        "474\t6900\t64\tA\n"
        "junk\n"
        "474\t6900\t50\tbad qam\n"
        "474\t99\t64\tbad rate\n"
        "-5\t6900\t64\tbad freq\n"
        "522.5\t6875\t256\tB\r\n"
        "538\t6900\t64\n";
    const std::vector<CableChannel> m = dvbcScanListParse(messy);
    CHECK(m.size() == 3, "messy list gives %zu channels, want 3", m.size());
    if (m.size() == 3) {
        CHECK(m[1].freqMhz == 522.5 && m[1].qam == 256 && m[1].programmes.size() == 1 && m[1].programmes[0] == "B", "CRLF line parsed, name without CR");
        CHECK(m[2].freqMhz == 538.0 && m[2].programmes.empty(), "line with no name field is kept");
    }
    CHECK(dvbcScanListParse("").empty(), "empty text gives an empty list");

    // save / load through a file, and a missing file leaves the list alone
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "dvbc_scan_test";
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "cable_scan.txt").string();
    CHECK(dvbcScanListSave(path, list), "save to %s", path.c_str());
    std::vector<CableChannel> loaded;
    CHECK(dvbcScanListLoad(path, loaded), "load from %s", path.c_str());
    CHECK(loaded.size() == 2 && loaded[0].programmes.size() == 2 && loaded[1].qam == 256, "loaded list matches the saved one");
    CHECK(!std::filesystem::exists(path + ".tmp"), "no temporary file left behind");
    std::vector<CableChannel> keep = list;
    CHECK(!dvbcScanListLoad((dir / "missing.txt").string(), keep), "missing file reports failure");
    CHECK(keep.size() == 2, "failed load leaves the list unchanged");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    if (fails) { printf("%d failure(s)\n", fails); return 1; }
    printf("dvbc_scan: all checks passed\n");
    return 0;
}
