// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Meshtastic and MeshCore packet layer (no radio): decoding of LoRa payloads with the published default keys and
// user-added keys, the LoRa settings of both protocols, and packet builders for the test signal.
#pragma once
#include "dect2/packet/packet_aprs.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dect2 {

enum class MeshProtocol { Meshtastic = 1, MeshCore = 2, LoraAprs = 3, MeshCom = 4, LoraWan = 5 };

// what the LoRa layer knows about a received payload
struct MeshRadioInfo {
    double freqHz = 0, bwHz = 0;
    int sf = 0, cr = 0;                 // cr: 5..8 for 4/5..4/8
    double snrDb = 0, levelDb = 0, timeSec = 0;
};

struct MeshPacketInfo {
    MeshProtocol protocol = MeshProtocol::Meshtastic;
    std::string type;                   // "TEXT_MESSAGE_APP", "POSITION_APP", ..., "ADVERT", "GRP_TXT", "TXT_MSG", ...
    std::string from, to;               // Meshtastic "!1a2b3c4d" / "^all"; MeshCore public-key prefix in hex
    uint32_t packetId = 0;
    int hopLimit = -1, hopStart = -1;
    std::string channel;                // channel name when known, else its hash in hex
    bool decrypted = false;
    std::string note;                   // why not decrypted, or a remark ("encrypted (direct)", "unknown channel 0x1f", "MAC mismatch")
    size_t size = 0;
    // added later (the fields above keep their meaning)
    std::string detail;                 // one short line about the content ("battery 87 %, 4.07 V", "repeater, 3 hops")
    int portnum = -1;                   // Meshtastic port number of the decoded Data
    int channelHash = -1;               // Meshtastic header channel byte, MeshCore group channel hash
    bool wantAck = false, viaMqtt = false;
    int nextHop = -1, relayNode = -1;   // Meshtastic: last byte of a node number (0 = none)
    int routeType = -1, payloadType = -1, payloadVersion = -1;   // MeshCore header fields
    int pathHashCount = -1, pathHashSize = 0;                    // MeshCore path of a flood or direct packet
    std::string path;                   // MeshCore path hashes in hex, comma separated
    // direct messages (mesh_dm.h)
    bool dm = false;                    // addressed to one node (Meshtastic: not broadcast; MeshCore: TXT_MSG / REQ / RESPONSE / PATH)
    bool pki = false;                   // Meshtastic 2.5+ public-key packet (channel byte 0, X25519 + AES-CCM)
    size_t payloadLen = 0;              // bytes after the header
    std::string srcHash, dstHash;       // MeshCore one byte source / destination hashes in hex
    std::string dmFor;                  // "encrypted for <node>" target when it could not be read
    std::string dmKey;                  // name of the user's key that decrypted it
};

struct MeshNodeUpdate {
    MeshProtocol protocol = MeshProtocol::Meshtastic;
    std::string nodeId, longName, shortName, hwModel, role;   // empty = not in this packet
    bool hasPosition = false;
    double lat = 0, lon = 0, altM = 0;
    double batteryPct = -1, voltage = -1;                       // -1 = not in this packet
    bool hasEnv = false;
    double tempC = 0, humidity = 0, pressureHpa = 0;
    // added later
    std::string publicKey;              // MeshCore: full public key in hex
    uint32_t positionTime = 0;          // unix time sent with the position (0 = none)
    double channelUtilPct = -1, airUtilTxPct = -1;    // -1 = not in this packet
    int64_t uptimeS = -1;   // a uint32 from the radio: long is 32 bit on Windows
    int sats = -1;
    bool signatureChecked = false, signatureOk = false;   // MeshCore adverts
};

struct MeshTextMessage {
    MeshProtocol protocol = MeshProtocol::Meshtastic;
    std::string channel, from, to, text;
    int hops = -1;
    // added later
    uint32_t packetId = 0, replyId = 0; // Meshtastic
    uint32_t senderTime = 0;            // MeshCore: the sender's timestamp
};

