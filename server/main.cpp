// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// onair-server: OnAir without a window. The radio is attached to this computer (a Raspberry Pi, a Linux box, a Windows PC with no screen); it is
// controlled from a web browser (the page this program serves) or by any program that speaks the remote-control API (docs/headless-server.md).
// No cloud and no relay: the browser connects straight to this program. Access from other computers needs a token; TLS is optional.
#include "dect2/codec/codec_registry.h"
#include "dect2/codec/speech_codec.h"
#include "dect2/common/platform.h"
#include "dect2/common/thread_name.h"
#include "dect2/engine/crash_report.h"
#include "dect2/integrations/commands.h"
#include "dect2/integrations/integrations.h"
#include "app/webapp.h"
#include "dect2/mcp/mcp.h"
#include "dect2/net/remote_api.h"
#include "dect2/net/share.h"
#include "server_config.h"
#include "server_host.h"
#include "web/web_config.h"
#include "web/web_decoders.h"
#include "web/web_json.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <streambuf>
#include <ostream>
#include <iostream>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

using namespace onair_server;

static std::atomic<bool> gQuit{false};
static void onSignal(int) { gQuit = true; }

// OnAir Web's "host" decoder: the server's own receiver (the mode chosen in the page) as events for web listeners who subscribe to it. Its
// policy kind is the running mode, so a voice or pager mode stays private unless the host enabled that kind (web_policy.h).
class HostDecoder : public onair_web::WebDecoder {
public:
    explicit HostDecoder(ServerHost& h) : h_(h) {}
    void poll(std::vector<std::string>& ev) override {
        uint64_t seq = 0;
        std::string j = h_.telemetryJson(seq);
        if (seq == seq_ || j.empty()) return;
        seq_ = seq;
        ev.push_back("{\"mode\":\"" + onair_web::jsonEsc(h_.modeId()) + "\",\"telemetry\":" + j + "}");
    }
    std::string policyKind() const override { return h_.modeId(); }
private:
    ServerHost& h_;
    uint64_t seq_ = 0;
};

// --accept-codec-notice ID[,ID...] or all: the patented codec ids it names, empty with why set when one is unknown
static std::vector<std::string> codecIdsFromArg(const std::string& arg, std::string& why) {
    std::vector<std::string> ids;
    if (arg == "all") {
        for (const dect2::codec::CodecInfo& c : dect2::codec::codecTable())
            if (c.kind == dect2::codec::CodecKind::Patented && *c.id) ids.emplace_back(c.id);
        return ids;
    }
    size_t from = 0;
    while (from <= arg.size()) {
        const size_t comma = std::min(arg.find(',', from), arg.size());
        const std::string id = arg.substr(from, comma - from);
        const dect2::codec::CodecInfo* c = dect2::codec::findCodec(id);
        if (!c || c->kind != dect2::codec::CodecKind::Patented) {
            why = "unknown codec \"" + id + "\"; the codec ids are";
            for (const dect2::codec::CodecInfo& k : dect2::codec::codecTable())
                if (k.kind == dect2::codec::CodecKind::Patented && *k.id) why += std::string(" ") + k.id;
            why += ", or all";
            return {};
        }
        ids.push_back(id);
        from = comma + 1;
    }
    return ids;
}

