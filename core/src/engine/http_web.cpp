// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The web build's transport for the curl helpers (updater.cpp: runCurl, so curlDownloadFile, curlRun and the updater's fetch all come
// here), and for the callers that make requests without the curl argument list (http_web.h: webHttp). Each request is one synchronous
// emscripten_fetch. Web build only.
// A synchronous fetch blocks its thread, so it is for worker threads only: the page's main thread is refused (code -3). While the
// request is in flight the browser gives no progress and no abort, so tick() and cancel are used before and after it, not during.

#if defined(__EMSCRIPTEN__)
#include "http_web.h"
#include <emscripten/fetch.h>
#include <emscripten/threading.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

namespace dect2 {
namespace {

// The same codes as the curl program (updater.cpp curlDownloadError), -1 cancelled; -3 and -4 are the web build's own.
constexpr int kCancelled = -1, kCouldNotReach = 6, kHttpError = 22, kWriteError = 23, kTimedOut = 28, kTooLarge = 63;
constexpr int kMainThread = -3, kUnsupported = -4;

// The part of the curl options the helpers use. Anything else is refused (kUnsupported), never silently ignored.
struct Request {
    std::string url, method, body, outFile, writeFormat;
    std::vector<std::string> headers;   // "Name: value"
    uint64_t maxBytes = 0;
    long maxSeconds = 0;
    bool hasBody = false, failOnHttpError = false, includeHeaders = false;
};

// What fetchOnce() got back. headers only with includeHeaders.
struct Reply {
    int status = 0;
    std::string body, headers;
};

bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// curl -H @file: one "Name: value" per line.
bool addHeaderFile(const std::string& path, std::vector<std::string>& headers) {
    std::string text;
    if (!readFile(path, text)) return false;
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(p, e - p);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) headers.push_back(line);
        p = e + 1;
    }
    return true;
}

bool parseArgs(const std::vector<std::string>& args, Request& r) {
    for (size_t i = 0; i < args.size(); i++) {
        const std::string& a = args[i];
        if (a.compare(0, 2, "--") == 0) {   // long options: every one used here takes a value
            if (i + 1 >= args.size()) return false;
            const std::string& v = args[++i];
            if (a == "--max-time") r.maxSeconds = std::atol(v.c_str());
            else if (a == "--max-filesize") r.maxBytes = std::strtoull(v.c_str(), nullptr, 10);
            else if (a == "--data-binary") {
                r.hasBody = true;
                if (v.size() > 1 && v[0] == '@') { if (!readFile(v.substr(1), r.body)) return false; }
                else r.body = v;
            }
            else if (a != "--connect-timeout" && a != "--max-redirs" && a != "--speed-limit" && a != "--speed-time" && a != "--retry" && a != "--proto" && a != "--proto-redir")
                return false;   // the browser decides these (https only, redirects, retries)
            continue;
        }
        if (a.size() >= 2 && a[0] == '-') {   // short options, maybe clustered ("-fsSL")
            for (size_t k = 1; k < a.size(); k++) {
                const char c = a[k];
                if (c == 'o' || c == 'H' || c == 'X' || c == 'w') {   // these take the next argument
                    if (k + 1 != a.size() || i + 1 >= args.size()) return false;
                    const std::string& v = args[++i];
                    if (c == 'o') r.outFile = v;
                    else if (c == 'w') r.writeFormat = v;
                    else if (c == 'X') r.method = v;
                    else if (v.size() > 1 && v[0] == '@') { if (!addHeaderFile(v.substr(1), r.headers)) return false; }
                    else r.headers.push_back(v);
                    break;
                }
                if (c == 'f') r.failOnHttpError = true;
                else if (c == 'i') r.includeHeaders = true;
                else if (c != 's' && c != 'S' && c != 'L') return false;
            }
            continue;
        }
        if (a.compare(0, 8, "https://") != 0) return false;   // https only, as every helper caller asks
        r.url = a;
    }
    return !r.url.empty();
}

// "%{http_code}" in a -w format.
std::string formatWrite(const std::string& fmt, int status) {
    const std::string key = "%{http_code}", code = std::to_string(status);
    std::string s = fmt;
    for (size_t p = s.find(key); p != std::string::npos; p = s.find(key)) s.replace(p, key.size(), code);
    return s;
}