struct MeshDecodeResult {
    bool ok = false;                    // the packet was parsed (even if it could not be decrypted)
    MeshPacketInfo packet;
    std::vector<MeshNodeUpdate> nodes;
    std::vector<MeshTextMessage> messages;
    // added later: LoRa APRS and MeshCom carry APRS-style text
    bool hasAprs = false;
    std::string aprsSource, aprsDest, aprsPath;   // TNC2 header: "SRC>DEST,PATH"; MeshCom: source path (relays) and destination
    std::string aprsInfo;               // the APRS information field (MeshCom: type character + payload)
    aprs::Info aprs;                    // aprs::parse() of aprsInfo (type "" when it did not parse)
    int batteryPct = -1;                // MeshCom position "/B=" (battery, percent)
    std::string raw;                    // the payload as printable text (other bytes as \xNN)
    // added later: LoRaWAN (meshDecodeLorawan)
    bool hasLorawan = false;
    struct Lorawan {
        int mtype = -1;                 // MHDR MType: 0 join request, 1 join accept, 2 / 3 unconfirmed up / down, 4 / 5 confirmed up / down, 6 rejoin request, 7 proprietary
        int major = 0;
        bool uplink = true, confirmed = false;
        // data frames (FHDR)
        uint32_t devAddr = 0;
        int netIdType = -1;             // DevAddr type 0..7 (the prefix of leading ones); -1 no DevAddr
        uint32_t nwkId = 0;             // NwkID bits of the DevAddr (= the NetID's low bits)
        uint32_t netId = 0;             // types 0 - 2 only: the whole NetID (higher types keep part of it out of the DevAddr)
        std::string network;            // "The Things Network", "Helium", ...; "NetID 0x000005" when not in the table; "" no DevAddr
        bool adr = false, adrAckReq = false, ack = false, fpending = false, classB = false;
        int foptsLen = 0;
        uint16_t fcnt = 0;
        std::vector<std::string> macCommands;   // names of the MAC commands in FOpts ("LinkCheckReq", "DevStatusAns", ...)
        std::string macDetail;          // their values when short ("battery 79 %, margin 7 dB")
        int devStatusBattery = -1, devStatusMargin = 0;   // DevStatusAns (battery byte; -1 not in this frame)
        int fport = -1;                 // -1 no FPort (no FRMPayload)
        size_t frmLen = 0;              // encrypted FRMPayload bytes (never decrypted)
        uint32_t mic = 0;               // the 4 bytes in the order sent (first byte in the high bits), not checked: it needs the device's key
        // join request / rejoin request
        uint64_t joinEui = 0, devEui = 0;
        uint16_t devNonce = 0;          // rejoin: RJcount
        int rejoinType = -1;
        uint32_t rejoinNetId = 0;
        std::string vendor;             // DevEUI's OUI when in the short table
    } lorawan;
};

// Thread safety: decode* are const and may run while add* is called from another thread (the class locks internally).
class MeshProto {
public:
    MeshProto();                        // knows the published default keys (Meshtastic default channel, MeshCore Public)
    ~MeshProto();
    bool addMeshtasticChannel(const std::string& name, const std::string& base64Psk);      // false: bad key
    bool addMeshCoreChannel(const std::string& name, const std::string& secret);           // hex or base64; false: bad key
    MeshDecodeResult decodeMeshtastic(const uint8_t* payload, size_t n, const MeshRadioInfo& radio) const;
    MeshDecodeResult decodeMeshCore(const uint8_t* payload, size_t n, const MeshRadioInfo& radio) const;
    // added later
    void clearUserChannels();                                                              // drops the added channels, keeps the defaults
    std::vector<std::string> channelNames(MeshProtocol p) const;                           // known channels, defaults first
    // public keys learnt from NodeInfo / adverts (also fed by the tests); used only to read DMs with the user's own imported key
    void addMeshtasticNodeKey(uint32_t num, const uint8_t pub[32]) const;
    void addMeshCoreNodeKey(const uint8_t pub[32]) const;
private:
    bool decodeCoreDm(int kind, const uint8_t* pay, size_t m, MeshPacketInfo& pi, MeshDecodeResult& r) const;
    struct State;
    std::unique_ptr<State> s_;
};

