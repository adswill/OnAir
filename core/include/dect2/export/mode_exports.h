// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Per-mode export builders (4.8): what a mode's panel holds, as the tables and geo points the shared writers in exporters.h turn into
// CSV, KML or GPX text. Pure functions: the same input is the same output, no UI, no files, no clock.
#pragma once
#include "dect2/aero/aero_tel.h"
#include "dect2/ais/ais_tel.h"
#include "dect2/ale/ale_tel.h"
#include "dect2/asterix/asterix_engine.h"
#include "dect2/bgan/bgan_tel.h"
#include "dect2/export/exporters.h"
#include "dect2/hfbeacon/hfbeacon_list.h"
#include "dect2/hfbeacon/hfbeacon_tel.h"
#include "dect2/iridium/iridium_tel.h"
#include "dect2/kaws/kaws_tel.h"
#include "dect2/rid/rid_tel.h"
#include "dect2/sonde/sonde_tel.h"
#include "dect2/vdl4/vdl4_tel.h"
#include "dect2/x40/x40_tel.h"
#include <string>
#include <vector>

namespace dect2::xport {

struct GeoSet { std::vector<GeoPoint> points; std::vector<GeoTrack> tracks; };

// AIS: every vessel with a position as a point, every vessel with at least two track points as a line (named MMSI and ship name)
GeoSet aisGeo(const std::vector<AisVessel>& v);
// Inmarsat Aero: every aircraft with a position (its last ADS-C or text report) as a point, named by registration or AES address
GeoSet aeroGeo(const std::vector<AeroAircraft>& a);
// VDL Mode 4: every aircraft with a position as a point, every track with at least two points as a line
GeoSet vdl4Geo(const std::vector<Vdl4Aircraft>& a);
// Iridium ring alerts: each alert with a position (the satellite or the beam centre, as the frame carries it) as a point
GeoSet iridiumGeo(const std::vector<IridiumRingAlert>& r);
// Drone Remote ID: the drone's position (name: serial, session ID or address), its operator's position, and the drone's trail as a line
GeoSet ridGeo(const std::vector<RidDrone>& d);
Table ridTable(const std::vector<RidDrone>& d);
// ASTERIX: the track table (tracks with a position also as points) and the per-source record summary
Table asterixTable(const std::vector<AsterixTrack>& t);
Table asterixSourcesTable(const std::vector<AsterixSource>& s);
GeoSet asterixGeo(const std::vector<AsterixTrack>& t);
// Radiosonde: the track points of one flight
Table sondeTrackTable(const SondeInfo& s);
// Inmarsat BGAN: the forward carriers and what they announce; the signalling (network, satellites, spot beams, log) as text
Table bganTable(const std::vector<BganCarrierRow>& rows);
std::string bganText(const BganTelemetry& t);
// HF ALE: the call and sounding log, the stations heard
Table aleEventsTable(const std::vector<AleEvent>& e);
Table aleStationsTable(const std::vector<AleStation>& s);
// HF beacons: every beacon of the list with its state, and the 24 h history of one beacon
Table hfbBeaconTable(const std::vector<hfb::Beacon>& list, const std::vector<HfbState>& st);
Table hfbHistoryTable(const hfb::Beacon& b, const std::vector<HfbHistPt>& h);
// x40 meters (every logger mode): the decoded rows, oldest first
Table x40Table(const std::vector<X40Row>& rows);
// KAWS: the chat log as plain text, oldest first
std::string kawsChatText(const std::vector<KawsChat>& chats);

}  // namespace dect2::xport
