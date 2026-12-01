// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The web build's HTTP request for the callers that do not go through the curl argument list (http_web.cpp). Web build only, worker
// threads only: the request is synchronous and is refused on the page's main thread (rc -3).
#pragma once

#if defined(__EMSCRIPTEN__)
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {

// One request. method "GET", "HEAD", "POST" ...; hasBody sends body. headers are "Name: value"; User-Agent is dropped (the browser sends its own).
struct WebHttp {
    std::string method = "GET", url, body;
    bool hasBody = false;
    std::vector<std::string> headers;
    long maxSeconds = 0;          // 0 = the browser's default
    uint64_t maxBytes = 0;        // 0 = no limit; a larger answer gives rc 63
    bool failOnHttpError = false; // an HTTP 4xx/5xx answer gives rc 22
};

// rc like the curl program: 0 ok, 6 no connection (also a CORS refusal), 22 HTTP error, 28 timed out, 63 too large, -1 cancelled,
// -3 called on the main thread, -4 not supported. status is the HTTP status (0 when there was no answer); body is the answer (rc 0 only).
struct WebHttpReply {
    int rc = 0;
    int status = 0;
    std::string body;
};

WebHttpReply webHttp(const WebHttp& q);

}  // namespace dect2
#endif
