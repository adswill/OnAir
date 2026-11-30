// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/scan/stt_queue.h"
#include <cstdio>
using namespace dect2::scan;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static SttClip clip(int64_t key, size_t n = 4) { SttClip c; c.key = key; c.pcm16k.assign(n, 0.5f); return c; }

int main() {
    // queue: full means the oldest waiting clip goes
    SttQueue q(2);
    CHECK(!q.push(clip(1)));
    CHECK(!q.push(clip(2)));
    CHECK(q.push(clip(3)));                       // drops key 1
    CHECK(q.waiting() == 2 && q.dropped() == 1);
    SttClip c;
    CHECK(q.take(c) && c.key == 2);               // oldest of what is left goes first
    CHECK(q.busy());
    CHECK(!q.take(c));                            // one at a time: nothing while a clip is in flight
    q.done();
    CHECK(!q.busy());
    CHECK(q.take(c) && c.key == 3 && c.pcm16k.size() == 4);
    q.done();
    CHECK(!q.take(c) && q.waiting() == 0);        // empty: nothing to take
    CHECK(q.capacity() == 2);

    // capacity below 1 is 1
    SttQueue one(0);
    CHECK(one.capacity() == 1);
    CHECK(!one.push(clip(7)));
    CHECK(one.push(clip(8)) && one.waiting() == 1 && one.dropped() == 1);

    // a full queue with a clip in flight: the in-flight clip is not counted, the waiting ones are
    SttQueue f(1);
    f.push(clip(10));
    SttClip first;
    CHECK(f.take(first) && first.key == 10);
    CHECK(!f.push(clip(11)));                     // room: the in-flight one does not count
    CHECK(f.push(clip(12)) && f.waiting() == 1);  // drops 11
    CHECK(f.dropped() == 1);

    // pre-roll keeps only the last samples, in order
    PreRoll p(5);
    const float a[3] = {1, 2, 3};
    p.push(a, 3);
    CHECK(p.data().size() == 3 && p.data()[0] == 1);
    const float b[4] = {4, 5, 6, 7};
    p.push(b, 4);                                 // 7 in all: the first 2 go
    CHECK(p.data().size() == 5 && p.data()[0] == 3 && p.data()[4] == 7);
    const float big[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    p.push(big, 8);                               // longer than the buffer: only its tail stays
    CHECK(p.data().size() == 5 && p.data()[0] == 3 && p.data()[4] == 7);
    p.clear();
    CHECK(p.data().empty());

    // only the speech modes are transcribed
    CHECK(voiceHunt("am") && voiceHunt("dmr") && voiceHunt("p25") && voiceHunt("nxdn"));
    CHECK(!voiceHunt("pocsag") && !voiceHunt("") && !voiceHunt("carrier"));

    if (gFail) { printf("%d failure(s)\n", gFail); return 1; }
    printf("test_scan_stt: all checks passed\n");
    return 0;
}
