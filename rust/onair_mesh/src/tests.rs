// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

//! Unit tests of the mesh layers that do not need the C++ reference.
use crate::abi::S64;
use crate::{aprs, lorawan, meshcore, meshtastic, pb, tables};

#[test]
fn pb_fields() {
    // field 1 varint 150, field 2 string "ab", field 5 fixed32
    let b = [0x08, 0x96, 0x01, 0x12, 0x02, b'a', b'b', 0x2d, 1, 0, 0, 0];
    let mut r = pb::Reader::new(&b);
    let f = r.next().unwrap();
    assert_eq!((f.num, f.wire, f.value), (1, 0, 150));
    assert_eq!(r.next().unwrap().data, b"ab");
    assert_eq!(r.next().unwrap().value, 1);
    assert!(r.next().is_none() && r.ok());
    let mut bad = pb::Reader::new(&[0x0b]);
    assert!(bad.next().is_none() && !bad.ok());
}

#[test]
fn text_message() {
    // Data: portnum 1, payload "hi"
    let plain = [0x08, 0x01, 0x12, 0x02, b'h', b'i'];
    let d = meshtastic::parse_data(&plain).unwrap();
    let c = meshtastic::Ctx { from: 0x1234abcd, to: 0xFFFF_FFFF, hop_start: 3, hop_limit: 2, packet_id: 7 };
    let o = meshtastic::decode_port(&d, &c);
    let m = o.message.unwrap();
    assert_eq!((m.text.as_bytes(), m.to.as_bytes(), m.hops), (&b"hi"[..], &b"^all"[..], 1));
    assert_eq!(o.detail.as_bytes(), b"hi");
    assert!(meshtastic::parse_data(&[0x10, 0x01]).is_none());
}

#[test]
fn keys() {
    let mut k = [0u8; 32];
    assert_eq!(tables::expand_psk(&[1], &mut k), Some(16));
    assert_eq!(k[15], tables::DEFAULT_PSK[15]);
    assert_eq!(tables::expand_psk(&[0; 33], &mut k), None);
    assert_eq!(tables::channel_hash(b"LongFast", &tables::DEFAULT_PSK), 0x08);
    assert_eq!(tables::hw_model_value(b"TBEAM"), 4);
}

#[test]
fn lorawan_frames() {
    // unconfirmed up, DevAddr 0x26011BDA (TTN), FCtrl 0x00, FCnt 1, FPort 1, payload 2 bytes, MIC
    let f = [0x40, 0xDA, 0x1B, 0x01, 0x26, 0x00, 0x01, 0x00, 0x01, 0xAA, 0xBB, 1, 2, 3, 4];
    let l = lorawan::decode(&f);
    assert_eq!((l.ok, l.fport, l.frm_len, l.fcnt, l.mic), (1, 1, 2, 1, 0x01020304));
    assert_eq!(l.network.as_bytes(), b"The Things Network");
    assert_eq!(l.detail.as_bytes(), b"FPort 1, 2 bytes encrypted, MIC 01020304");
    assert_eq!(lorawan::decode(&[0x01, 0, 0]).ok, 0);
    let mut jr = [0u8; 23];
    jr[0] = 0x00;
    assert_eq!(lorawan::decode(&jr).ok, 1);
}

#[test]
fn lora_aprs_and_meshcom() {
    let a = aprs::lora_aprs(b"<\xff\x01LY1TST-7>APLRT1,WIDE1-1:!5441.23N/02516.78E>test\n");
    assert_eq!((a.ok, a.src.as_bytes(), a.dest.as_bytes(), a.path.as_bytes()), (1, &b"LY1TST-7"[..], &b"APLRT1"[..], &b"WIDE1-1"[..]));
    assert!(a.info.as_bytes().starts_with(b"!5441"));
    assert_eq!(aprs::lora_aprs(b"xx").ok, 0);
    // ack frame
    let ack = [0x41, 1, 0, 0, 0, 0x83, 9, 0, 0, 0, 1, 0];
    let m = aprs::meshcom(&ack);
    assert_eq!((m.ok, m.hop_limit, m.packet_id), (1, 3, 1));
    assert_eq!(m.detail.as_bytes(), b"ack of 00000009");
}

