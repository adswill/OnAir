// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Per-mode export builders: see mode_exports.h.
#include "dect2/export/mode_exports.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dect2::xport {
namespace {

std::string n(double v, int dec) { return std::isfinite(v) ? numText(v, dec) : std::string(); }
std::string i(long long v) { return std::to_string(v); }
std::string yn(bool b) { return b ? "1" : "0"; }
bool known(double v) { return std::isfinite(v) && v > -999.0; }   // RID uses <= -1000 for unknown
std::string pad(unsigned v, int w) { std::string s = std::to_string(v); while ((int)s.size() < w) s.insert(s.begin(), '0'); return s; }

std::string ridId(const RidDrone& d) {
    if (!d.serial.empty()) return d.serial;
    if (!d.sessionId.empty()) return d.sessionId;
    if (!d.caaId.empty()) return d.caaId;
    return d.mac;
}

}  // namespace

GeoSet aisGeo(const std::vector<AisVessel>& v) {
    GeoSet g;
    for (const AisVessel& s : v) {
        const std::string nm = std::to_string(s.mmsi) + (s.name.empty() ? "" : " " + s.name);
        if (s.hasPos) {
            GeoPoint p; p.name = nm; p.lat = s.lat; p.lon = s.lon; p.time = s.lastUtc;
            p.desc = (s.sog >= 0 ? "SOG " + n(s.sog, 1) + " kn" : std::string()) + (s.cog >= 0 ? " COG " + n(s.cog, 0) : std::string());
            g.points.push_back(p);
        }
        if (s.track.size() >= 2) {
            GeoTrack t; t.name = nm;
            for (const AisTrackPoint& q : s.track) { GeoPoint p; p.lat = q.lat; p.lon = q.lon; t.pts.push_back(p); }
            g.tracks.push_back(std::move(t));
        }
    }
    return g;
}

GeoSet aeroGeo(const std::vector<AeroAircraft>& a) {
    GeoSet g;
    for (const AeroAircraft& c : a) {
        if (!c.hasPos) continue;
        GeoPoint p;
        char hex[12]; snprintf(hex, sizeof hex, "%06X", c.aesId);
        p.name = c.registration.empty() ? std::string(hex) : c.registration;
        p.desc = c.flight;
        p.lat = c.lat; p.lon = c.lon;
        if (c.hasAlt) { p.hasAlt = true; p.altM = c.altFt * 0.3048; }
        g.points.push_back(p);
    }
    return g;
}

GeoSet vdl4Geo(const std::vector<Vdl4Aircraft>& a) {
    GeoSet g;
    for (const Vdl4Aircraft& c : a) {
        char hex[12]; snprintf(hex, sizeof hex, "%06X", c.addr);
        if (c.hasPos) {
            GeoPoint p; p.name = hex; p.lat = c.lat; p.lon = c.lon;
            if (c.hasAlt) { p.hasAlt = true; p.altM = c.altFt * 0.3048; }
            g.points.push_back(p);
        }
        if (c.track.size() >= 2) {
            GeoTrack t; t.name = hex;
            for (const Vdl4TrackPoint& q : c.track) {
                GeoPoint p; p.lat = q.lat; p.lon = q.lon;
                if (q.altFt != 0) { p.hasAlt = true; p.altM = q.altFt * 0.3048; }
                t.pts.push_back(p);
            }
            g.tracks.push_back(std::move(t));
        }
    }
    return g;
}

GeoSet iridiumGeo(const std::vector<IridiumRingAlert>& r) {
    GeoSet g;
    for (const IridiumRingAlert& a : r) {
        if (!a.hasPos) continue;
        GeoPoint p;
        p.name = "sat " + std::to_string(a.sat) + " beam " + std::to_string(a.beam);
        p.desc = std::to_string(a.paged) + " paged";
        p.lat = a.lat; p.lon = a.lon;
        g.points.push_back(p);
    }
    return g;
}

GeoSet ridGeo(const std::vector<RidDrone>& d) {
    GeoSet g;
    for (const RidDrone& r : d) {
        const std::string id = ridId(r);
        if (r.hasPos) {
            GeoPoint p; p.name = id; p.lat = r.lat; p.lon = r.lon; p.time = (double)r.lastWall;
            if (known(r.altGeo)) { p.hasAlt = true; p.altM = r.altGeo; }
            p.desc = "operator " + (r.operatorId.empty() ? std::string("-") : r.operatorId) + (r.selfId.empty() ? "" : ", " + r.selfId);
            g.points.push_back(p);
        }
        if (r.hasOperator) {
            GeoPoint p; p.name = "operator of " + id; p.lat = r.opLat; p.lon = r.opLon;
            if (known(r.opAlt)) { p.hasAlt = true; p.altM = r.opAlt; }
            p.desc = r.operatorId;
            g.points.push_back(p);
        }
        if (r.track.size() >= 2) {
            GeoTrack t; t.name = id + " trail";
            for (const RidPoint& q : r.track) { GeoPoint p; p.lat = q.lat; p.lon = q.lon; if (known(q.alt)) { p.hasAlt = true; p.altM = q.alt; } t.pts.push_back(p); }
            g.tracks.push_back(std::move(t));
        }
    }
    return g;
}