// LoRa settings of the two protocols
struct MeshLoraSettings {
    std::string name;                   // preset name
    double freqHz = 0;                  // 0 = depends on the channel (Meshtastic slot)
    int sf = 11;
    double bwHz = 250000;
    int cr = 5;                         // 4/5
    int preamble = 16;
    uint8_t syncWord = 0x2B;
    bool ldro = false;                  // low data rate optimisation
};
bool meshtasticPreset(const std::string& preset, MeshLoraSettings& out);                 // "LongFast", "MediumFast", ...; false if unknown
double meshtasticSlotHz(const std::string& region, const std::string& preset);          // region "EU_868", "US", ...; 0 = unknown
MeshLoraSettings meshcoreDefaults(const std::string& region);                            // region "EU", "US"
// every Meshtastic region of the firmware (RadioInterface.cpp regions[]: "US", "EU_433", "EU_868", ..., "LORA_24") and the modem presets
std::vector<std::string> meshtasticRegions();
std::vector<std::string> meshtasticPresetNames();                                        // "LongFast", "LongSlow", ... (firmware order)
bool meshtasticRegionRange(const std::string& region, double& startHz, double& endHz);
// a preset in a region: its slot frequency and, in LORA_24 (wide LoRa), the 2.4 GHz bandwidths (812.5 / 1625 / 406.25 kHz)
bool meshtasticRegionPreset(const std::string& region, const std::string& preset, MeshLoraSettings& out);

// Packet builders for the test signal: the bytes the firmware puts on air (header + encrypted payload, without the LoRa CRC)
struct MeshtasticNode {
    uint32_t num = 0;
    std::string longName, shortName;
    int hwModel = 0;                    // mesh.proto HardwareModel value
    double lat = 0, lon = 0, altM = 0;
    int role = 0;                       // Config.DeviceConfig.Role value (0 CLIENT)
};
std::vector<uint8_t> meshtasticText(const MeshtasticNode& from, uint32_t to, uint32_t packetId, int hopLimit, int hopStart, const std::string& text);
std::vector<uint8_t> meshtasticNodeInfo(const MeshtasticNode& from, uint32_t packetId, int hopLimit, int hopStart);
std::vector<uint8_t> meshtasticPosition(const MeshtasticNode& from, uint32_t packetId, int hopLimit, int hopStart, uint32_t unixTime);
std::vector<uint8_t> meshtasticTelemetry(const MeshtasticNode& from, uint32_t packetId, int hopLimit, int hopStart, double batteryPct, double voltage,
                                         double channelUtil, double airUtilTx, uint32_t uptimeS);
struct MeshCoreNode {
    uint8_t seed = 1;                   // the node's (test) key pair is derived from this
    std::string name;
    double lat = 0, lon = 0;
    bool repeater = false;
};
std::vector<uint8_t> meshcoreAdvert(const MeshCoreNode& n, uint32_t unixTime);
std::vector<uint8_t> meshcorePublicText(const MeshCoreNode& from, uint32_t unixTime, const std::string& text, const std::vector<uint8_t>& path);

// ---- added later: more builders and helpers (the ones above are unchanged) ----
// Generic Meshtastic packet: header + AES-CTR(key, nonce) of the Data protobuf. key empty = not encrypted, 16 or 32 bytes.
std::vector<uint8_t> meshtasticRaw(uint32_t from, uint32_t to, uint32_t packetId, int hopLimit, int hopStart, bool wantAck,
                                   const std::string& channelName, const std::vector<uint8_t>& key, const std::vector<uint8_t>& dataProto);
std::vector<uint8_t> meshtasticData(int portnum, const std::vector<uint8_t>& payload, bool wantResponse = false, uint32_t dest = 0,
                                    uint32_t source = 0, uint32_t requestId = 0, uint32_t replyId = 0, uint32_t emoji = 0);   // Data protobuf
std::vector<uint8_t> meshtasticTextEx(const MeshtasticNode& from, uint32_t to, uint32_t packetId, int hopLimit, int hopStart, const std::string& text,
                                      uint32_t replyId, bool wantAck);
