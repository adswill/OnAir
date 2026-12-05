// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "store_web.h"

#ifdef __EMSCRIPTEN__
#include "../platform/platform.h"
#include <emscripten.h>
#include <cstdio>

namespace {

std::function<void()> gReady;        // the app's start, kept until the load from IndexedDB is done
bool gReadyDone = false;             // the load is done: the settings may be read and written now
int gInFlight = 0;                   // FS.syncfs(false) calls not answered yet
bool gPending = false;               // a flush was asked for while one was in flight
bool gTimerSet = false;              // a debounce timer is waiting
double gLastFlushMs = -1e12;         // when the last save started

void syncSave() {
    gInFlight++;
    gLastFlushMs = emscripten_get_now();
    EM_ASM({
        FS.syncfs(false, function (err) {
            if (err) console.error('OnAir: saving the browser store failed: ' + err);
            _onairWebStoreSaved();
        });
    });
}

void timerFired(void*) {
    gTimerSet = false;
    webStoreFlush();
}

}  // namespace

extern "C" {

// Called by the IDBFS load (FS.syncfs(true)) when it is done: starts the app once.
EMSCRIPTEN_KEEPALIVE void onairWebStoreLoaded() {
    gReadyDone = true;
    if (gReady) { auto go = gReady; gReady = nullptr; go(); }
}

// Called by each FS.syncfs(false) answer: a flush asked for meanwhile now runs.
EMSCRIPTEN_KEEPALIVE void onairWebStoreSaved() {
    gInFlight--;
    if (gPending) { gPending = false; webStoreFlush(); }
}

// The page is hidden or closing: the settings are written to the store now, not after the debounce.
EMSCRIPTEN_KEEPALIVE void onairWebStoreHidden() {
    if (!gReadyDone) return;
    plat::basePrefs().flush();   // a change not yet written to the file goes to the store with the rest
    webStoreFlushNow();
}

}  // extern "C"

void webStoreInit(std::function<void()> ready) {
    gReady = std::move(ready);
    EM_ASM({
        FS.mkdir('/onair');
        FS.mount(IDBFS, {}, '/onair');
        FS.mkdir('/onair/config');
        FS.mkdir('/onair/data');
        FS.syncfs(true, function (err) {
            if (err) console.error('OnAir: loading the browser store failed: ' + err);
            _onairWebStoreLoaded();
        });
        document.addEventListener('visibilitychange', function () {
            if (document.visibilityState === 'hidden') _onairWebStoreHidden();
        });
        window.addEventListener('pagehide', function () { _onairWebStoreHidden(); });
    });
    std::fprintf(stderr, "OnAir SDR: settings are kept in the browser store (%s, %s)\n", webstore::kConfigDir, webstore::kDataDir);
}

void webStoreFlush() {
    if (!gReadyDone) return;   // nothing is written before the load (the store would be overwritten by it)
    if (gInFlight > 0) { gPending = true; return; }
    const double wait = webstore::flushWaitMs(emscripten_get_now(), gLastFlushMs);
    if (wait <= 0.0) { syncSave(); return; }
    if (!gTimerSet) { gTimerSet = true; emscripten_async_call(timerFired, nullptr, static_cast<int>(wait) + 1); }
}

void webStoreFlushNow() {
    if (!gReadyDone) return;
    syncSave();   // concurrent saves are fine: IDBFS queues them
}

#else   // desktop: the files are on the disk already, the start does not wait

void webStoreInit(std::function<void()> ready) { if (ready) ready(); }
void webStoreFlush() {}
void webStoreFlushNow() {}

#endif