#[test]
fn meshcore_header_and_group() {
    // flood GRP_TXT, no path, 4 payload bytes
    let p = [(5 << 2) | 1, 0, 0xAA, 1, 2, 3];
    let h = meshcore::parse_header(&p).unwrap();
    assert_eq!((h.kind, h.m, h.type_name.as_bytes(), h.via.as_bytes()), (5, 4, &b"GRP_TXT"[..], &b", direct from sender"[..]));
    let o = meshcore::decode(&h, &[], &p[2..], false);
    assert_eq!(o.need_crypto, 1);
    assert!(meshcore::parse_header(&[1, 0]).is_err());
    let mut plain = vec![1, 0, 0, 0, 0];
    plain.extend_from_slice(b"Bob: hello");
    let g = meshcore::group_plain(5, 2, b", 2 hops", &plain);
    assert_eq!((g.has_message, g.message.from.as_bytes(), g.message.text.as_bytes()), (1, &b"Bob"[..], &b"hello"[..]));
    let _ = S64::default();
}

#[test]
fn text_detail_cut_on_a_character() {
    // 79 ASCII letters then "ção": the 80-byte cut falls inside the 2-byte "ç", which must not be split
    let mut text = vec![b'a'; 79];
    text.extend_from_slice("ção".as_bytes());
    let mut plain = vec![0x08, 0x01, 0x12, text.len() as u8];
    plain.extend_from_slice(&text);
    let d = meshtastic::parse_data(&plain).unwrap();
    let c = meshtastic::Ctx { from: 1, to: 0xFFFF_FFFF, hop_start: 3, hop_limit: 3, packet_id: 1 };
    let o = meshtastic::decode_port(&d, &c);
    let mut want = vec![b'a'; 79];
    want.extend_from_slice(b"...");
    assert_eq!(o.detail.as_bytes(), &want[..]);
    assert!(std::str::from_utf8(o.detail.as_bytes()).is_ok());
}

#[test]
fn text_detail_cut_on_an_emoji() {
    // 78 ASCII letters then a 4-byte emoji: the cut at 80 falls inside it, so the emoji goes whole
    let mut text = vec![b'a'; 78];
    text.extend_from_slice("📡 ok".as_bytes());
    let mut plain = vec![0x08, 0x01, 0x12, text.len() as u8];
    plain.extend_from_slice(&text);
    let d = meshtastic::parse_data(&plain).unwrap();
    let c = meshtastic::Ctx { from: 1, to: 0xFFFF_FFFF, hop_start: 3, hop_limit: 3, packet_id: 1 };
    let o = meshtastic::decode_port(&d, &c);
    let mut want = vec![b'a'; 78];
    want.extend_from_slice(b"...");
    assert_eq!(o.detail.as_bytes(), &want[..]);
}

#[test]
fn waypoint_and_telemetry_variants() {
    // Data: portnum 8, Waypoint: id 42, latitude_i 546789000 (sfixed32), longitude_i 252791000, name "Camp", description "Water"
    let mut wp = vec![0x08u8, 0x2A, 0x15];
    wp.extend_from_slice(&546789000i32.to_le_bytes());
    wp.push(0x1D);
    wp.extend_from_slice(&252791000i32.to_le_bytes());
    wp.extend_from_slice(&[0x32, 4, b'C', b'a', b'm', b'p', 0x3A, 5, b'W', b'a', b't', b'e', b'r']);
    let mut plain = vec![0x08, 0x08, 0x12, wp.len() as u8];
    plain.extend_from_slice(&wp);
    let d = meshtastic::parse_data(&plain).unwrap();
    let c = meshtastic::Ctx { from: 1, to: 2, hop_start: 3, hop_limit: 3, packet_id: 1 };
    let o = meshtastic::decode_port(&d, &c);
    assert_eq!(o.detail.as_bytes(), b"waypoint 42 Camp: Water at 54.67890 25.27910");
    // Telemetry: air quality (oneof 4): pm25 12, pm10 30, co2 900
    let air = [0x10u8, 12, 0x18, 30, 0x68, 0x84, 0x07];
    let mut tel = vec![0x22, air.len() as u8];
    tel.extend_from_slice(&air);
    let mut plain = vec![0x08, 67, 0x12, tel.len() as u8];
    plain.extend_from_slice(&tel);
    let o = meshtastic::decode_port(&meshtastic::parse_data(&plain).unwrap(), &c);
    assert_eq!(o.detail.as_bytes(), b"air quality, PM2.5 12, PM10 30, CO2 900 ppm");
    // power (oneof 5): ch1 3.3 V, 120 mA
    let mut p = vec![0x0D];
    p.extend_from_slice(&3.3f32.to_le_bytes());
    p.push(0x15);
    p.extend_from_slice(&120.0f32.to_le_bytes());
    let mut tel = vec![0x2A, p.len() as u8];
    tel.extend_from_slice(&p);
    let mut plain = vec![0x08, 67, 0x12, tel.len() as u8];
    plain.extend_from_slice(&tel);
    let o = meshtastic::decode_port(&meshtastic::parse_data(&plain).unwrap(), &c);
    assert_eq!(o.detail.as_bytes(), b"power, ch1 3.30 V 120.0 mA");
}