static void usage() {
    printf("onair-server %s: OnAir SDR with no window, controlled from a web browser or the remote-control API\n\n"
           "  onair-server [--config FILE] [options]\n\n"
           "  --config FILE      settings file (default %s)\n"
           "  --port N           web / API port (default 8765)\n"
           "  --app-password PW  set the password of the browser app (OnAir Web 3.9; stored hashed), then continue\n"
           "  --accept-codec-notice ID[,ID...]|all   accept the speech codec notice (printed) for these codec plug-ins, e.g. tetra,ysf; stored as\n"
           "                     codec_notice_<id>=1, then continue (docs/CODECS.md; OnAir SDR includes no codec)\n"
           "  --lan              accept other computers (needs a token; made and printed when there is none)\n"
           "  --token TEXT       use this access token (16 characters or more) for this run\n"
           "  --new-token        make a new token, save it in the settings file and print it\n"
           "  --tls-cert FILE --tls-key FILE   serve HTTPS (PEM files; needs a build with OpenSSL, DECT2_WITH_TLS)\n"
           "  --device NAME|N    radio to use (see the device list in the page); 'test' is the built-in test signal\n"
           "  --audio-device NAME|N   use a sound card (an audio input: a receiver's audio / IF out, an SDR that appears as a sound card) as the input; same as --device\n"
           "  --list-audio       list the sound-card inputs (the names for --audio-device) and exit\n"
           "  --audio-iq N       sound card: 0 stereo I/Q (left = I, right = Q), 1 USB, 2 LSB, 3 mono real (audio_iq); more keys in docs/headless-server.md\n"
           "  --mode ID          receiver mode, e.g. fm, dab, t2, adsb, dvbs (see /api/v1/modes)\n"
           "  --freq MHZ         tuning frequency\n"
           "  --autostart        start the receiver at once and keep it running (comes back when the radio is replugged)\n"
           "  --share-rtltcp [PORT]   also share the raw samples as an rtl_tcp server (default port 1234) for SDR++, SDR# or another OnAir SDR; no access control: trusted networks only\n"
           "  --web              OnAir Web: many listeners, each with an own receiver in this radio's capture (docs/ONAIR-WEB.md)\n"
           "  --web-port N       OnAir Web port (default 8073)\n"
           "  --web-lan          OnAir Web on every interface (without TLS only private addresses are let in)\n"
           "  --directory-remove remove this server from the public OnAir Web directory now (signed with its key), then exit\n"
           "  --directory-preview  print the confirmation code, then exactly what the directory would receive; send nothing, exit\n"
           "  --directory-run    only the directory listing, as its own program: reads the running web server's info and sends the heartbeat (needs web_directory_ack); status in web_directory_status.json\n"
           "  --directory-test   check the directory, the local web server and the public address one by one (one JSON line each), exit\n"
           "  --mcp-stdio        speak MCP (Model Context Protocol) on stdin / stdout so an AI assistant that starts this program can drive the radio (docs/MCP.md); nothing else is served, log goes to stderr\n"
           "  --mcp-http [PORT]  also serve MCP over streamable HTTP at http://127.0.0.1:PORT/mcp (default 8766; this computer only)\n"
           "  --mcp-token TEXT   require this token (16 characters or more) for MCP over HTTP; --mcp-lan lets other computers in (needs a token)\n"
           "  --mcp-tx           let the AI use the transmit tools (off by default; the user's decision, warnings only)\n"
           "  --version, --help\n\n"
           "Settings file: plain key=value lines (see docs/headless-server.md).\n",
           ONAIR_SERVER_VERSION, defaultConfigPath().c_str());
}

