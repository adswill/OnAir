// SPDX-License-Identifier: GPL-3.0-or-later
// The browser build links without ASYNCIFY (CMakeLists.txt). libusb's WebUSB back end awaits on the main thread only, so OnAir calls libusb
// from worker threads; this stands in for embind's _emval_await so a call on the main thread stops with a clear message instead of a hang.
addToLibrary({
  _emval_await: (promise) => {
    abort('libusb was called on the main thread; the browser build must call it from a worker thread');
  },
});
