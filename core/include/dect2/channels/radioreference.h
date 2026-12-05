// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RadioReference import (pure logic, no UI, no network of its own). US: the RadioReference.com SOAP web service (soap2), which needs the user's own
// premium account, their user name and password and an application key issued to the user (or approved for OnAir by RadioReference): none of
// these ships in the program. UK: radioreferenceuk.co.uk has no documented API; its lists come in through rrParseCsv() (a header-driven CSV
// reader that tolerates the column names such exports use). The network goes through an RrTransport so tests use a fake one. See docs/radioreference.md.
#pragma once
#include "dect2/channels/memory_bank.h"
#include <functional>
#include <string>
#include <vector>

namespace dect2 {

// ---- validation: normalise, or false
bool rrValidateUsZip(const std::string& in, std::string& norm);            // "90210" or "90210-1234" -> "90210"
bool rrValidateUkPostcode(const std::string& in, std::string& norm);       // "sw1a1aa" -> "SW1A 1AA"

struct RrCredentials {
    std::string user, password, appKey;
    bool ready() const { return !user.empty() && !password.empty() && !appKey.empty(); }
};

// ---- SOAP (rpc/encoded, http://api.radioreference.com/soap2)
constexpr const char* kRrEndpoint = "https://api.radioreference.com/soap2/index.php";
struct RrParam { std::string name, type, value; };     // type: "xsd:int" or "xsd:string"
std::string rrEnvelope(const std::string& method, const std::vector<RrParam>& params, const RrCredentials& c);
std::string rrSoapAction(const std::string& method);   // "http://api.radioreference.com/soap2#getZipcodeInfo"

struct RrError { enum Kind { None, BadCredentials, NoSubscription, BadKey, Other } kind = None; std::string text; };
// a SOAP fault inside `xml`, or a malformed answer, as a message for the user (kind None: no fault)
RrError rrFault(const std::string& xml);

struct RrZip { int zip = 0, stid = 0, ctid = 0; std::string city; };
struct RrSubcat { int scid = 0; std::string category, name; };
bool rrParseZipInfo(const std::string& xml, RrZip& out, RrError& err);
bool rrParseCountyInfo(const std::string& xml, std::vector<RrSubcat>& out, RrError& err);
// <freq> items -> memories: name = alpha tag (else description), mode "fm" with options demod and tone, group = `group`, notes = description
bool rrParseFreqs(const std::string& xml, const std::string& group, std::vector<Memory>& out, RrError& err);

// ---- UK (and any RadioReference-style) CSV: columns found by name (frequency/output/freq, name/alpha/description, mode, tone/ctcss/pl, category/agency/tag, notes)
std::vector<Memory> rrParseCsv(const std::string& text, const std::string& defaultGroup, MemoryLoadReport& rep);

// ---- the whole US fetch (blocking: run it on a worker thread). Calls: getZipcodeInfo, getCountyInfo, then getSubcatFreqs per sub-category
struct RrTransportReply { int status = 0; std::string body, err; };
using RrTransport = std::function<RrTransportReply(const std::string& url, const std::string& soapAction, const std::string& body)>;
RrTransport rrCurlTransport();
bool rrFetchUsZip(const RrTransport& t, const RrCredentials& c, const std::string& zip, std::vector<Memory>& out, RrError& err, size_t maxSubcats = 60);

} // namespace dect2
