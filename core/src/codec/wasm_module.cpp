// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Codec modules in the browser (see wasm_module.h). Desktop builds compile only the refusal at the end.
#include "dect2/codec/wasm_module.h"

#ifdef __EMSCRIPTEN__

#include <emscripten.h>
#include <emscripten/proxying.h>
#include <pthread.h>

#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>
#include <vector>

// The JavaScript half runs on the module's own worker: the instance lives in that worker's global object, keyed by the module's id.
EM_JS(int, onair_wm_load, (int id, const uint8_t* bytes, int len, char* errOut, int errMax), {
    const fail = (t) => { stringToUTF8(String(t).slice(0, 400), errOut, errMax); return 0; };
    try {
        const reg = globalThis.__onairWasm || (globalThis.__onairWasm = {});
        const code = HEAPU8.slice(bytes, bytes + len);   // a copy outside the shared memory: what WebAssembly.Module takes
        const mod = new WebAssembly.Module(code);
        const imports = {};
        for (const im of WebAssembly.Module.imports(mod)) {
            if (im.kind !== 'function') return fail('the module imports a ' + im.kind + ' (' + im.module + '.' + im.name + '): build it with -sSTANDALONE_WASM');
            const ns = imports[im.module] || (imports[im.module] = {});
            // a standalone module asks only for the C library's system calls (WASI): a codec needs none of them for decoding
            if (im.name === 'proc_exit') ns[im.name] = (c) => { throw new Error('the codec called exit(' + c + ')'); };
            else if (im.name === 'fd_write') ns[im.name] = (fd, iov, n, out) => { try { new DataView(reg[id].mem.buffer).setUint32(out, 0, true); } catch (e) {} return 0; };
            else ns[im.name] = () => 0;
        }
        const inst = new WebAssembly.Instance(mod, imports);
        const ex = inst.exports;
        if (!(ex.memory instanceof WebAssembly.Memory)) return fail('the module has no memory of its own: build it with -sSTANDALONE_WASM');
        reg[id] = { ex: ex, mem: ex.memory, broken: '' };
        if (typeof ex._initialize === 'function') ex._initialize();   // constructors of a module without main()
        return 1;
    } catch (e) {
        return fail(e && e.message ? e.message : e);
    }
});

EM_JS(int, onair_wm_has, (int id, const char* name), {
    const m = (globalThis.__onairWasm || {})[id];
    return m && typeof m.ex[UTF8ToString(name)] === 'function' ? 1 : 0;
});

// A call with numbers; a trap or an exception breaks the module (the reason is kept) and the answer is 0.
EM_JS(double, onair_wm_call, (int id, const char* name, const double* args, int n, char* errOut, int errMax), {
    const m = (globalThis.__onairWasm || {})[id];
    if (!m) { stringToUTF8('the codec module is not loaded', errOut, errMax); return 0; }
    const f = m.ex[UTF8ToString(name)];
    if (typeof f !== 'function') { stringToUTF8('the codec has no function ' + UTF8ToString(name), errOut, errMax); return 0; }
    const a = [];
    for (let i = 0; i < n; i++) a.push(HEAPF64[(args >> 3) + i]);
    try {
        const r = f.apply(null, a);
        return typeof r === 'number' ? r : typeof r === 'bigint' ? Number(r) : 0;
    } catch (e) {
        stringToUTF8('the codec stopped with an error: ' + String(e && e.message ? e.message : e).slice(0, 300), errOut, errMax);
        return 0;
    }
});

// Copies between the two memories, clipped to the end of the module's memory (a wrong pointer from a codec copies less, never throws).
// The answer is the number of bytes copied.
EM_JS(int, onair_wm_write, (int id, uint32_t dst, const void* src, int n), {
    const m = globalThis.__onairWasm[id];
    const d = dst >>> 0, k = Math.max(0, Math.min(n, m.mem.buffer.byteLength - d));
    if (k > 0) new Uint8Array(m.mem.buffer, d, k).set(HEAPU8.subarray(src, src + k));
    return k;
});