#[test]
fn more_ports() {
    let c = meshtastic::Ctx { from: 1, to: 2, hop_start: 3, hop_limit: 3, packet_id: 1 };
    let pay = |port: u8, p: &[u8]| {
        let mut v = vec![0x08, port, 0x12, p.len() as u8];
        v.extend_from_slice(p);
        let o = meshtastic::decode_port(&meshtastic::parse_data(&v).unwrap(), &c);
        String::from_utf8_lossy(o.detail.as_bytes()).into_owned()
    };
    assert_eq!(pay(66, b"seq 12"), "range test: seq 12");
    assert_eq!(pay(11, b"Fire"), "ALERT: Fire");
    assert_eq!(pay(34, &[0x08, 12, 0x10, 5, 0x18, 100]), "paxcounter: wifi 12, ble 5, uptime 100 s");
    // heartbeat every 300 s from a secondary router
    assert_eq!(pay(65, &[0x08, 2, 0x22, 5, 0x08, 0xAC, 0x02, 0x10, 1]), "store and forward: router heartbeat, every 300 s, secondary");
    let mut m = vec![0x0A, 3, b'N', b'o', b'd', 0x2A, 3, b'2', b'.', b'6', 0x4D];
    m.extend_from_slice(&546789000i32.to_le_bytes());
    m.push(0x55);
    m.extend_from_slice(&252791000i32.to_le_bytes());
    m.extend_from_slice(&[0x68, 7]);
    assert_eq!(pay(73, &m), "map report: Nod, fw 2.6, 54.67890 25.27910, 7 nodes");
    // position with speed, track, HDOP
    let mut p = vec![0x0D];
    p.extend_from_slice(&546789000i32.to_le_bytes());
    p.push(0x15);
    p.extend_from_slice(&252791000i32.to_le_bytes());
    p.extend_from_slice(&[0x18, 100, 0x60, 150, 1, 0x78, 7, 0x80, 1, 0xC0, 0x84, 0x3D]);
    assert_eq!(pay(3, &p), "54.67890, 25.27910, 100 m, 7 m/s, track 10.0, HDOP 1.50");
}

