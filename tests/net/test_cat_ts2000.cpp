// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Kenwood TS-2000 CAT protocol that OmniRig speaks to OnAir over a serial port (pure parts: dect2/net/cat_ts2000.h).
#include "dect2/net/cat_ts2000.h"
using namespace dect2::apipol;

#include "../common/test_util.h"

struct Radio : RigctlRadio {
    double hz = 7074000;
    std::string mode = "USB";
    bool getFreq(double& f) override { f = hz; return true; }
    bool setFreq(double f) override { hz = f; return true; }
    bool getMode(std::string& m, int& p) override { m = mode; p = 0; return true; }
    bool setMode(const std::string& m, int) override { mode = m; return true; }
};

int main() {
    Radio r;
    Ts2000Session s;
    CHECK(ts2000Handle("FA", r, s) == "FA00007074000;", "FA reads 11 digits: %s", ts2000Handle("FA", r, s).c_str());
    CHECK(ts2000Handle("FA00014074500", r, s).empty() && r.hz == 14074500, "FA set retunes, no reply");
    CHECK(ts2000Handle("FA145500000", r, s) == "?;" && ts2000Handle("FA0001407", r, s) == "?;", "FA with a wrong digit count is refused");
    CHECK(ts2000Handle("FB", r, s) == "FB00014074500;", "FB follows the receiver until set");
    CHECK(ts2000Handle("FB00007100000", r, s).empty() && ts2000Handle("FB", r, s) == "FB00007100000;" && r.hz == 14074500, "FB is remembered and does not retune");
    const std::string f = ts2000Handle("IF", r, s);
    CHECK(f.size() == 38 && f.substr(0, 13) == "IF00014074500" && f.back() == ';', "IF is 38 characters: %s", f.c_str());
    CHECK(f[29] == '2' && f[28] == '0', "IF has the mode (USB = 2) after the TX/RX flag: %s", f.c_str());
    CHECK(ts2000Handle("MD", r, s) == "MD2;", "MD reads USB as 2");
    const struct { const char* rig; const char* n; } modes[] = {{"LSB", "1"}, {"USB", "2"}, {"CW", "3"}, {"FM", "4"}, {"AM", "5"}, {"CWR", "7"}};
    for (const auto& m : modes) {
        r.mode = m.rig;
        CHECK(ts2000Handle("MD", r, s) == std::string("MD") + m.n + ";", "mode %s reads as %s", m.rig, m.n);
        r.mode = "USB";
        CHECK(ts2000Handle(std::string("MD") + m.n, r, s).empty() && r.mode == m.rig, "MD%s sets %s", m.n, m.rig);
    }
    r.mode = "WFM";
    CHECK(ts2000Handle("MD", r, s) == "MD4;", "WFM reads as FM");
    r.mode = "USB";
    CHECK(ts2000Handle("MD6", r, s) == "?;" && ts2000Handle("MD9", r, s) == "?;" && r.mode == "USB", "FSK has no demodulator: refused, mode kept");
    CHECK(ts2000Handle("ID", r, s) == "ID019;", "ID is a TS-2000");
    CHECK(ts2000Handle("PS", r, s) == "PS1;" && ts2000Handle("AI", r, s) == "AI0;" && ts2000Handle("AI0", r, s).empty(), "PS and AI");
    CHECK(ts2000Handle("FR", r, s) == "FR0;" && ts2000Handle("FT0", r, s).empty() && ts2000Handle("FT1", r, s) == "?;", "VFO A only");
    CHECK(ts2000Handle("XX", r, s) == "?;" && ts2000Handle("", r, s) == "?;" && ts2000Handle("TX1", r, s) == "?;", "unknown commands: ?;");
    // a stream: several commands in one read, a command split across two reads
    Ts2000Session t;
    Radio r2;
    CHECK(ts2000Feed("FA;MD;", r2, t) == "FA00007074000;MD2;", "two commands in one read");
    CHECK(ts2000Feed("F", r2, t).empty() && ts2000Feed("A;ID;", r2, t) == "FA00007074000;ID019;", "a command split across reads");
    CHECK(ts2000Feed("FA00003573000;\r\nFA;", r2, t) == "FA00003573000;" && r2.hz == 3573000, "a setter then a read, CR LF skipped");
    CHECK(ts2000Feed("ZZ;", r2, t) == "?;", "unknown in a stream");
    return testSummary("cat_ts2000");
}
