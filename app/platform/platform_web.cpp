// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The browser build (Emscripten). The file chooser, downloads and the new tab are the browser's own, so the dialogs here do not block: see
// platform.h. Everything else the desktop files give the app is here too, in the browser's terms: settings and folders live in memory for
// the page's lifetime, there is no network stack of its own (no curl), no system fonts and no location service.
#ifdef __EMSCRIPTEN__
#include "platform.h"
#include "dect2/common/png.h"
#include <emscripten.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

// The app's drop path (main.cpp: GLFW's drop callback). Declared in app/app.h.
bool vgQueueDrop(int n, const char** paths);
void wbQueueDrop(const char* path);

// The browser's file chooser. The chosen file goes to /input: an in-memory copy up to 512 MB, a WORKERFS mount of the File above that (WORKERFS
// reads work only on worker threads). Then the app is told the path through onair_web_file_ready.
EM_JS(void, onair_web_choose_file, (), {
    const input = document.createElement('input');
    input.type = 'file';
    input.style.display = 'none';
    input.onchange = async () => {
        const f = input.files && input.files[0];
        input.remove();
        if (!f) return;
        try {
            try { FS.unmount('/input'); } catch (e) { /* not a mount: nothing to undo */ }
            if (!FS.analyzePath('/input').exists) FS.mkdir('/input');
            for (const n of FS.readdir('/input')) if (n !== '.' && n !== '..') FS.unlink('/input/' + n);
            const path = '/input/' + f.name;
            if (f.size <= 512 * 1024 * 1024) FS.writeFile(path, new Uint8Array(await f.arrayBuffer()));
            else FS.mount(WORKERFS, { files: [f] }, '/input');
            Module.ccall('onair_web_file_ready', null, ['string'], [path]);
        } catch (e) {
            console.error('OnAir: the chosen file could not be made available', e);
        }
    };
    document.body.appendChild(input);
    input.click();
});

// A file the browser has picked and mounted: the same path a dropped file takes.
extern "C" EMSCRIPTEN_KEEPALIVE void onair_web_file_ready(const char* path) {
    const char* one[1] = {path};
    if (!vgQueueDrop(1, one)) wbQueueDrop(path);
}

// A MEMFS file saved as a download. The Blob takes a copy, so the MEMFS file is removed afterwards.
EM_JS(void, onair_web_download, (const char* path), {
    const p = UTF8ToString(path);
    const bytes = FS.readFile(p);
    const url = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
    const a = document.createElement('a');
    a.href = url;
    a.download = p.split('/').pop();
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 60000);
    FS.unlink(p);
});

EM_JS(int, onair_web_open_window, (const char* url), {
    const w = window.open(UTF8ToString(url), '_blank');
    if (!w) return 0;
    try { w.opener = null; } catch (e) { /* cross-origin: the tab keeps its opener */ }
    return 1;
});

EM_JS(void, onair_web_alert, (const char* text), {
    alert(UTF8ToString(text));
});