#[test]
fn meshtastic_reaction_back_route_neighbours_and_licence() {
    let c = meshtastic::Ctx { from: 1, to: 2, hop_start: 3, hop_limit: 3, packet_id: 1 };
    // Text (portnum 1) with emoji (field 8, fixed32) = 1: a reaction
    let react = [0x08u8, 0x01, 0x12, 0x02, b'o', b'k', 0x45, 1, 0, 0, 0];
    let d = meshtastic::parse_data(&react).unwrap();
    assert_eq!(d.emoji, 1);
    assert_eq!(meshtastic::decode_port(&d, &c).detail.as_bytes(), b"reaction: ok");
    // Traceroute reply (portnum 70, request_id 1): route_back 0x11223344, 0xAABBCCDD and snr_back 20 (5.0 dB)
    let payload = [0x1Du8, 0x44, 0x33, 0x22, 0x11, 0x1D, 0xDD, 0xCC, 0xBB, 0xAA, 0x20, 20];
    let mut tr = vec![0x08u8, 70, 0x35, 1, 0, 0, 0, 0x12, payload.len() as u8];
    tr.extend_from_slice(&payload);
    let d = meshtastic::parse_data(&tr).unwrap();
    assert_eq!(
        meshtastic::decode_port(&d, &c).detail.as_bytes(),
        b"traceroute reply: !00000002 > !00000001, back !11223344 > !aabbccdd (SNR 5.0 dB)"
    );
    // Neighbour info: interval 300 s, five neighbours (none dropped after the fourth)
    let mut nb = vec![0x18u8, 0xAC, 0x02];
    for i in 1..=5u8 {
        nb.extend_from_slice(&[0x22, 7, 0x08, i, 0x15, 0, 0, 0, 0]);
    }
    let mut nbi = vec![0x08u8, 71, 0x12, nb.len() as u8];
    nbi.extend_from_slice(&nb);
    let d = meshtastic::parse_data(&nbi).unwrap();
    assert_eq!(
        meshtastic::decode_port(&d, &c).detail.as_bytes(),
        b"5 neighbors, every 300 s: !00000001 0.0 dB, !00000002 0.0 dB, !00000003 0.0 dB, !00000004 0.0 dB, !00000005 0.0 dB"
    );
    // NodeInfo with is_licensed (field 6) = 1
    let info = [0x08u8, 4, 0x12, 12, 0x12, 1, b'A', 0x1A, 1, b'B', 0x28, 0, 0x38, 0, 0x30, 1];
    let d = meshtastic::parse_data(&info).unwrap();
    assert!(meshtastic::decode_port(&d, &c).detail.as_bytes().ends_with(b", licensed"));
}