std::vector<uint8_t> meshtasticPositionEx(const MeshtasticNode& from, uint32_t packetId, int hopLimit, int hopStart, uint32_t unixTime, int precisionBits);
std::vector<uint8_t> meshtasticEnvTelemetry(const MeshtasticNode& from, uint32_t packetId, int hopLimit, int hopStart, double tempC, double humidity, double pressureHpa);
std::vector<uint8_t> meshtasticRoutingAck(const MeshtasticNode& from, uint32_t to, uint32_t packetId, int hopLimit, int hopStart, uint32_t requestId, int errorReason);
// route lists are node numbers; snr values are dB * 4 as the firmware stores them
std::vector<uint8_t> meshtasticTraceroute(const MeshtasticNode& from, uint32_t to, uint32_t packetId, int hopLimit, int hopStart, bool reply, uint32_t requestId,
                                          const std::vector<uint32_t>& route, const std::vector<int>& snrTowards,
                                          const std::vector<uint32_t>& routeBack, const std::vector<int>& snrBack);
struct MeshNeighbor { uint32_t node = 0; float snr = 0; };
std::vector<uint8_t> meshtasticNeighborInfo(const MeshtasticNode& from, uint32_t packetId, int hopLimit, int hopStart, uint32_t intervalS, const std::vector<MeshNeighbor>& n);

std::string meshtasticNodeIdString(uint32_t num);                        // "!1a2b3c4d"
std::string meshtasticHwModelName(int hw);                               // "TBEAM"; "HW_<n>" if unknown
int meshtasticHwModelValue(const std::string& name);                     // -1 if unknown
uint8_t meshtasticChannelHash(const std::string& name, const std::vector<uint8_t>& key);   // xor of the name bytes and of the key bytes
bool meshtasticExpandPsk(const std::vector<uint8_t>& psk, std::vector<uint8_t>& key);      // firmware rules for short keys; false: bad length
bool meshLoraLdro(int sf, double bwHz);                                  // low data rate optimisation as RadioLib decides (symbol time >= 16 ms)

// MeshCore
bool meshcoreNodeKeys(const MeshCoreNode& n, uint8_t seed[32], uint8_t pub[32]);                  // test key pair derived from the node's seed
std::vector<uint8_t> meshcoreGroupText(const uint8_t secret16[16], const MeshCoreNode& from, uint32_t unixTime, const std::string& text,
                                       const std::vector<uint8_t>& path);                         // any 16 byte channel secret
std::vector<uint8_t> meshcoreAck(uint32_t crc, const std::vector<uint8_t>& path);                 // flood ACK
const uint8_t* meshcorePublicSecret();                                                            // the 16 bytes of the Public channel

// ---- LoRa APRS (lora-aprs / CA2RXU iGate and tracker firmware) and MeshCom 4 (icssw.org) ----
// LoRa APRS: payload = "<" 0xFF 0x01 + a TNC2 text packet "SRC>DEST,PATH:info" (lora_utils.cpp of richonguzman/LoRa_APRS_iGate,
// encodeLoRaAPRS in MeshCom's aprs_functions.cpp). A trailing NUL, CR or LF is dropped.
// MeshCom: type byte ':' text, '!' position, '@' HEY, 'A' (0x41) ack; message id (4 bytes, little endian); flags/max hop byte;
// "SRCPATH>DEST" + type + payload + 0x00; hardware id; modulation (low nibble) | country << 4; 16-bit sum of all bytes so far (big
// endian); firmware version; last hardware; sub version; 0x7E (decodeAPRS / encodeAPRS in icssw-org/MeshCom-Firmware
// src/aprs_functions.cpp, MIT licence). An ack is 0x41, its own id (4), flags, the acknowledged id (4) and two more bytes (handleACK in
// lora_functions.cpp, ack_functions.h: byte 5 = 0x80 | hops, bytes 10-11 = 01 00).
MeshDecodeResult meshDecodeLoraAprs(const uint8_t* payload, size_t n);
MeshDecodeResult meshDecodeMeshCom(const uint8_t* payload, size_t n);
std::string meshPrintable(const uint8_t* p, size_t n);                    // printable ASCII kept, other bytes as \xNN

