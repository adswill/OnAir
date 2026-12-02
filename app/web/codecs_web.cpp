// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Browser build: Settings > Codecs imports the user's codec files. A page has no folder to put files in, so the files the user picks
// (.wasm modules, or a .zip of them) are copied into the codecs folder of the browser store (/onair/codecs, IndexedDB): they stay
// there across reloads, one import per browser. OnAir never downloads or ships a codec: the user builds or obtains it (docs/CODECS.md).
#include "codecs_web.h"

#ifdef __EMSCRIPTEN__

#include "store_web.h"
#include "../codec/speech_codec_ui.h"
#include "../ui/ui_common.h"
#include "imgui.h"
#include "dect2/codec/speech_codec.h"

#include <emscripten.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

constexpr const char* kDir = "/onair/codecs";
std::mutex gMu;
std::string gNote;            // the result of the last import, shown under the button
std::atomic<bool> gRescan{false};

}  // namespace

// The browser's chooser (several files, .wasm or .zip). A .zip is opened here: its .wasm files are taken, the rest is left out
// (DecompressionStream inflates). Each file is written into the store, then onair_web_codecs_done says how many.
EM_JS(void, onair_web_pick_codecs, (const char* dir), {
    const folder = UTF8ToString(dir);
    const input = document.createElement('input');
    input.type = 'file';
    input.multiple = true;
    input.accept = '.wasm,.zip';
    input.style.display = 'none';
    const unzip = async (buf) => {
        const d = new DataView(buf), u8 = new Uint8Array(buf), out = [];
        let e = buf.byteLength - 22;
        while (e >= 0 && d.getUint32(e, true) !== 0x06054b50) e--;
        if (e < 0) throw new Error('not a zip file');
        let p = d.getUint32(e + 16, true);
        const count = d.getUint16(e + 10, true);
        for (let i = 0; i < count; i++) {
            if (d.getUint32(p, true) !== 0x02014b50) break;
            const method = d.getUint16(p + 10, true), csize = d.getUint32(p + 20, true);
            const nlen = d.getUint16(p + 28, true), xlen = d.getUint16(p + 30, true), clen = d.getUint16(p + 32, true);
            const off = d.getUint32(p + 42, true);
            const name = new TextDecoder().decode(u8.subarray(p + 46, p + 46 + nlen));
            p += 46 + nlen + xlen + clen;
            const base = name.split('/').pop();
            if (!base.toLowerCase().endsWith('.wasm')) continue;
            const lh = off + 30 + d.getUint16(off + 26, true) + d.getUint16(off + 28, true);
            const raw = u8.slice(lh, lh + csize);
            let data;
            if (method === 0) data = raw;
            else if (method === 8) data = new Uint8Array(await new Response(new Blob([raw]).stream().pipeThrough(new DecompressionStream('deflate-raw'))).arrayBuffer());
            else continue;
            out.push([base, data]);
        }
        return out;
    };
    input.onchange = async () => {
        const files = Array.from(input.files || []);
        input.remove();
        let n = 0, err = '';
        try { FS.mkdir(folder); } catch (e) {}
        for (const f of files) {
            try {
                const buf = await f.arrayBuffer();
                const items = f.name.toLowerCase().endsWith('.zip') ? await unzip(buf) : [[f.name, new Uint8Array(buf)]];
                if (!items.length && !err) err = f.name + ' has no .wasm codec in it';
                for (const [name, data] of items) {
                    if (!/^[A-Za-z0-9._-]+\.wasm$/.test(name)) { if (!err) err = name + ': not a codec file name'; continue; }
                    if (!(data[0] === 0 && data[1] === 0x61 && data[2] === 0x73 && data[3] === 0x6d)) {
                        if (!err) err = name + ' is not a WebAssembly file: the browser needs the web build of the codec (tools/codec-builder)';
                        continue;
                    }
                    FS.writeFile(folder + '/' + name, data);
                    n++;
                }
            } catch (e) {
                if (!err) err = f.name + ': ' + (e && e.message ? e.message : e);
            }
        }
        if (files.length) Module.ccall('onair_web_codecs_done', null, ['number', 'string'], [n, err]);
    };
    document.body.appendChild(input);
    input.click();
});

