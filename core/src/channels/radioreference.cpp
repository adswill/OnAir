// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RadioReference import. See radioreference.h.
#include "dect2/channels/radioreference.h"
#include "dect2/common/xmlmini.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

namespace dect2 {

namespace {
std::string lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string trim(const std::string& s) { const size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n"); return b == std::string::npos ? "" : s.substr(b, e - b + 1); }
std::string xmlEsc(const std::string& s) {
    std::string o;
    for (char c : s) { switch (c) { case '&': o += "&amp;"; break; case '<': o += "&lt;"; break; case '>': o += "&gt;"; break; case '"': o += "&quot;"; break; default: o += c; } }
    return o;
}
// the text of the first descendant with this local name
std::shared_ptr<XmlNode> findDeep(const std::shared_ptr<XmlNode>& n, const std::string& local) {
    if (!n) return nullptr;
    if (n->local() == local) return n;
    for (const auto& c : n->children) if (auto r = findDeep(c, local)) return r;
    return nullptr;
}
void collect(const std::shared_ptr<XmlNode>& n, const std::string& local, std::vector<std::shared_ptr<XmlNode>>& out) {
    if (!n) return;
    if (n->local() == local) { out.push_back(n); return; }
    for (const auto& c : n->children) collect(c, local, out);
}
std::string childText(const std::shared_ptr<XmlNode>& n, const std::string& local) { auto c = n ? n->first(local) : nullptr; return c ? trim(c->text) : std::string(); }
int toInt(const std::string& s) { return atoi(s.c_str()); }

std::string demodOf(const std::string& rrMode) {
    const std::string m = lower(trim(rrMode));
    if (m == "am") return "am";
    if (m == "usb") return "usb";
    if (m == "lsb") return "lsb";
    if (m == "cw") return "cw";
    if (m == "fm" || m == "fmn" || m == "nfm" || m.empty()) return "nfm";
    if (m == "wfm" || m == "fmw") return "wfm";
    return "";   // digital or unknown: left to the user
}

Memory makeMemory(const std::string& name, uint64_t hz, const std::string& mode, const std::string& tone, const std::string& group, const std::string& notes) {
    Memory m;
    m.name = name; m.freqHz = hz; m.mode = "fm"; m.group = group; m.notes = notes;
    const std::string d = demodOf(mode);
    if (!d.empty()) m.options["demod"] = d;
    if (!trim(tone).empty()) m.options["tone"] = trim(tone);
    m.tags = "radioreference";
    return m;
}

std::vector<std::vector<std::string>> csvRows(const std::string& t, char delim) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string cell;
    bool q = false;
    for (size_t i = 0; i < t.size(); i++) {
        const char c = t[i];
        if (q) { if (c == '"') { if (i + 1 < t.size() && t[i + 1] == '"') { cell += '"'; i++; } else q = false; } else cell += c; continue; }
        if (c == '"') q = true;
        else if (c == delim) { row.push_back(cell); cell.clear(); }
        else if (c == '\n' || c == '\r') {
            if (c == '\r' && i + 1 < t.size() && t[i + 1] == '\n') i++;
            row.push_back(cell); cell.clear();
            if (!(row.size() == 1 && trim(row[0]).empty())) rows.push_back(row);
            row.clear();
        } else cell += c;
    }
    if (!cell.empty() || !row.empty()) { row.push_back(cell); rows.push_back(row); }
    return rows;
}
std::string colKey(const std::string& s) { std::string o; for (char c : trim(s)) if (isalnum((unsigned char)c)) o += (char)tolower((unsigned char)c); return o; }
} // namespace

bool rrValidateUsZip(const std::string& in, std::string& norm) {
    const std::string s = trim(in);
    if (s.size() != 5 && !(s.size() == 10 && s[5] == '-')) return false;
    for (size_t i = 0; i < s.size(); i++) {
        if (i == 5 && s.size() == 10) continue;
        if (!isdigit((unsigned char)s[i])) return false;
    }
    if (s.compare(0, 5, "00000") == 0) return false;
    norm = s.substr(0, 5);
    return true;
}

bool rrValidateUkPostcode(const std::string& in, std::string& norm) {
    std::string s;
    for (char c : in) if (!isspace((unsigned char)c)) s += (char)toupper((unsigned char)c);
    if (s.size() < 5 || s.size() > 7) return false;
    const std::string inward = s.substr(s.size() - 3), outward = s.substr(0, s.size() - 3);
    if (!isdigit((unsigned char)inward[0]) || !isalpha((unsigned char)inward[1]) || !isalpha((unsigned char)inward[2])) return false;
    if (outward.size() < 2 || outward.size() > 4 || !isalpha((unsigned char)outward[0])) return false;
    bool digit = false;
    for (char c : outward) { if (!isalnum((unsigned char)c)) return false; if (isdigit((unsigned char)c)) digit = true; }
    if (!digit) return false;
    norm = outward + " " + inward;
    return true;
}

std::string rrSoapAction(const std::string& method) { return "http://api.radioreference.com/soap2#" + method; }

std::string rrEnvelope(const std::string& method, const std::vector<RrParam>& params, const RrCredentials& c) {
    std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<SOAP-ENV:Envelope xmlns:SOAP-ENV=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                    "xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
                    "xmlns:tns=\"http://api.radioreference.com/soap2\"><SOAP-ENV:Body><tns:" + method + ">";
    for (const RrParam& p : params) x += "<" + p.name + " xsi:type=\"" + p.type + "\">" + xmlEsc(p.value) + "</" + p.name + ">";
    x += "<authInfo xsi:type=\"tns:authInfo\"><username xsi:type=\"xsd:string\">" + xmlEsc(c.user) + "</username><password xsi:type=\"xsd:string\">" + xmlEsc(c.password) +
         "</password><appKey xsi:type=\"xsd:string\">" + xmlEsc(c.appKey) + "</appKey><version xsi:type=\"xsd:string\">latest</version><style xsi:type=\"xsd:string\">rpc</style></authInfo>";
    x += "</tns:" + method + "></SOAP-ENV:Body></SOAP-ENV:Envelope>";
    return x;
}

RrError rrFault(const std::string& xml) {
    RrError e;
    const auto root = parseXml(xml);
    if (!root) { e.kind = RrError::Other; e.text = "RadioReference sent an answer OnAir SDR could not read."; return e; }
    const auto f = findDeep(root, "Fault");
    if (!f) return e;
    std::string s = lower(childText(f, "faultstring") + " " + childText(f, "faultcode"));
    if (s.find("subscri") != std::string::npos || s.find("premium") != std::string::npos) { e.kind = RrError::NoSubscription; e.text = "This RadioReference account has no active premium subscription, which the web service needs."; }
    else if (s.find("appkey") != std::string::npos || s.find("app key") != std::string::npos || s.find("application") != std::string::npos) { e.kind = RrError::BadKey; e.text = "RadioReference refused the application key."; }
    else if (s.find("password") != std::string::npos || s.find("username") != std::string::npos || s.find("auth") != std::string::npos || s.find("invalid") != std::string::npos || s.find("login") != std::string::npos) { e.kind = RrError::BadCredentials; e.text = "RadioReference refused the user name or password."; }
    else { e.kind = RrError::Other; e.text = "RadioReference said: " + childText(f, "faultstring"); }
    return e;
}

bool rrParseZipInfo(const std::string& xml, RrZip& out, RrError& err) {
    err = rrFault(xml);
    if (err.kind != RrError::None) return false;
    const auto n = findDeep(parseXml(xml), "return");
    if (!n || childText(n, "ctid").empty()) { err.kind = RrError::Other; err.text = "RadioReference knows no county for this zip code."; return false; }
    out.zip = toInt(childText(n, "zipCode")); out.stid = toInt(childText(n, "stid")); out.ctid = toInt(childText(n, "ctid")); out.city = childText(n, "city");
    return out.ctid > 0;
}

bool rrParseCountyInfo(const std::string& xml, std::vector<RrSubcat>& out, RrError& err) {
    err = rrFault(xml);
    if (err.kind != RrError::None) return false;
    std::vector<std::shared_ptr<XmlNode>> cats;
    collect(findDeep(parseXml(xml), "cats"), "item", cats);
    for (const auto& c : cats) {
        const auto subs = c->first("subcats");
        if (!subs) continue;
        for (const auto& s : subs->all("item")) {
            RrSubcat r; r.scid = toInt(childText(s, "scid")); r.name = childText(s, "scName"); r.category = childText(c, "cName");
            if (r.scid > 0) out.push_back(r);
        }
    }
    return true;
}

bool rrParseFreqs(const std::string& xml, const std::string& group, std::vector<Memory>& out, RrError& err) {
    err = rrFault(xml);
    if (err.kind != RrError::None) return false;
    std::vector<std::shared_ptr<XmlNode>> items;
    collect(findDeep(parseXml(xml), "return"), "item", items);
    for (const auto& it : items) {
        const std::string o = childText(it, "out");
        uint64_t hz = 0;
        if (o.empty() || !memoryParseFreq(o, hz) || hz == 0) continue;   // `out` is in MHz
        std::string name = childText(it, "alpha"), descr = childText(it, "descr");
        if (name.empty()) name = descr;
        if (name.empty()) name = memoryFreqMhzText(hz);
        out.push_back(makeMemory(name, hz, childText(it, "mode"), childText(it, "tone"), group, descr == name ? "" : descr));
    }
    return true;
}

std::vector<Memory> rrParseCsv(const std::string& text, const std::string& defaultGroup, MemoryLoadReport& rep) {
    std::vector<Memory> out;
    char delim = ',';
    const size_t nl = text.find('\n');
    const std::string first = text.substr(0, nl);
    if (std::count(first.begin(), first.end(), ';') > std::count(first.begin(), first.end(), ',')) delim = ';';
    else if (std::count(first.begin(), first.end(), '\t') > std::count(first.begin(), first.end(), ',')) delim = '\t';
    const auto rows = csvRows(text, delim);
    if (rows.size() < 2) { rep.ok = false; rep.error = "no rows"; return out; }
    auto col = [&](std::initializer_list<const char*> names) {
        for (const char* n : names) for (size_t i = 0; i < rows[0].size(); i++) if (colKey(rows[0][i]) == n) return (int)i;
        return -1;
    };
    const int cf = col({"frequencyoutput", "frequency", "freq", "output", "frequencymhz", "mhz", "rx"});
    const int cn = col({"alphatag", "name", "alpha", "label", "description", "descr", "channel"});
    const int cd = col({"description", "descr", "comment", "notes", "note"});
    const int cm = col({"mode", "modulation"}), ct = col({"tone", "ctcss", "pl", "ctcsstone", "plctcss"});
    const int cg = col({"category", "agency", "agencycategory", "tag", "group", "service"});
    if (cf < 0) { rep.ok = false; rep.error = "no frequency column"; return out; }
    auto at = [&](const std::vector<std::string>& r, int i) { return i >= 0 && i < (int)r.size() ? trim(r[i]) : std::string(); };
    for (size_t ri = 1; ri < rows.size(); ri++) {
        const auto& r = rows[ri];
        uint64_t hz = 0;
        if (!memoryParseFreq(at(r, cf), hz) || hz == 0) { rep.skipped++; rep.log.push_back("skipped line " + std::to_string(ri + 1) + ": no frequency"); continue; }
        std::string name = at(r, cn), descr = cd == cn ? "" : at(r, cd);
        if (name.empty()) name = descr.empty() ? memoryFreqMhzText(hz) : descr;
        const std::string g = at(r, cg);
        out.push_back(makeMemory(name, hz, at(r, cm), at(r, ct), g.empty() ? defaultGroup : g, descr));
        rep.loaded++;
    }
    return out;
}

RrTransport rrCurlTransport() {
    return [](const std::string& url, const std::string& action, const std::string& body) {
        RrTransportReply r;
        if (url.compare(0, 8, "https://") != 0) { r.err = "refused: not https"; return r; }
#if defined(DECT2_IOS) || defined(__EMSCRIPTEN__)
        r.err = "not available on this platform";
        return r;
#else
        const char* t = getenv("TMPDIR"); if (!t) t = getenv("TEMP"); if (!t) t = "/tmp";
        const std::string stem = std::string(t) + "/onair_rr_" + std::to_string((long long)time(nullptr)) + "_" + std::to_string(rand());
        const std::string outF = stem + ".out", codeF = stem + ".code", inF = stem + ".in";
        { std::ofstream f(inF, std::ios::binary); f << body; }   // the request holds the password: a private temp file, removed below, never argv
        std::string cfg = "silent\nshow-error\nproto = \"=https\"\nmax-time = 45\nconnect-timeout = 15\nmax-filesize = 8388608\n";
        cfg += "url = \"" + url + "\"\nheader = \"Content-Type: text/xml; charset=utf-8\"\nheader = \"SOAPAction: " + action + "\"\nheader = \"User-Agent: OnAir-radioreference\"\n";
        cfg += "data-binary = \"@" + inF + "\"\noutput = \"" + outF + "\"\nwrite-out = \"%output{" + codeF + "}%{http_code}\"\n";
#ifdef _WIN32
        FILE* p = popen("curl --config - >NUL 2>&1", "w");
#else
        FILE* p = popen("curl --config - >/dev/null 2>&1", "w");
#endif
        if (!p) { std::remove(inF.c_str()); r.err = "curl not available"; return r; }
        fwrite(cfg.data(), 1, cfg.size(), p);
        pclose(p);
        std::ifstream cf(codeF), of(outF, std::ios::binary);
        std::string code; cf >> code;
        r.status = atoi(code.c_str());
        std::ostringstream ss; ss << of.rdbuf(); r.body = ss.str();
        if (!r.status) r.err = "connection failed";
        std::remove(outF.c_str()); std::remove(codeF.c_str()); std::remove(inF.c_str());
        return r;
#endif
    };
}

bool rrFetchUsZip(const RrTransport& t, const RrCredentials& c, const std::string& zipIn, std::vector<Memory>& out, RrError& err, size_t maxSubcats) {
    std::string zip;
    if (!rrValidateUsZip(zipIn, zip)) { err.kind = RrError::Other; err.text = "A US zip code is five digits, for example 90210."; return false; }
    if (!c.ready()) { err.kind = RrError::BadCredentials; err.text = "Enter the RadioReference user name, password and application key in Settings first."; return false; }
    auto call = [&](const std::string& method, const std::vector<RrParam>& ps, std::string& body) {
        const RrTransportReply r = t(kRrEndpoint, rrSoapAction(method), rrEnvelope(method, ps, c));
        if (r.status == 0 || (r.status >= 500 && r.body.empty())) { err.kind = RrError::Other; err.text = "No connection to RadioReference. Check the network and try again."; return false; }
        body = r.body;
        return true;
    };
    std::string b;
    if (!call("getZipcodeInfo", {{"zipcode", "xsd:int", zip}}, b)) return false;
    RrZip z;
    if (!rrParseZipInfo(b, z, err)) return false;
    if (!call("getCountyInfo", {{"ctid", "xsd:int", std::to_string(z.ctid)}}, b)) return false;
    std::vector<RrSubcat> subs;
    if (!rrParseCountyInfo(b, subs, err)) return false;
    size_t n = 0;
    for (const RrSubcat& s : subs) {
        if (n++ >= maxSubcats) break;
        if (!call("getSubcatFreqs", {{"scid", "xsd:int", std::to_string(s.scid)}}, b)) return false;
        std::vector<Memory> v;
        if (!rrParseFreqs(b, s.category.empty() ? s.name : s.category + " / " + s.name, v, err)) return false;
        for (Memory& m : v) out.push_back(std::move(m));
    }
    err = RrError();
    return true;
}

} // namespace dect2