// LoRa settings of the two (preamble: RadioLib's default 8 for LoRa APRS; MeshCom LORA_PREAMBLE_LENGTH 32, 8 in the country profiles)
std::vector<MeshLoraSettings> loraAprsPresets();      // "LoRa APRS EU" 433.775, "LoRa APRS PL" 434.855 (SF9 4/7), "LoRa APRS UK" 439.9125, "LoRa APRS 915"
std::vector<MeshLoraSettings> meshcomPresets();       // "MeshCom EU" 433.175 SF11 250 kHz 4/6, UK, LA, 868, 915, VR2, 435, 436, 442 (country_profile.cpp)

// builders for the test signal
std::vector<uint8_t> loraAprsFrame(const std::string& tnc2);
struct MeshComFrame {
    char type = ':';                    // ':' text, '!' position, '@' HEY
    uint32_t msgId = 0;
    int maxHop = 5;                     // 0..15
    bool server = false, track = false, appOffline = false, mesh = true;
    std::string sourcePath;             // "A61MC-2" or, relayed, "A61MC-2,A61MC-1"
    std::string dest = "*";             // "*" all, a call or a group number
    std::string payload;                // after the type character
    uint8_t hw = 4, mod = 3, fw = 35, lastHw = 0x84;
    char subVersion = 'a';
};
std::vector<uint8_t> meshcomBuild(const MeshComFrame& f);

// ---- LoRaWAN (LoRa Alliance TS001 1.0.4 / 1.1, regional parameters RP002) ----
// Only the headers every gateway receives in the clear: MHDR, FHDR (DevAddr, FCtrl, FCnt, FOpts of 1.0.x), FPort, the length of the
// encrypted FRMPayload, the MIC; join requests: JoinEUI, DevEUI, DevNonce. Payloads are never decrypted (they need the device's keys).
// ok = false: not a LoRaWAN PHY payload (bad length, RFU bits set, unknown major version).
MeshDecodeResult meshDecodeLorawan(const uint8_t* payload, size_t n);
const char* lorawanMTypeName(int mtype);                                 // "Join request", "Unconfirmed up", ...
std::string lorawanMacName(uint8_t cid, bool uplink);                    // "LinkCheckReq"; "CID 0x42" if unknown; "proprietary 0x80"
std::string lorawanNetwork(uint32_t devAddr, int* type = nullptr, uint32_t* nwkId = nullptr, uint32_t* netId = nullptr);
const char* lorawanVendor(uint64_t eui);                                 // OUI of an EUI-64 (short table); "" if not in it
std::string lorawanEui(uint64_t eui);                                    // "70B3D57ED0012345" (most significant byte first)
std::string meshHexString(const uint8_t* p, size_t n);                   // "40 2B 1A 01 26"
// The channels the receiver searches: EU868 (region 0): 868.1, 868.3, 868.5 and 867.1 - 867.9 MHz; US915 (region 1): the 64 125 kHz
// uplink channels 902.3 + 0.2 n MHz; SF7 - SF12 (US: SF7 - SF10) at 125 kHz, 4/5, preamble 8, public sync word 0x34, LDRO from SF11.
std::vector<MeshLoraSettings> lorawanPresets(int region);

// builder for the test signal (any MIC: it is not checked)
struct LorawanTx {
    int mtype = 2;                      // 2 unconfirmed up, 4 confirmed up, 3 / 5 down, 7 proprietary
    uint32_t devAddr = 0;
    bool adr = false, adrAckReq = false, ack = false, fpending = false;
    uint16_t fcnt = 0;
    std::vector<uint8_t> fopts;         // MAC commands, at most 15 bytes
    int fport = -1;                     // -1: no FPort / FRMPayload
    std::vector<uint8_t> frm;           // stands for the encrypted payload
    uint32_t mic = 0;                   // first byte sent in the high bits
};
std::vector<uint8_t> lorawanBuild(const LorawanTx& t);
std::vector<uint8_t> lorawanJoinRequest(uint64_t joinEui, uint64_t devEui, uint16_t devNonce, uint32_t mic);

} // namespace dect2