#[test]
fn environment_map_report_and_nodeinfo_fields() {
    let c = meshtastic::Ctx { from: 1, to: 2, hop_start: 3, hop_limit: 3, packet_id: 1 };
    let pay = |port: u8, p: &[u8]| {
        let mut v = vec![0x08, port, 0x12, p.len() as u8];
        v.extend_from_slice(p);
        meshtastic::decode_port(&meshtastic::parse_data(&v).unwrap(), &c)
    };
    // Environment (telemetry.proto EnvironmentMetrics, field 3): temperature 21.5, humidity 40, pressure 1013, then IAQ 50 (7), lux 120 (9),
    // wind direction 270 (13), wind speed 3.5 (14), gust 5.0 (16) and rain in the last hour 0.5 mm (19)
    let mut e = vec![0x0D];
    e.extend_from_slice(&21.5f32.to_le_bytes());
    e.push(0x15);
    e.extend_from_slice(&40.0f32.to_le_bytes());
    e.push(0x1D);
    e.extend_from_slice(&1013.0f32.to_le_bytes());
    e.extend_from_slice(&[0x38, 50, 0x4D]);
    e.extend_from_slice(&120.0f32.to_le_bytes());
    e.extend_from_slice(&[0x68, 0x8E, 0x02, 0x75]);
    e.extend_from_slice(&3.5f32.to_le_bytes());
    e.extend_from_slice(&[0x85, 0x01]);
    e.extend_from_slice(&5.0f32.to_le_bytes());
    e.extend_from_slice(&[0x9D, 0x01]);
    e.extend_from_slice(&0.5f32.to_le_bytes());
    let mut tel = vec![0x1A, e.len() as u8];
    tel.extend_from_slice(&e);
    assert_eq!(
        pay(67, &tel).detail.as_bytes(),
        b"environment 21.5 C, 40 %, 1013 hPa, IAQ 50, lux 120.0, wind dir 270 deg, wind 3.5 m/s, gust 5.0 m/s, rain 1h 0.5 mm"
    );
    // MapReport (mqtt.proto): name "Nod", role 2, hardware 4, region 6 (EU_868), preset 0 (LONG_FAST), altitude 120 m
    let m = [0x0A, 3, b'N', b'o', b'd', 0x18, 2, 0x20, 4, 0x30, 3, 0x38, 0, 0x58, 120];
    assert_eq!(
        pay(73, &m).detail.as_bytes(),
        b"map report: Nod, region EU_868, preset LONG_FAST, role ROUTER, hw TBEAM, alt 120 m"
    );
    // region 99 and preset 40 are not in config.proto: numbers only
    let m = [0x0A, 3, b'N', b'o', b'd', 0x30, 99, 0x38, 40];
    assert_eq!(pay(73, &m).detail.as_bytes(), b"map report: Nod, region REGION_99, preset PRESET_40");
    // NodeInfo: names, MAC address (field 4) and a 32 byte public key (field 8) 00..1f
    let mut info = vec![0x12, 1, b'A', 0x1A, 1, b'B', 0x22, 6, 1, 2, 3, 4, 5, 0xAB, 0x42, 32];
    info.extend(0u8..32);
    let key: &[u8] = b"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    let o = pay(4, &info);
    assert!(o.detail.as_bytes().ends_with(b", public key 000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f, MAC 01:02:03:04:05:ab"));
    assert_eq!(o.node.unwrap().public_key.as_bytes(), key);
fn meshcore_control_trace_anon_multipart_raw_advert_features() {
    // direct CONTROL discover request: 0x80 | reply-prefix bit, filter 0x04 (repeaters), tag 0x44332211
    let p = [(11 << 2) | 2, 0, 0x81, 0x04, 0x11, 0x22, 0x33, 0x44];
    let h = meshcore::parse_header(&p).unwrap();
    let o = meshcore::decode(&h, &[], &p[2..], false);
    assert_eq!(o.detail.as_bytes(), b"discover request, Repeater, tag 44332211, reply key prefix");
    // discover response: 0x90 | repeater, request SNR -12 (-3.00 dB), same tag, 8-byte key prefix
    let p = [(11 << 2) | 2, 0, 0x92, 0xF4, 0x11, 0x22, 0x33, 0x44, 1, 2, 3, 4, 5, 6, 7, 8];
    let h = meshcore::parse_header(&p).unwrap();
    let o = meshcore::decode(&h, &[], &p[2..], false);
    assert_eq!(o.detail.as_bytes(), b"discover response, Repeater, request SNR -3.00 dB, tag 44332211, key 0102030405060708");
    // direct TRACE: tag 1, auth 0, flags 0 (1-byte hashes), hops 0a 1b 2c; path SNRs 5.00 and -2.00 dB
    let p = [(9 << 2) | 2, 2, 20, 0xF8, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0x0a, 0x1b, 0x2c];
    let h = meshcore::parse_header(&p).unwrap();
    let o = meshcore::decode(&h, &p[2..4], &p[4..], false);
    assert_eq!(o.detail.as_bytes(), b"trace 00000001, 3 nodes: 0a,1b,2c, SNR 5.00 -2.00 dB");
    // direct ANON_REQ: dest hash 9c, sender key 10..2f (32 bytes), two MAC bytes
    let mut p = vec![(7 << 2) | 2, 0, 0x9c];
    p.extend(0x10u8..0x30);
    p.extend_from_slice(&[0, 0]);
    let h = meshcore::parse_header(&p).unwrap();
    let o = meshcore::decode(&h, &[], &p[2..], false);
    assert!(o.detail.as_bytes().starts_with(b"to 9c, sender key 101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f"));
    // MULTIPART: 2 more packets, inner ACK with CRC 0x12345678
    let p = [(10 << 2) | 2, 0, 0x23, 0x78, 0x56, 0x34, 0x12];
    let h = meshcore::parse_header(&p).unwrap();
    let o = meshcore::decode(&h, &[], &p[2..], false);
    assert_eq!(o.detail.as_bytes(), b"multipart, 2 more, inner ACK 12345678");
    // RAW_CUSTOM: four payload bytes shown as hex
    let p = [(15 << 2) | 2, 0, 0xde, 0xad, 0xbe, 0xef];
    let h = meshcore::parse_header(&p).unwrap();
    let o = meshcore::decode(&h, &[], &p[2..], false);
    assert_eq!(o.detail.as_bytes(), b"4 bytes: deadbeef");
    // ADVERT (flood-free direct, no location): app flags 0x61 = chat + feature1 + feature2, feature1 0x1234, feature2 0x0001
    let mut p = vec![(4 << 2) | 2, 0];
    p.extend(std::iter::repeat(0x55u8).take(32 + 4 + 64));
    p.extend_from_slice(&[0x61, 0x34, 0x12, 0x01, 0x00]);
    let h = meshcore::parse_header(&p).unwrap();
    let o = meshcore::decode(&h, &[], &p[2..], true);
    assert!(o.detail.as_bytes().starts_with(b"(no name), Chat, feat1 0x1234, feat2 0x0001, signature ok"));
}