namespace plat {

namespace {

// Settings for the page's lifetime (no storage between visits yet): the same keys and text values the desktop settings file keeps.
struct MemoryPrefs : Prefs {
    std::map<std::string, std::string> kv;
    std::vector<Channel> channels;
    bool has(const char* key) override { return kv.count(key) != 0; }
    double getD(const char* key, double def) override { auto i = kv.find(key); return i == kv.end() ? def : atof(i->second.c_str()); }
    long getI(const char* key, long def) override { auto i = kv.find(key); return i == kv.end() ? def : atol(i->second.c_str()); }
    bool getB(const char* key, bool def) override { auto i = kv.find(key); return i == kv.end() ? def : i->second == "1"; }
    std::string getS(const char* key, const std::string& def) override { auto i = kv.find(key); return i == kv.end() ? def : i->second; }
    void setD(const char* key, double v) override { char b[64]; snprintf(b, sizeof b, "%.9g", v); kv[key] = b; }
    void setI(const char* key, long v) override { kv[key] = std::to_string(v); }
    void setB(const char* key, bool v) override { kv[key] = v ? "1" : "0"; }
    void setS(const char* key, const std::string& v) override { kv[key] = v; }
    std::vector<Channel> getChannels() override { return channels; }
    void setChannels(const std::vector<Channel>& c) override { channels = c; }
    std::string setAside() override { kv.clear(); channels.clear(); return ""; }   // nothing is kept on disk, so nothing is set aside
    std::vector<dect2::backup::PrefItem> dumpAll() override {
        std::vector<dect2::backup::PrefItem> o;
        for (auto& e : kv) o.push_back({e.first, 'S', e.second});
        return o;
    }
};

std::string memoryDir(const char* path) {
    mkdir(path, 0777);   // MEMFS; "already there" is fine
    return path;
}

bool startsWith(const std::string& s, const char* prefix) { return s.compare(0, strlen(prefix), prefix) == 0; }

}  // namespace

// ---- file dialogs: asynchronous in the browser (see platform.h) ----

std::string openFileDialog() {
    onair_web_choose_file();
    return {};
}

std::string saveFileDialog(const char* defaultName) {
    std::string name = defaultName && *defaultName ? defaultName : "export.bin";
    for (char& c : name) if (c == '/' || c == '\\') c = '_';   // a file name, never a path
    memoryDir("/export");
    return "/export/" + name;
}

std::string openFolderDialog() { return {}; }

void offerDownload(const std::string& memfsPath) {
    if (startsWith(memfsPath, "/export/")) onair_web_download(memfsPath.c_str());
}

bool openUrlInBrowser(const std::string& url) {
    if (!startsWith(url, "https://") && !startsWith(url, "http://")) return false;
    return onair_web_open_window(url.c_str()) != 0;
}

bool revealInFolder(const std::string&) { return false; }
bool openFolder(const std::string&) { return false; }

// ---- settings, folders, network, pictures, fonts, language, errors ----

Prefs& basePrefs() { static MemoryPrefs p; return p; }

void showFatalError(const char* title, const char* text) {
    const std::string msg = std::string(title) + ": " + text;
    fprintf(stderr, "%s\n", msg.c_str());
    onair_web_alert(msg.c_str());
}

std::string cacheDir() { return memoryDir("/onair-cache"); }
std::string dataDir() { return memoryDir("/onair-data"); }
std::string defaultDataDir() { return memoryDir("/onair-data"); }
bool setDataDir(const std::string&) { return false; }

// No network stack in the browser build yet: every request reports that it could not reach the server.
static HttpResult noNetwork() { HttpResult r; r.net = 2; r.detail = "the browser build has no network access"; return r; }
bool fetchUrl(const std::string&, const std::string&, const std::string&) { return false; }
bool postRequest(const std::string&, const std::string&, const std::string&, const std::vector<std::string>&, const std::string&) { return false; }
bool postJson(const std::string&, const std::string&, const std::string&) { return false; }
bool postJsonReply(const std::string&, const std::string&, const std::string&, std::string&) { return false; }
HttpResult httpRequest(const std::string&, const std::string&, const std::string&, const std::string&, int) { return noNetwork(); }
HttpResult httpCall(const std::string&, const std::string&, const std::string&, const std::string&, const std::vector<std::string>&, const std::string&, int, size_t) {
    return noNetwork();
}

// PNG only, as on the desktop; the decoder is OnAir's own (core).
bool decodeImage(const std::string& path, int& w, int& h, std::vector<uint32_t>& rgba) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<uint8_t> px;
    if (!dect2::decodePng(data.data(), data.size(), w, h, px) || w > 4096 || h > 4096) return false;
    rgba.resize((size_t)w * h);
    memcpy(rgba.data(), px.data(), px.size());
    return true;
}

void locateStart() {}
int locateState(double&, double&, double&, std::string& msg) { msg = "the browser build has no location service in OnAir yet: enter the position by hand"; return 3; }

// The browser has no system fonts the app can read: the interface uses its built-in font.
std::vector<std::string> uiFontCandidates() { return {}; }
std::vector<std::string> cjkFontCandidates(const std::string&) { return {}; }
std::vector<std::string> monoFontCandidates() { return {}; }

std::string uiLanguage() { return "en"; }
bool debuggerAttached() { return false; }

}  // namespace plat

#endif  // __EMSCRIPTEN__
