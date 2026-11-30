// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// The Log tab's pure logic: the session source, search, mode filter, sort, per-frequency history and the hour strip.
#include "dect2/scan/log_view.h"
#include <cstdio>
using namespace dect2::scan;
using namespace dect2::scan::logview;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

int main() {
    ScanSession s;
    // time in ms; 2026-12-01 00:00:00 UTC = 1796083200 s
    const int64_t t0 = 1796083200LL * 1000;
    s.logHit(Hit{t0 + 3600 * 1000, 461.0375e6, "dmr", 1, "BS voice sync", 4000});      // 01:00 UTC
    s.logHit(Hit{t0 + 3600 * 1000 * 23, 124.9e6, "am", 2, "speech", 9000});             // 23:00 UTC
    s.logHit(Hit{t0 + 3600 * 1000 * 2, 461.0376e6, "dmr", 2, "", 1000});                // 02:00 UTC, same channel as the first
    s.logHit(Hit{t0 + 1000, 118.75e6, "", 1, "carrier only", 500});

    SessionLogSource src(s);
    const std::vector<LogRow> v = src.rows();
    CHECK(v.size() == 4 && v[0].mode == "dmr" && v[1].radioId == 2 && v[0].proof == "BS voice sync" && v[0].durationMs == 4000);
    CHECK(v[0].tags.empty());

    // mode list: sorted, unique, no empty mode
    const auto m = modes(v);
    CHECK(m.size() == 2 && m[0] == "am" && m[1] == "dmr");

    // search: frequency text, mode, case-insensitive, trimmed
    Query q;
    q.text = "461.03";
    CHECK(view(v, q, SortKey::Time, false).size() == 2);
    q.text = "  DMR ";
    CHECK(view(v, q, SortKey::Time, false).size() == 2);
    q.text = "124.9";
    CHECK(view(v, q, SortKey::Time, false).size() == 1);
    q.text = "zzz";
    CHECK(view(v, q, SortKey::Time, false).empty());
    // a tag matches too
    std::vector<LogRow> tagged = v;
    tagged[3].tags = {"Airport"};
    q.text = "airp";
    CHECK(view(tagged, q, SortKey::Time, false).size() == 1 && view(tagged, q, SortKey::Time, false)[0] == 3);

    // mode filter, combined with search
    Query qm;
    qm.mode = "DMR";
    auto dm = view(v, qm, SortKey::Time, false);
    CHECK(dm.size() == 2);
    qm.text = "461.0376";
    CHECK(view(v, qm, SortKey::Time, false).size() == 1);

    // sort by time: ascending and descending
    Query all;
    auto asc = view(v, all, SortKey::Time, false);
    CHECK(asc.size() == 4 && asc[0] == 3 && asc[1] == 0 && asc[2] == 2 && asc[3] == 1);
    auto desc = view(v, all, SortKey::Time, true);
    CHECK(desc.size() == 4 && desc[0] == 1 && desc[3] == 3);
    // sort by frequency: 118.75, 124.9, 461.0375, 461.0376
    auto byf = view(v, all, SortKey::Frequency, false);
    CHECK(byf.size() == 4 && byf[0] == 3 && byf[1] == 1 && byf[2] == 0 && byf[3] == 2);
    auto byfd = view(v, all, SortKey::Frequency, true);
    CHECK(byfd[0] == 2 && byfd[3] == 3);
    // equal frequencies: the earlier one first in ascending, the later one first in descending
    std::vector<LogRow> same = {LogRow{5000, 100e6, "", "", 0, -1, {}}, LogRow{1000, 100e6, "", "", 0, -1, {}}};
    auto sf = view(same, all, SortKey::Frequency, false);
    CHECK(sf[0] == 1 && sf[1] == 0);
    auto sfd = view(same, all, SortKey::Frequency, true);
    CHECK(sfd[0] == 0 && sfd[1] == 1);

    // per-frequency history: the two channels within 4 kHz, oldest first
    auto hist = historyAt(v, 461.0375e6);
    CHECK(hist.size() == 2 && hist[0] == 0 && hist[1] == 2);
    CHECK(historyAt(v, 433e6).empty());
    CHECK(historyAt(v, 461.0375e6 + 8000).empty());   // 8 kHz away from 461.0375 (and 7 kHz from 461.0376): not the same frequency

    // hour of day: UTC (offset 0), and a local zone of UTC+2 (offset 7200 s), and a negative offset wrapping past midnight
    CHECK(hourOf(t0, 0) == 0 && hourOf(t0 + 3600 * 1000 * 23, 0) == 23);
    CHECK(hourOf(t0 + 3600 * 1000 * 23, 7200) == 1);
    CHECK(hourOf(t0, -3600) == 23);
    CHECK(hourOf(t0 - 1000, 0) == 23);   // one second before midnight UTC

    HourCounts hc = hourHistogram(v, hist, 0);   // 01:00 and 02:00 UTC
    CHECK(hc[1] == 1 && hc[2] == 1 && hc[0] == 0);
    HourCounts all24 = hourHistogram(v, asc, 0);
    int total = 0;
    for (int c : all24) total += c;
    CHECK(total == 4);

    printf(gFail ? "test_scan_logview: %d FAILED\n" : "test_scan_logview: all passed\n", gFail);
    return gFail ? 1 : 0;
}