Table ridTable(const std::vector<RidDrone>& d) {
    Table t;
    t.cols = {"address", "via", "serial", "session_id", "caa_id", "utm_id", "operator_id", "self_id", "ua_type", "lat", "lon", "alt_geo_m", "height_m", "speed_ms", "direction_deg",
              "operator_lat", "operator_lon", "rssi_db", "messages", "first_seen_unix", "last_seen_unix"};
    for (const RidDrone& r : d)
        t.add({r.mac, std::string(r.viaBle ? "BLE" : "") + (r.viaBle && r.viaWifi ? "+" : "") + (r.viaWifi ? "WiFi" : ""), r.serial, r.sessionId, r.caaId, r.utmId, r.operatorId, r.selfId,
               r.uaType >= 0 ? i(r.uaType) : "", r.hasPos ? n(r.lat, 6) : "", r.hasPos ? n(r.lon, 6) : "", known(r.altGeo) ? n(r.altGeo, 1) : "", known(r.height) ? n(r.height, 1) : "",
               r.speed >= 0 ? n(r.speed, 1) : "", r.direction >= 0 ? n(r.direction, 0) : "", r.hasOperator ? n(r.opLat, 6) : "", r.hasOperator ? n(r.opLon, 6) : "",
               r.rssi > -199 ? n(r.rssi, 0) : "", i((long long)r.messages), n(r.firstWall, 0), n(r.lastWall, 0)}, r.lastWall);
    return t;
}

Table asterixTable(const std::vector<AsterixTrack>& k) {
    Table t;
    t.cols = {"category", "sac", "sic", "track", "address", "callsign", "squawk", "flight_level", "alt_ft", "gs_kt", "course_deg", "vrate_fpm", "lat", "lon", "position_reported", "on_ground", "reports", "age_s"};
    for (const AsterixTrack& r : k)
        t.add({i(r.cat), i(r.sac), i(r.sic), r.trackNo >= 0 ? i(r.trackNo) : "", r.address >= 0 ? i(r.address) : "", r.callsign, r.squawk >= 0 ? pad((unsigned)r.squawk, 4) : "",
               r.hasLevel ? n(r.flightLevel, 0) : "", r.hasAltFt ? n(r.altFt, 0) : "", r.hasGs ? n(r.gsKt, 0) : "", r.hasTrack ? n(r.trackDeg, 1) : "", r.hasVrate ? n(r.vrateFpm, 0) : "",
               r.hasPos ? n(r.lat, 6) : "", r.hasPos ? n(r.lon, 6) : "", yn(r.posReported), yn(r.onGround), i(r.reports), n(r.ageS, 0)});
    return t;
}

Table asterixSourcesTable(const std::vector<AsterixSource>& s) {
    Table t;
    t.cols = {"sac", "sic", "cat021", "cat048", "cat062", "records", "last_s_ago"};
    for (const AsterixSource& r : s) t.add({i(r.sac), i(r.sic), i(r.perCat[0]), i(r.perCat[1]), i(r.perCat[2]), i(r.reports), n(r.ageS, 0)});
    return t;
}

GeoSet asterixGeo(const std::vector<AsterixTrack>& k) {
    GeoSet g;
    for (const AsterixTrack& r : k) {
        const std::string nm = !r.callsign.empty() ? r.callsign : r.trackNo >= 0 ? "track " + i(r.trackNo) : r.address >= 0 ? "address " + i(r.address) : "CAT " + i(r.cat);
        if (r.hasPos) {
            GeoPoint p; p.name = nm; p.lat = r.lat; p.lon = r.lon;
            if (r.hasAltFt) { p.hasAlt = true; p.altM = r.altFt * 0.3048; }
            else if (r.hasLevel) { p.hasAlt = true; p.altM = r.flightLevel * 30.48; }
            p.desc = "CAT " + i(r.cat) + (r.posReported ? "" : " (position worked out from range and azimuth)");
            g.points.push_back(p);
        }
        if (r.trail.size() >= 2) {
            GeoTrack tr; tr.name = nm + " trail";
            for (const auto& q : r.trail) { GeoPoint p; p.lat = q.first; p.lon = q.second; tr.pts.push_back(p); }
            g.tracks.push_back(std::move(tr));
        }
    }
    return g;
}

Table sondeTrackTable(const SondeInfo& s) {
    Table t;
    t.cols = {"serial", "time_utc", "lat", "lon", "alt_m"};
    for (const SondeTrackPoint& p : s.track)
        t.add({s.serial, p.unixT ? isoUtc((double)p.unixT) : "", n(p.lat, 6), n(p.lon, 6), n(p.altM, 1)}, (double)p.unixT);
    return t;
}