// Integrations (MQTT, JSON lines, saved messages, MQTT commands) for the headless server: the same settings file the desktop app writes
// (docs/INTEGRATIONS.md), read from the config key integrations_file or integrations.json next to the config file. No file: nothing is sent.
// The webhook sink needs the desktop app's web client and stays off here.
static bool startIntegrations(ServerHost& host, const std::string& configPath, const ConfigFile& cfg) {
    namespace ig = dect2::integrations;
    const std::filesystem::path cp(configPath);
    std::string file = cfg.get("integrations_file", "");
    if (file.empty()) file = (cp.has_parent_path() ? cp.parent_path() : std::filesystem::path(".")).string() + "/integrations.json";
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    ig::Settings s;
    std::string err;
    if (!ig::fromJson(ss.str(), s, err)) { fprintf(stderr, "onair-server: %s could not be read (%s): integrations stay off\n", file.c_str(), err.c_str()); return false; }
    ig::Hub& hub = ig::global();
    hub.setSettings(s);
    hub.setCommandHandler([&host](const std::string& name, const std::string& payload) { return ig::runCommand(host, name, payload); });
    hub.start();
    if (s.hookFamilies()) dect2::automation::global().setPublisher([](const dect2::automation::Event& e) { dect2::integrations::global().submit(e); }, s.hookFamilies());
    printf("onair-server: integrations on (%s)%s\n", file.c_str(), s.mqtt.enabled && s.mqtt.commands ? ", MQTT commands accepted" : "");
    return true;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);   // a log file (the app's easy setup reads the directory preview from it) sees each line at once
    setvbuf(stdout, nullptr, _IOLBF, 4096);   // size 0 is invalid with _IOLBF on the Windows CRT (#291); a service log (journald, a file) shows lines as they happen
    dect2::crash::install("crash-server");
    if (!dect2::cpuSupportsBuild()) { fprintf(stderr, "this build needs a processor with AVX2 and FMA\n"); return 1; }
    std::string path = defaultConfigPath();
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--help" || a == "-h") { usage(); return 0; }
        if (a == "--list-audio") {
            const auto devs = dect2::listAudioDevices();
            if (devs.empty()) printf("no sound-card inputs found\n");
            for (size_t k = 0; k < devs.size(); k++) printf("%zu: %s\n", k, devs[k].name.c_str());
            return 0;
        }
        if (a == "--version") { printf("onair-server %s\n", ONAIR_SERVER_VERSION); return 0; }
        if (a == "--config" && i + 1 < argc) path = argv[++i];
    }
    ConfigFile cfg;
    const bool haveFile = cfg.load(path);

    dect2::RemoteApiConfig api;
    api.on = true;
    api.port = (int)cfg.num("port", 8765);
    api.lan = cfg.flag("lan", false);
    api.token = cfg.get("token");
    api.tlsCert = cfg.get("tls_cert");
    api.tlsKey = cfg.get("tls_key");
    bool dirRemove = false, dirPreviewOnly = false, dirRun = false, dirTest = false;
    bool newToken = false, share = cfg.flag("share_rtltcp", false);
    int sharePort = (int)cfg.num("share_port", 1234);
    bool mcpStdio = false, mcpHttp = cfg.flag("mcp_http", false), mcpLan = cfg.flag("mcp_lan", false), mcpTx = cfg.flag("mcp_tx", false);
    int mcpPort = (int)cfg.num("mcp_port", 8766);
    std::string mcpToken = cfg.get("mcp_token");
    bool appPassword = false;   // --app-password: the settings file gets the hash
    bool codecNotice = false;   // --accept-codec-notice: the settings file gets the codec_notice_<id> keys
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--config") next();
        else if (a == "--port") api.port = atoi(next().c_str());
        else if (a == "--app-password") {
            const std::string pw = next();
            std::string why;
            if (!onair_app::Sessions::passwordAcceptable(pw, why)) { fprintf(stderr, "--app-password: %s\n", why.c_str()); return 2; }
            cfg.set("app_password_hash", onair_web::hashPassword(pw));
            appPassword = true;
        }
        else if (a == "--accept-codec-notice") {
            std::string why;
            const std::vector<std::string> ids = codecIdsFromArg(next(), why);
            if (ids.empty()) { fprintf(stderr, "--accept-codec-notice: %s\n", why.c_str()); return 2; }
            if (!codecNotice) fprintf(stderr, "%s\n\n", dect2::codec::speechCodecNotice().c_str());
            for (const std::string& id : ids) {
                cfg.set("codec_notice_" + id, "1");
                fprintf(stderr, "onair-server: speech codec notice accepted for %s\n", id.c_str());
            }
            codecNotice = true;
        }
        else if (a == "--lan") api.lan = true;
        else if (a == "--token") api.token = next();
        else if (a == "--new-token") newToken = true;
        else if (a == "--tls-cert") api.tlsCert = next();
        else if (a == "--tls-key") api.tlsKey = next();
        else if (a == "--device") cfg.set("device", next());
        else if (a == "--audio-device") cfg.set("device", next());
        else if (a == "--audio-iq") cfg.set("audio_iq", next());
        else if (a == "--mode") cfg.set("mode", next());
        else if (a == "--freq") cfg.set("freq_mhz", next());
        else if (a == "--autostart") cfg.set("autostart", "1");
        else if (a == "--web") cfg.set("web", "1");
        else if (a == "--web-port") cfg.set("web_port", next());
        else if (a == "--web-lan") cfg.set("web_lan", "1");
        else if (a == "--directory-remove") dirRemove = true;
        else if (a == "--directory-preview") dirPreviewOnly = true;
        else if (a == "--directory-run") dirRun = true;
        else if (a == "--directory-test") dirTest = true;
        else if (a == "--mcp-stdio") mcpStdio = true;
        else if (a == "--mcp-http") { mcpHttp = true; if (i + 1 < argc && argv[i + 1][0] != '-') mcpPort = atoi(argv[++i]); }
        else if (a == "--mcp-token") mcpToken = next();
        else if (a == "--mcp-lan") mcpLan = true;
        else if (a == "--mcp-tx") mcpTx = true;
        else if (a == "--share-rtltcp") { share = true; if (i + 1 < argc && argv[i + 1][0] != '-') sharePort = atoi(argv[++i]); }
        else { fprintf(stderr, "unknown option %s (try --help)\n", a.c_str()); return 2; }
    }
    if (api.port < 1 || api.port > 65535) { fprintf(stderr, "the port must be 1 to 65535\n"); return 2; }
    if (api.tlsCert.empty() != api.tlsKey.empty()) { fprintf(stderr, "TLS needs both tls_cert and tls_key\n"); return 2; }

    bool saveCfg = !haveFile || appPassword || codecNotice;   // a first run leaves a file to edit; --app-password stores the hash; so does --accept-codec-notice
    if (newToken || (api.lan && api.token.size() < 16)) {
        api.token = dect2::remoteApiNewToken();
        cfg.set("token", api.token);
        saveCfg = true;
        fprintf(stderr, "onair-server: new access token %s (saved in %s)\n", api.token.c_str(), path.c_str());
    }
    if (api.token.size() > 0 && api.token.size() < 16) { fprintf(stderr, "onair-server: the token must have 16 characters or more\n"); return 2; }
    bool madeAdmin = false;
    onair_web::WebSettings webCfg = onair_web::loadWebSettings(cfg, madeAdmin);
    if (madeAdmin) { saveCfg = true; fprintf(stderr, "onair-server: OnAir Web admin token made (web_admin_token in %s)\n", path.c_str()); }
    if (webCfg.directory.keyFile.empty()) webCfg.directory.keyFile = (std::filesystem::path(path).parent_path() / "web_directory.key").string();
    webCfg.directory.version = ONAIR_SERVER_VERSION;
    if (webCfg.relay.keyFile.empty()) webCfg.relay.keyFile = webCfg.directory.keyFile;
    if (dirRemove) {
        std::unique_ptr<onair_web::DirectoryHeartbeat> d(onair_web::makeDirectoryHeartbeat());
        std::string err;
        if (!d->removeNow(webCfg.directory, err)) { fprintf(stderr, "onair-server: directory removal failed: %s\n", err.c_str()); return 1; }
        printf("onair-server: removed from the directory %s. It stays removed until web_directory is on and a heartbeat is sent again.\n", webCfg.directory.url.c_str());
        return 0;
    }
    if (dirPreviewOnly || dirRun || dirTest) {   // the listing as small programs of its own: the radio and the web server are not touched (the settings file is not written)
        onair_web::DirectoryConfig dc = webCfg.directory;
        dc.name = dc.name.empty() ? webCfg.name : dc.name;
        dc.maxUsers = webCfg.limits.maxUsers;
        const int webPort = (int)cfg.num("web_port", 8073);
        if (dirTest) {
            std::atomic<bool> never{false};
            onair_web::directoryCheck(dc, webPort, [](const std::string& l) { printf("%s\n", l.c_str()); fflush(stdout); }, never);
            return 0;
        }
        if (dirPreviewOnly) {
            std::string pv, ack, err;
            const std::string info = onair_web::directoryStandInInfo(dc);
            if (!onair_web::directoryPreview(dc, info, pv, ack, err)) { printf("error=%s\n", err.c_str()); return 1; }
            printf("ack=%s\n---\n%s", ack.c_str(), pv.c_str());   // line 1: the confirmation code, then the exact text the directory would receive
            return 0;
        }
        std::unique_ptr<onair_web::DirectoryHeartbeat> d(onair_web::makeDirectoryHeartbeat());
        std::atomic<bool> never{false};
        std::string err;
        if (!d->start(dc, [webPort, &never] { return onair_web::fetchLocalInfo(webPort, never); }, err)) { fprintf(stderr, "onair-server: %s\n", err.c_str()); return 1; }
        signal(SIGINT, onSignal);
        signal(SIGTERM, onSignal);
        while (!gQuit) std::this_thread::sleep_for(std::chrono::milliseconds(200));
        d->stop();
        return 0;
    }
    if (saveCfg) {
        std::string err;
        if (!cfg.save(path, err)) fprintf(stderr, "onair-server: %s (the settings will not be saved)\n", err.c_str());
    }

    if (mcpStdio) {   // MCP on stdin / stdout: the protocol owns stdout, everything else goes to stderr; no web page, no API port
        struct FileBuf : std::streambuf {
            FILE* f;
            explicit FileBuf(FILE* x) : f(x) {}
            int_type overflow(int_type c) override { return c == traits_type::eof() ? 0 : (fputc((unsigned char)c, f) == EOF ? traits_type::eof() : c); }
            std::streamsize xsputn(const char* b, std::streamsize n) override { return (std::streamsize)fwrite(b, 1, (size_t)n, f); }
            int sync() override { return fflush(f); }
        };
#ifdef _WIN32
        const int outFd = _dup(1);
        _dup2(2, 1);
        FILE* proto = _fdopen(outFd, "wb");
#else
        const int outFd = dup(1);
        dup2(2, 1);
        FILE* proto = fdopen(outFd, "w");
#endif
        if (!proto) { fprintf(stderr, "onair-server: cannot open stdout for MCP\n"); return 1; }
        ServerHost host(cfg);
        host.init();
        dect2::mcp::Options mo;
        mo.allowTx = mcpTx;
        mo.serverVersion = ONAIR_SERVER_VERSION;
        dect2::mcp::Server mcp(host, &host.engine(), mo);
        mcp.setActivitySink([](const dect2::mcp::Activity& a) { fprintf(stderr, "onair-server: mcp %s %s -> %s\n", a.tool.c_str(), a.args.c_str(), a.outcome.c_str()); });
        fprintf(stderr, "onair-server: MCP on stdio (transmit tools %s)\n", mcpTx ? "ON" : "off");
        FileBuf fb(proto);
        std::ostream os(&fb);
        // the codec plug-ins as in the other modes (an accepted one copied in while it runs is found within 10 s); runStdio owns this thread
        std::mutex tickMu;
        std::condition_variable tickCv;
        bool stdinDone = false;
        std::thread codecTicker = dect2::namedThread("onair-codectick", [&] {
            std::unique_lock<std::mutex> lk(tickMu);
            while (!tickCv.wait_for(lk, std::chrono::seconds(1), [&stdinDone] { return stdinDone; })) host.codecTick(false);
        });
        dect2::mcp::runStdio(mcp, std::cin, os);
        { std::lock_guard<std::mutex> lk(tickMu); stdinDone = true; }
        tickCv.notify_one();
        codecTicker.join();
        host.shutdown();
        return 0;
    }
    ServerHost host(cfg);
    host.init();
    const bool integrationsOn = startIntegrations(host, path, cfg);
    dect2::RemoteApiServer server(host);
    if (!server.configure(api)) {
        fprintf(stderr, "onair-server: %s\n", server.status().lastError.c_str());
        return 1;
    }
    const dect2::RemoteApiConfig live = server.config();
    const char* scheme = server.status().tls ? "https" : "http";
    if (api.lan) {
        printf("onair-server: listening on all interfaces, port %d. Open %s://<this computer>:%d/?token=<token from %s>\n", live.port, scheme, live.port, path.c_str());
        if (!server.status().tls) fprintf(stderr, "onair-server: no TLS: the token and the page travel unencrypted. Use it on a network you trust, or set tls_cert / tls_key (or a reverse proxy).\n");
    } else {
        printf("onair-server: listening on this computer only: %s://127.0.0.1:%d/ (use --lan to let other computers in)\n", scheme, live.port);
    }
    if (share) {
        dect2::ShareConfig sc;
        sc.on = true; sc.port = sharePort; sc.lan = api.lan; sc.allowControl = false;
        dect2::ShareServer::get().configure(sc);
        const dect2::ShareStatus ss = dect2::ShareServer::get().status();
        if (!ss.listening) fprintf(stderr, "onair-server: rtl_tcp share: %s\n", ss.lastError.c_str());
        else {
            printf("onair-server: sharing the samples as rtl_tcp on port %d (%s; no password)\n", sharePort, api.lan ? "whole network" : "this computer only");
            printf("onair-server: add it in another OnAir SDR (or SDR++, SDR#) as an rtl_tcp radio: <this computer>:%d (port %d is the web page, not rtl_tcp)\n", sharePort, live.port);
        }
    } else {
        printf("onair-server: to use this radio from another computer as an rtl_tcp radio, start with --share-rtltcp (port %d); port %d is only the web page and remote control\n", sharePort, live.port);
    }
    dect2::mcp::Options mcpOpt;
    mcpOpt.allowTx = mcpTx;
    mcpOpt.serverVersion = ONAIR_SERVER_VERSION;
    dect2::mcp::Server mcpServer(host, &host.engine(), mcpOpt);
    dect2::mcp::McpHttpHost mcpHost(mcpServer);
    dect2::RemoteApiServer mcpApi(mcpHost);
    if (mcpHttp) {
        mcpServer.setActivitySink([](const dect2::mcp::Activity& a) { printf("onair-server: mcp %s %s -> %s\n", a.tool.c_str(), a.args.c_str(), a.outcome.c_str()); });
        dect2::RemoteApiConfig mc;
        mc.on = true;
        mc.port = mcpPort;
        mc.lan = mcpLan;
        mc.token = mcpToken;
        mc.requireTokenLocal = mcpToken.size() >= 16;
        mc.ratePerSec = 10; mc.rateBurst = 20;
        mc.tlsCert = api.tlsCert; mc.tlsKey = api.tlsKey;
        if (mcpLan && mcpToken.size() < 16) { fprintf(stderr, "onair-server: --mcp-lan needs --mcp-token (16 characters or more)\n"); return 2; }
        if (!mcpApi.configure(mc)) fprintf(stderr, "onair-server: MCP: %s\n", mcpApi.status().lastError.c_str());
        else printf("onair-server: MCP over HTTP on %s://%s:%d/mcp (%s%s; transmit tools %s). Setup: docs/MCP.md\n", mcpApi.status().tls ? "https" : "http", mcpLan ? "<this computer>" : "127.0.0.1",
                    mcpApi.config().port, mcpLan ? "whole network" : "this computer only", mcpToken.size() >= 16 ? ", token required" : ", no token", mcpTx ? "ON" : "off");
    }
    // OnAir Web 3.9: the whole receiver in a browser at /app (app=0 turns it off). It lives on the web server, so app on means web on.
    std::unique_ptr<onair_app::WebApp> app;
    if (cfg.flag("app", true)) {
        webCfg.on = true;
        onair_app::AppOptions ao;
        ao.root = cfg.get("app_root");
        if (ao.root.empty()) {
            std::error_code ec;
            const std::filesystem::path exe = std::filesystem::absolute(argv[0], ec).parent_path();
            for (const auto& p : {exe / "web" / "onair-app", exe / ".." / "share" / "onair" / "web" / "onair-app", exe / ".." / "web" / "onair-app", exe / ".." / "Resources" / "web" / "onair-app",
                                  exe / ".." / ".." / "web" / "onair-app"})
                if (std::filesystem::is_regular_file(p / "index.html", ec)) { ao.root = p.string(); break; }
        }
        ao.name = webCfg.name;
        ao.version = ONAIR_SERVER_VERSION;
        ao.tlsAvailable = !webCfg.server.tlsCert.empty();
        app.reset(new onair_app::WebApp(host, cfg, ao));
        webCfg.server.app = app.get();
        webCfg.server.appHome = cfg.flag("app_home", true);
    }
    std::unique_ptr<onair_web::WebHub> hub;
    std::unique_ptr<onair_web::WebServer> web;
    std::unique_ptr<onair_web::DirectoryHeartbeat> directory;   // OnAir Web directory (off unless web_directory=1 and confirmed)
    std::unique_ptr<onair_web::RelayClient> relay;              // OnAir Web relay (off unless web_relay=1): a public address with no port forwarding
    if (webCfg.on && webCfg.server.webRoot.empty()) {
        // the browser UI's files: beside the program (web/onair-web), or where a package puts them (../share/onair/web/onair-web; macOS app: ../Resources/web/onair-web)
        std::error_code ec;
        const std::filesystem::path exe = std::filesystem::absolute(argv[0], ec).parent_path();
        for (const auto& p : {exe / "web" / "onair-web", exe / ".." / "share" / "onair" / "web" / "onair-web", exe / ".." / "web" / "onair-web", exe / ".." / "Resources" / "web" / "onair-web"})
            if (std::filesystem::is_regular_file(p / "index.html", ec)) { webCfg.server.webRoot = p.string(); break; }
    }
    if (webCfg.on) {
        hub.reset(new onair_web::WebHub);
        hub->setLimits(webCfg.limits);
        hub->policy().load(cfg);
        if (app) {   // visitors (public access) see a mode's results only when the hub's policy allows that kind (voice and pager modes need the legal notice)
            onair_web::WebHub* h = hub.get();
            app->setPublicModeAllowed([h](const std::string& id) { std::lock_guard<std::mutex> g(h->policyMutex()); return h->policy().decoderAllowed(id); });
        }
        { std::vector<std::string> rw; hub->ranges().load(cfg, &rw); webCfg.warnings.insert(webCfg.warnings.end(), rw.begin(), rw.end()); }
        hub->setLogIp(webCfg.logIp);
        hub->setServerInfo(webCfg.name, webCfg.location, webCfg.antenna);
        hub->setLog([](const std::string& l) { printf("onair-server: %s\n", l.c_str()); });
        hub->setReceiverControl([&host](std::string& e) { return host.start(-1, e) || e == "already running"; }, [&host] { return host.lastError(); });   // Play on a stopped receiver starts it (#496)
        hub->registerDecoder(onair_web::DecoderFactory{"host", "This server's receiver (its mode's results)", 0, false,
                                                       [&host](double) { return std::unique_ptr<onair_web::WebDecoder>(new HostDecoder(host)); }});
        onair_web::registerWebDecoders(*hub);   // ADS-B, AIS, APRS, FT8 / FT4 / WSPR, SSTV, fax, Meteor, RDS, CW, RTTY (server/web/web_decoders.h)
        hub->start();
        host.setWebHub(hub.get());
        web.reset(new onair_web::WebServer(*hub));
        web->setOnChange([&host, &hub](const onair_web::WebPolicy& p, const std::vector<onair_web::InviteToken>& inv) {
            host.editConfig([&](ConfigFile& c) { onair_web::saveWebState(c, p, inv); hub->ranges().save(c); });   // called with the policy mutex held: the ranges are safe to read
        });
        for (const auto& w : webCfg.warnings) fprintf(stderr, "onair-server: %s\n", w.c_str());
        if (!web->start(webCfg.server)) {
            fprintf(stderr, "onair-server: OnAir Web: %s\n", web->status().lastError.c_str());
            host.setWebHub(nullptr);
            web.reset();
            hub->stop();
            hub.reset();
        } else {
            const auto st = web->status();
            printf("onair-server: OnAir Web on %s://%s:%d/ (%s access, at most %d listeners)\n", st.tls ? "https" : "http", webCfg.server.bind.c_str(), st.port,
                   onair_web::authModeName(webCfg.server.auth.mode), webCfg.limits.maxUsers);
            if (app) {
                const onair_app::AccessConfig ac = app->sessions().config();
                printf("onair-server: the browser app is at %s://%s:%d/app/ (%s; %s%s)\n", st.tls ? "https" : "http", webCfg.server.bind == "0.0.0.0" ? "<this computer>" : webCfg.server.bind.c_str(), st.port,
                       ac.passwordHash.empty() ? "no password yet: set one from this computer or the LAN, or start with --app-password" : "password set",
                       ac.publicView ? "public: anyone may watch" : "private", ac.publicTune ? ", visitors may tune" : "");
                if (ac.passwordHash.empty() && webCfg.relay.on) fprintf(stderr, "onair-server: the relay is on but the browser app has no password: nobody from the internet can log in until one is set\n");
            }
            if (webCfg.relay.on) {
                webCfg.relay.localPort = st.port;
                webCfg.relay.version = ONAIR_SERVER_VERSION;
                webCfg.relay.statusFile = (std::filesystem::path(path).parent_path() / "web_relay_status.json").string();
                relay.reset(onair_web::makeRelayClient());
                std::string rerr;
                if (!relay->start(webCfg.relay, rerr)) {
                    fprintf(stderr, "onair-server: relay: %s\n", rerr.c_str());
                    printf("web_relay_error=%s\n", rerr.c_str());
                    relay.reset();
                } else printf("onair-server: relay: connecting to %s (status in web_relay_status.json)\n", webCfg.relay.url.c_str());
            }
            if (webCfg.directory.on) {
                directory.reset(onair_web::makeDirectoryHeartbeat());
                std::string derr;
                onair_web::WebHub* h = hub.get();
                if (!directory->start(webCfg.directory, [h] { return h->infoJson(); }, derr)) {
                    fprintf(stderr, "onair-server: %s\n", derr.c_str());
                    directory.reset();
                }
            }
        }
    }
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    dect2::crash::startupDone();
    while (!gQuit) {
        host.supervise(path);
        if (hub) hub->tick();   // OnAir Web: time limits, idle listeners, CPU and bandwidth budgets
        if (app) app->tick(onair_web::wallSeconds());   // login sessions expire
        for (int i = 0; i < 10 && !gQuit; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    printf("onair-server: stopping\n");
    mcpApi.configure(dect2::RemoteApiConfig{});
    if (relay) relay->stop();
    if (directory) directory->stop();
    if (web) web->stop();
    host.setWebHub(nullptr);
    if (hub) hub->stop();
    if (integrationsOn) { dect2::automation::global().setPublisher(nullptr, 0); dect2::integrations::global().stop(); }
    host.supervise(path);
    host.shutdown();   // the receiver stops; the saved "autostart" keeps what the user last chose, so a restart brings it back
    dect2::ShareServer::get().configure(dect2::ShareConfig{});
    return 0;
}