extern "C" EMSCRIPTEN_KEEPALIVE void onair_web_codecs_done(int n, const char* err) {
    std::string note = n > 0 ? std::to_string(n) + (n == 1 ? " codec file imported" : " codec files imported") : std::string("nothing imported");
    if (err && *err) note += std::string(" (") + err + ")";
    { std::lock_guard<std::mutex> lk(gMu); gNote = note; }
    gRescan = true;
    webStoreFlushNow();   // into IndexedDB now: a reload right after the import keeps it
}

// A check from the browser console: loads the plug-in onair-codec-<id>.wasm from the codecs folder as a voice mode would and decodes one
// 16-byte frame of zeros. Answers the number of samples, or -1 and the reason in the console. Module.ccall('onair_codec_selftest', ...)
extern "C" EMSCRIPTEN_KEEPALIVE int onair_codec_selftest(const char* id) {
    std::unique_ptr<dect2::codec::SpeechCodec> c;
    const auto r = dect2::codec::loadSpeechCodec(id, kDir, true, c);
    if (!c) { emscripten_log(EM_LOG_CONSOLE, "codec selftest: %s", r.message.c_str()); return -1; }
    const auto pcm = c->decode(std::vector<uint8_t>(16, 0));
    emscripten_log(EM_LOG_CONSOLE, "codec selftest: %s, %d Hz, %d samples, first %d %d %d", r.message.c_str(), c->sampleRate(), (int)pcm.size(),
                   pcm.size() > 2 ? pcm[0] : 0, pcm.size() > 2 ? pcm[1] : 0, pcm.size() > 2 ? pcm[2] : 0);
    return (int)pcm.size();
}

// For checks from the browser console: writes bytes as a file in the codecs folder, as the import does.
// Module.ccall('onair_web_put_codec', 'number', ['string', 'array', 'number'], [name, bytes, bytes.length])
extern "C" EMSCRIPTEN_KEEPALIVE int onair_web_put_codec(const char* name, const uint8_t* data, int n) {
    mkdir(kDir, 0755);
    const std::string path = std::string(kDir) + "/" + std::filesystem::path(name).filename().string();
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return 0;
    const size_t w = fwrite(data, 1, (size_t)n, f);
    fclose(f);
    gRescan = true;
    webStoreFlushNow();   // as the import: kept across reloads
    return (int)w;
}

namespace webcodecs {

std::vector<std::string> installed() {
    std::vector<std::string> v;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(kDir, ec))
        if (e.path().extension() == ".wasm") v.push_back(e.path().filename().string());
    std::sort(v.begin(), v.end());
    return v;
}

bool importButtons() {
    if (gRescan.exchange(false)) appcodec::speechCodecRescanAll();
    bool changed = false;
    if (ImGui::Button(tr("Import codec files (.wasm or .zip)..."))) onair_web_pick_codecs(kDir);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tr("The browser keeps the files you pick (in its own storage, for this site): import them once. It needs the WebAssembly (.wasm) build of each codec, not the .so, .dylib or .dll of the desktop app."));
    std::string note;
    { std::lock_guard<std::mutex> lk(gMu); note = gNote; }
    if (!note.empty()) ImGui::TextDisabled("%s", note.c_str());
    const auto files = installed();
    if (files.empty()) {
        ImGui::TextDisabled("%s", tr("No codec imported in this browser yet."));
    } else {
        ImGui::TextDisabled("%s", tr("Imported in this browser:"));
        for (const auto& f : files) {
            ImGui::BulletText("%s", f.c_str());
            ImGui::SameLine();
            ImGui::PushID(f.c_str());
            if (ImGui::SmallButton(tr("Remove"))) {
                std::error_code ec;
                std::filesystem::remove(std::filesystem::path(kDir) / f, ec);
                webStoreFlushNow();
                appcodec::speechCodecRescanAll();
                changed = true;
            }
            ImGui::PopID();
        }
    }
    return changed;
}

}  // namespace webcodecs

#endif  // __EMSCRIPTEN__
