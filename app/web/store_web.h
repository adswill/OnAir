// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The browser build (Emscripten): the file system is in memory and lost on reload, so the settings and the other small files live in
// /onair (IndexedDB, IDBFS). The big files (recordings) stay in /tmp (memory only, quota-free) until P3 moves them to OPFS.
// Desktop builds never use the store: everything here is plain data, the functions are no-ops outside __EMSCRIPTEN__.
#pragma once
#include <functional>

namespace webstore {

// Where the browser build keeps its files. Config and data are persistent; the big files are not.
inline constexpr const char* kConfigDir = "/onair/config";
inline constexpr const char* kDataDir = "/onair/data";
inline constexpr const char* kBigFilesDir = "/tmp/onair-recordings";

// A flush waits at least this long after the previous one (milliseconds).
inline constexpr double kFlushIntervalMs = 2000.0;

// How long a flush still has to wait, given the clock now and the time of the last flush (both in milliseconds). Zero when it may run now.
inline double flushWaitMs(double nowMs, double lastFlushMs) {
    const double wait = lastFlushMs + kFlushIntervalMs - nowMs;
    return wait > 0.0 ? wait : 0.0;
}

}  // namespace webstore

// Mounts IDBFS on /onair and loads what was saved before (FS.syncfs(true)); `ready` runs once that is done, also when the load failed
// (the app then starts with no saved settings and says so in the log). Call it first in main(), before anything writes under /onair,
// and start the app (load the settings, open the window) only from `ready`. Desktop: runs `ready` at once.
void webStoreInit(std::function<void()> ready);

// Saves the browser store to IndexedDB (FS.syncfs(false)). Debounced: at most one save every 2 s; a call inside that time is saved
// when the time has passed. Called after the settings are written (FilePrefs::flush) and by webStoreFlushNow().
void webStoreFlush();

// Saves at once, bypassing the debounce (page hidden or closing). Desktop: nothing.
void webStoreFlushNow();
