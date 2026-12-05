// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The browser build (Emscripten). The file chooser, downloads and the new tab are the browser's own, so the dialogs here do not block: see
// platform.h. Everything else the desktop files give the app is here too, in the browser's terms: settings and the data folder live in the
// browser store (/onair, IndexedDB: app/web/store_web.h) and survive a reload, there is no network stack of its own (no curl), no system
// fonts and no location service.
#ifdef __EMSCRIPTEN__
#include "platform.h"
#include "dect2/common/png.h"
#include "prefs_text.h"
#include "../web/store_web.h"
#include <emscripten.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

// The app's drop path (main.cpp: GLFW's drop callback). Declared in app/app.h.
bool vgQueueDrop(int n, const char** paths);
void wbQueueDrop(const char* path);

// The browser's file chooser. The chosen file is copied into MEMFS at /input/<name>, whatever its size: with pthreads the legacy JS filesystem
// lives on the main thread, and WORKERFS cannot be used from there. Then the app is told the path through onair_web_file_ready.
// TODO(web): read very large recordings in chunks (a copy of several GB does not fit the browser's memory); until then a huge pick may fail.
EM_JS(void, onair_web_choose_file, (), {
    const input = document.createElement('input');
    input.type = 'file';
    input.style.display = 'none';
    input.onchange = async () => {
        const f = input.files && input.files[0];
        input.remove();
        if (!f) return;
        try {
            if (!FS.analyzePath('/input').exists) FS.mkdir('/input');
            for (const n of FS.readdir('/input')) if (n !== '.' && n !== '..') FS.unlink('/input/' + n);
            const path = '/input/' + f.name;
            FS.writeFile(path, new Uint8Array(await f.arrayBuffer()));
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

// The desktop's settings file (FilePrefs in platform_posix.cpp, which is compiled out here), in the browser store: the same keys, the same
// text format (settingsFormat line, escaped values, channel lines), written to <config>/settings.conf and saved to IndexedDB after each write.
std::string configDir() { return webstore::kConfigDir; }

void makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++)
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);   // "already there" is fine
}

// The folder ensured on each use (MEMFS / the store mount); the path is returned for the caller's use.
std::string ensureDir(const std::string& path) {
    makeDirs(path);
    return path;
}

// Clean for a channel line, as on the desktop: no line break and no '|' in the name or the mode.
std::string clean(const std::string& s) { std::string r = s; for (char& c : r) if (c == '\n' || c == '\r' || c == '|') c = ' '; return r; }

bool startsWith(const std::string& s, const char* prefix) { return s.compare(0, strlen(prefix), prefix) == 0; }

struct FilePrefs : Prefs {
    std::map<std::string, std::string> kv;
    std::vector<Channel> channels;
    std::string path;
    bool dirty = false;
    FilePrefs() {
        ensureDir(configDir());
        path = configDir() + "/settings.conf";
        std::ifstream f(path);
        std::string line;
        int format = 0;
        while (std::getline(f, line)) {
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
            if (key == prefstext::kFormatKey) {
                format = atoi(val.c_str());
            } else if (key == "channel") {
                std::vector<std::string> p;
                std::stringstream ss(val);
                std::string t;
                while (std::getline(ss, t, '|')) p.push_back(t);
                if (p.size() >= 7) {
                    Channel c;
                    c.freqMhz = atof(p[0].c_str()); c.bwMhz = atof(p[1].c_str()); c.name = p[2]; c.mode = p[3];
                    c.snrDb = (float)atof(p[4].c_str()); c.nServices = atoi(p[5].c_str()); c.favourite = p[6] == "1";
                    if (c.freqMhz > 0) channels.push_back(c);
                }
            } else kv[key] = val;
        }
        for (auto& e : kv) e.second = prefstext::fromFile(e.second, format);
    }
    bool has(const char* key) override { return kv.count(key) != 0; }
    double getD(const char* key, double def) override { auto i = kv.find(key); return i == kv.end() ? def : atof(i->second.c_str()); }
    long getI(const char* key, long def) override { auto i = kv.find(key); return i == kv.end() ? def : atol(i->second.c_str()); }
    bool getB(const char* key, bool def) override { auto i = kv.find(key); return i == kv.end() ? def : i->second == "1"; }
    std::string getS(const char* key, const std::string& def) override { auto i = kv.find(key); return i == kv.end() ? def : i->second; }
    void put(const char* key, const std::string& v) { auto& s = kv[key]; if (s != v) { s = v; dirty = true; } }
    void setD(const char* key, double v) override { char b[64]; snprintf(b, sizeof b, "%.9g", v); put(key, b); }
    void setI(const char* key, long v) override { put(key, std::to_string(v)); }
    void setB(const char* key, bool v) override { put(key, v ? "1" : "0"); }
    void setS(const char* key, const std::string& v) override { put(key, v); }   // kept whole: the file escapes the line breaks
    std::vector<Channel> getChannels() override { return channels; }
    void setChannels(const std::vector<Channel>& c) override { channels = c; dirty = true; }
    // The whole file as the desktop writes it.
    bool writeTo(const std::string& file) {
        std::ofstream f(file, std::ios::trunc);
        if (!f) return false;
        f << prefstext::kFormatKey << "=" << prefstext::kFormat << "\n";
        for (auto& e : kv) f << e.first << "=" << prefstext::escape(e.second) << "\n";
        for (auto& c : channels) f << "channel=" << c.freqMhz << "|" << c.bwMhz << "|" << clean(c.name) << "|" << clean(c.mode) << "|" << c.snrDb << "|" << c.nServices << "|" << (c.favourite ? 1 : 0) << "\n";
        f.flush();
        return static_cast<bool>(f);
    }
    void flush() override {
        if (!dirty) return;
        ensureDir(configDir());
        const std::string tmp = path + ".tmp";
        // written beside the file and renamed over it, so a reload never sees half a file; if the rename is refused, in place
        if ((writeTo(tmp) && rename(tmp.c_str(), path.c_str()) == 0) || writeTo(path)) {
            dirty = false;
            webStoreFlush();   // saved to IndexedDB (debounced)
            return;
        }
        fprintf(stderr, "settings: cannot write %s (the changes are kept in memory and tried again)\n", path.c_str());
    }
    std::vector<dect2::backup::PrefItem> dumpAll() override {
        std::vector<dect2::backup::PrefItem> o;
        for (auto& e : kv) o.push_back({e.first, 'S', e.second});   // stored as text: getD/getI/getB read it back the same
        return o;
    }
    std::string setAside() override {
        const std::string old = configDir() + "/settings-crashed.conf";
        const bool kept = rename(path.c_str(), old.c_str()) == 0;
        kv.clear(); channels.clear(); dirty = false;
        webStoreFlush();   // the moved file and the empty settings are saved
        return kept ? old : "";
    }
};

}  // namespace