// The one synchronous browser request both entry points use. rc as the curl program; cancel wins over every other result.
int fetchOnce(const Request& r, Reply& rep, const std::atomic<bool>& cancel) {
    if (emscripten_is_main_browser_thread()) return kMainThread;   // a synchronous request would freeze the page
    if (cancel.load()) return kCancelled;
    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
    if (r.method.empty() || r.method.size() >= sizeof attr.requestMethod) return kUnsupported;
    std::strcpy(attr.requestMethod, r.method.c_str());
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY | EMSCRIPTEN_FETCH_SYNCHRONOUS;
    attr.timeoutMSecs = r.maxSeconds > 0 ? (unsigned long)(r.maxSeconds * 1000) : 0;

    std::vector<std::string> pairs;   // name, value, name, value ...
    for (const std::string& h : r.headers) {
        const size_t c = h.find(':');
        if (c == std::string::npos) return kUnsupported;
        const std::string name = h.substr(0, c);
        if (name == "User-Agent") continue;   // the browser sends its own, and may refuse to let a page change it
        size_t v = c + 1;
        while (v < h.size() && h[v] == ' ') v++;
        pairs.push_back(name);
        pairs.push_back(h.substr(v));
    }
    std::vector<const char*> headerPtrs;
    for (const std::string& s : pairs) headerPtrs.push_back(s.c_str());
    headerPtrs.push_back(nullptr);
    attr.requestHeaders = headerPtrs.data();
    attr.requestData = r.hasBody ? r.body.data() : nullptr;
    attr.requestDataSize = r.hasBody ? r.body.size() : 0;

    const auto t0 = std::chrono::steady_clock::now();
    emscripten_fetch_t* f = emscripten_fetch(&attr, r.url.c_str());
    if (!f) return kCouldNotReach;
    rep.status = (int)f->status;
    const long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();

    int rc = 0;
    if (cancel.load()) rc = kCancelled;
    else if (rep.status == 0) rc = (r.maxSeconds > 0 && ms >= r.maxSeconds * 1000) ? kTimedOut : kCouldNotReach;   // CORS refusals land here too
    else if (r.failOnHttpError && rep.status >= 400) rc = kHttpError;
    else if (r.maxBytes && f->numBytes > r.maxBytes) rc = kTooLarge;
    if (rc == 0) {
        rep.body.assign(f->data, (size_t)f->numBytes);
        if (r.includeHeaders) {
            const size_t n = emscripten_fetch_get_response_headers_length(f);
            rep.headers.assign(n + 1, '\0');
            emscripten_fetch_get_response_headers(f, &rep.headers[0], n + 1);
            rep.headers.resize(n);
        }
    }
    emscripten_fetch_close(f);
    return rc;
}

const std::atomic<bool>& never() {
    static const std::atomic<bool> off{false};
    return off;
}

}  // namespace

// Runs the curl argument list in the browser (see the top of this file). The exit code like the curl program; -1 when cancelled.
int webCurl(const std::vector<std::string>& args, std::string* out, const std::atomic<bool>& cancel, const std::function<void()>& tick) {
    if (emscripten_is_main_browser_thread()) return kMainThread;
    if (cancel.load()) return kCancelled;
    Request r;
    if (!parseArgs(args, r)) return kUnsupported;
    if (r.method.empty()) r.method = r.hasBody ? "POST" : "GET";

    tick();
    Reply rep;
    int rc = fetchOnce(r, rep, cancel);
    tick();
    if (rc == 0 && !r.outFile.empty()) {
        std::ofstream o(r.outFile, std::ios::binary | std::ios::trunc);
        if (!o.write(rep.body.data(), (std::streamsize)rep.body.size())) rc = kWriteError;
    }
    else if (rc == 0 && out) {
        if (r.includeHeaders) out->append("HTTP/1.1 " + std::to_string(rep.status) + "\r\n" + rep.headers + "\r\n");
        out->append(rep.body);
    }
    if (rc == 0 && out && !r.writeFormat.empty()) out->append(formatWrite(r.writeFormat, rep.status));
    return rc;
}

WebHttpReply webHttp(const WebHttp& q) {
    Request r;
    r.url = q.url;
    r.method = q.method;
    r.body = q.body;
    r.hasBody = q.hasBody;
    r.headers = q.headers;
    r.maxSeconds = q.maxSeconds;
    r.maxBytes = q.maxBytes;
    r.failOnHttpError = q.failOnHttpError;
    Reply rep;
    WebHttpReply o;
    o.rc = fetchOnce(r, rep, never());
    o.status = rep.status;
    if (o.rc == 0) o.body = std::move(rep.body);
    return o;
}

}  // namespace dect2
#endif