Table bganTable(const std::vector<BganCarrierRow>& rows) {
    static const char* state[] = {"seen", "frame sync", "decoded"};
    Table t;
    t.cols = {"freq_mhz", "bearer", "subtype", "kind", "state", "cn0_dbhz", "spot_beam", "beam_type", "satellite", "network", "load_percent"};
    for (const BganCarrierRow& r : rows)
        t.add({r.freqHz > 0 ? n(r.freqHz / 1e6, 4) : "", r.bearer, r.subtype, r.kind == 1 ? "BGAN" : r.kind == 2 ? "GMR-2 class" : "not identified", state[std::clamp(r.state, 0, 2)],
               r.cn0Dbhz > 0 ? n(r.cn0Dbhz, 1) : "", r.spotBeam >= 0 ? i(r.spotBeam) : "", r.beamType == 0 ? "global" : r.beamType == 1 ? "regional" : r.beamType == 2 ? "narrow" : "",
               r.satellite, r.plmn, r.load >= 0 ? n(r.load * 100, 0) : ""});
    return t;
}

std::string bganText(const BganTelemetry& t) {
    std::string o = "Inmarsat BGAN signalling\n";
    o += "Network: " + (t.network.empty() ? std::string("-") : t.network) + "\n";
    o += "Satellites: " + (t.satellites.empty() ? std::string("-") : t.satellites) + "\n";
    o += "Carriers: " + i(t.carriers) + ", bearers: " + i(t.bearers) + "\n";
    o += "\nSpot beams announced\n";
    for (const BganBeam& b : t.beams) o += "spot " + i(b.spot) + ": " + n(b.mhz, 4) + " MHz (" + b.bearer + ")\n";
    if (t.beams.empty()) o += "none\n";
    o += "\nLog (oldest first)\n";
    for (size_t k = t.log.size(); k-- > 0;) o += t.log[k] + "\n";
    return o;
}

Table aleEventsTable(const std::vector<AleEvent>& e) {
    Table t;
    t.cols = {"time_utc", "freq_mhz", "from", "to", "type", "answer_requested", "ber_percent", "snr_db", "tone_offset_hz", "words", "amd", "commands"};
    for (const AleEvent& r : e)
        t.add({isoUtc(r.utc), r.dialHz > 0 ? n(r.dialHz / 1e6, 4) : "", r.from, r.to, r.type, yn(r.tis), n(100 * r.ber, 1), n(r.snrDb, 0), n(r.cfoHz, 0), i(r.words), r.amd, r.cmd}, r.utc);
    return t;
}

Table aleStationsTable(const std::vector<AleStation>& s) {
    Table t;
    t.cols = {"address", "last_heard_utc", "freq_mhz", "count", "snr_db", "ber_percent", "last_type"};
    for (const AleStation& r : s) t.add({r.address, isoUtc(r.lastUtc), r.lastDialHz > 0 ? n(r.lastDialHz / 1e6, 4) : "", i(r.count), n(r.snrDb, 0), n(100 * r.ber, 1), r.lastType}, r.lastUtc);
    return t;
}

Table hfbBeaconTable(const std::vector<hfb::Beacon>& list, const std::vector<HfbState>& st) {
    Table t;
    t.cols = {"beacon", "khz", "kind", "mode", "heard", "last_heard_utc", "snr_db", "best_1h_db", "best_24h_db", "distance_km", "bearing_deg", "note"};
    for (size_t k = 0; k < list.size(); k++) {
        const hfb::Beacon& b = list[k];
        const HfbState blank;
        const HfbState& s = k < st.size() ? st[k] : blank;
        t.add({b.name, n(b.khz, 1), hfb::kindName(b.kind), b.mode, yn(s.heard), s.lastHeard > 0 ? isoUtc(s.lastHeard) : "", s.heard ? n(s.snr, 1) : "", n(s.best1h, 1), n(s.best24h, 1), n(s.distKm, 0),
               n(s.bearing, 0), s.note}, s.lastHeard);
    }
    return t;
}

Table hfbHistoryTable(const hfb::Beacon& b, const std::vector<HfbHistPt>& h) {
    Table t;
    t.cols = {"beacon", "khz", "time_utc", "heard", "snr_db"};
    for (const HfbHistPt& p : h) t.add({b.name, n(b.khz, 1), isoUtc(p.t), yn(p.heard != 0), p.heard ? n(p.snr, 1) : ""}, p.t);
    return t;
}

Table x40Table(const std::vector<X40Row>& rows) {
    Table t;
    t.cols = {"time_s", "kind", "id", "decoded", "level_db"};
    for (size_t k = rows.size(); k-- > 0;) t.add({n(rows[k].timeSec, 1), rows[k].kind, rows[k].id, rows[k].text, n(rows[k].levelDb, 0)});
    return t;
}

std::string kawsChatText(const std::vector<KawsChat>& chats) {
    std::string o;
    for (size_t k = chats.size(); k-- > 0;) {
        const KawsChat& c = chats[k];
        o += "[" + isoUtc(c.utc) + "] " + c.from + " > " + (c.to.empty() ? std::string("-") : c.to) + " (P" + i(c.profile) + ", " + n(c.snrDb, 0) + " dB): " + c.text + "\n";
    }
    return o;
}

}  // namespace dect2::xport