// ---- file dialogs: asynchronous in the browser (see platform.h) ----

std::string openFileDialog() {
    onair_web_choose_file();
    return {};
}

std::string saveFileDialog(const char* defaultName) {
    std::string name = defaultName && *defaultName ? defaultName : "export.bin";
    for (char& c : name) if (c == '/' || c == '\\') c = '_';   // a file name, never a path
    ensureDir("/export");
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

Prefs& basePrefs() { static FilePrefs p; return p; }

void showFatalError(const char* title, const char* text) {
    const std::string msg = std::string(title) + ": " + text;
    fprintf(stderr, "%s\n", msg.c_str());
    onair_web_alert(msg.c_str());
}

std::string cacheDir() { return ensureDir("/onair-cache"); }
std::string dataDir() { return ensureDir(webstore::kDataDir); }
std::string defaultDataDir() { return ensureDir(webstore::kDataDir); }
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
int locateState(double&, double&, double&, std::string& msg) { msg = "the browser build has no location service in OnAir SDR yet: enter the position by hand"; return 3; }

// The browser has no system fonts the app can read: the interface uses its built-in font.
std::vector<std::string> uiFontCandidates() { return {}; }
std::vector<std::string> cjkFontCandidates(const std::string&) { return {}; }
std::vector<std::string> monoFontCandidates() { return {}; }

std::string uiLanguage() { return "en"; }
bool debuggerAttached() { return false; }

}  // namespace plat

#endif  // __EMSCRIPTEN__
