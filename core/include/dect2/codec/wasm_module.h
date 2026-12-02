// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Browser build: a codec the user built as WebAssembly (onair-codec-<id>.wasm, libfaad.wasm ...) and imported in Settings > Codecs.
//
// A web page cannot load a native library, so each codec is a WebAssembly module of its own (emcc -sSTANDALONE_WASM --no-entry, see
// tools/codec-builder). It runs on a worker thread of its own with its own memory: every call is passed to that thread and the
// caller waits for the answer, so a codec's handles (pointers into its memory) stay valid whichever thread of OnAir uses them, and a
// codec that traps (a bad build, a crash) only stops itself: the call returns an error and the module is not used again.
//
// Desktop builds: available() is false and load() refuses.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace dect2::codec::wasm {

class Module;

bool available();   // true in the browser build

// Loads a module file (synchronous: compiled and started on its new thread). nullptr and err on failure.
std::shared_ptr<Module> load(const std::string& path, std::string& err);

// The calls below may only be made inside run(): they execute on the module's thread.
class Module {
public:
    virtual ~Module() = default;
    // Runs f on the module's thread and waits for it. false: the module had trapped before or traps now (it is then broken).
    virtual bool run(const std::function<void(Module&)>& f) = 0;
    virtual bool broken() const = 0;
    virtual std::string error() const = 0;   // why it broke
    virtual bool has(const char* fn) = 0;
    // A call of an exported function with numbers (i32 / f32 / f64 arguments; a pointer is its address in the module's memory).
    virtual double call(const char* fn, const double* args, int n) = 0;
    template <class... A> double fn(const char* name, A... a) {   // fn("NeAACDecOpen"), fn("decode", state, in, n, out, max)
        if constexpr (sizeof...(A) == 0) return call(name, nullptr, 0);
        else { const double v[] = {double(a)...}; return call(name, v, (int)sizeof...(A)); }
    }
    virtual uint32_t alloc(size_t n) = 0;    // the module's malloc (0: none)
    virtual void release(uint32_t p) = 0;    // its free
    virtual void write(uint32_t dst, const void* src, size_t n) = 0;   // OnAir's memory into the module's
    virtual void read(uint32_t src, void* dst, size_t n) = 0;          // and back (past the end of its memory: zeros)
    std::string str(uint32_t p, size_t max = 1024) {                   // a C string in the module's memory
        std::string out;
        while (p && out.size() < max) {
            char b[64] = {0};
            read(p, b, sizeof b);
            for (char c : b) { if (!c) return out; out += c; }
            p += sizeof b;
        }
        return out;
    }
    template <class T> T get(uint32_t p) { T v{}; read(p, &v, sizeof v); return v; }
};

}  // namespace dect2::codec::wasm