EM_JS(int, onair_wm_read, (int id, uint32_t src, void* dst, int n), {
    const m = globalThis.__onairWasm[id];
    const s = src >>> 0, k = Math.max(0, Math.min(n, m.mem.buffer.byteLength - s));
    if (k > 0) HEAPU8.set(new Uint8Array(m.mem.buffer, s, k), dst);
    return k;
});

namespace dect2::codec::wasm {

namespace {

emscripten::ProxyingQueue& queue() { static auto* q = new emscripten::ProxyingQueue(); return *q; }

void* idleThread(void*) {
    emscripten_exit_with_live_runtime();   // back to the worker's event loop: it now runs the calls passed to it
    return nullptr;
}

class WebModule final : public Module {
public:
    explicit WebModule(int id) : id_(id) {}
    bool start(std::string& err) {
        if (pthread_create(&tid_, nullptr, idleThread, nullptr) != 0) { err = "no thread could be started for the codec"; return false; }
        return true;
    }
    bool run(const std::function<void(Module&)>& f) override {
        if (broken_) return false;
        std::lock_guard<std::mutex> lk(callMu_);   // one caller at a time: the module's buffers are reused between calls
        const bool sent = queue().proxySync(tid_, [&] { f(*this); });
        if (!sent) fail("the codec thread did not answer");
        return !broken_;
    }
    bool broken() const override { return broken_; }
    std::string error() const override { std::lock_guard<std::mutex> lk(errMu_); return err_; }
    bool has(const char* fn) override { return onair_wm_has(id_, fn) != 0; }
    double call(const char* fn, const double* args, int n) override {
        if (broken_) return 0;
        char e[512] = {0};
        const double r = onair_wm_call(id_, fn, args, n, e, sizeof e);
        if (e[0]) fail(e);
        return r;
    }
    uint32_t alloc(size_t n) override { return has("malloc") ? (uint32_t)fn("malloc", (double)n) : 0; }
    void release(uint32_t p) override { if (p && has("free")) fn("free", (double)p); }
    void write(uint32_t dst, const void* src, size_t n) override { if (!broken_ && dst && n) onair_wm_write(id_, dst, src, (int)n); }
    void read(uint32_t src, void* dst, size_t n) override { if (!broken_ && src && n) onair_wm_read(id_, src, dst, (int)n); }

    bool loadOnThread(const std::vector<uint8_t>& bytes, std::string& err) {
        char e[512] = {0};
        int ok = 0;
        if (!queue().proxySync(tid_, [&] { ok = onair_wm_load(id_, bytes.data(), (int)bytes.size(), e, sizeof e); })) { err = "the codec thread did not start"; return false; }
        if (!ok) { err = e[0] ? e : "the module would not start"; return false; }
        return true;
    }

private:
    void fail(const std::string& why) {
        { std::lock_guard<std::mutex> lk(errMu_); if (err_.empty()) err_ = why; }
        broken_ = true;
    }
    int id_;
    pthread_t tid_{};
    std::atomic<bool> broken_{false};
    mutable std::mutex errMu_;
    std::mutex callMu_;
    std::string err_;
};

}  // namespace

bool available() { return true; }

std::shared_ptr<Module> load(const std::string& path, std::string& err) {
    std::vector<uint8_t> bytes;
    {
        std::ifstream f(path, std::ios::binary);
        if (!f) { err = "the file could not be opened"; return nullptr; }
        bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    if (bytes.size() < 8 || bytes[0] != 0 || bytes[1] != 'a' || bytes[2] != 's' || bytes[3] != 'm') {
        err = "this is not a WebAssembly file (.wasm): the browser cannot load a .so, .dylib or .dll";
        return nullptr;
    }
    static std::atomic<int> next{1};
    auto m = std::make_shared<WebModule>(next++);
    if (!m->start(err)) return nullptr;
    if (!m->loadOnThread(bytes, err)) return nullptr;   // (its thread stays idle: a few kB)
    return m;
}

}  // namespace dect2::codec::wasm

#else

namespace dect2::codec::wasm {
bool available() { return false; }
std::shared_ptr<Module> load(const std::string&, std::string& err) { err = "WebAssembly codec modules are used only in the browser"; return nullptr; }
}  // namespace dect2::codec::wasm

#endif
