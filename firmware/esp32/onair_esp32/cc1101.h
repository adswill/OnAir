// TI CC1101 sub-GHz transceiver driver for the OnAir ESP32 firmware. Written from the TI CC1101 datasheet (SWRS061): register map, command strobes,
// the frequency / data rate / bandwidth / deviation formulas. No third-party library code is copied. Licence: GPL-3.0-or-later.
// NOT TESTED ON HARDWARE. The register arithmetic (the cc1101calc namespace) uses no Arduino API.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <math.h>

namespace cc1101calc {
constexpr double kXosc = 26000000.0;   // crystal, Hz

// true when the chip can tune there: 300-348, 387-464 and 779-928 MHz (hardware limit only, not a regulatory check)
inline bool freqInBands(uint32_t khz) { return (khz >= 300000 && khz <= 348000) || (khz >= 387000 && khz <= 464000) || (khz >= 779000 && khz <= 928000); }
// FREQ2..0 = f * 2^16 / fxosc
inline uint32_t freqWord(uint32_t khz) { return (uint32_t)(((uint64_t)khz * 1000ull * 65536ull + 13000000ull) / 26000000ull); }
// MDMCFG4[3:0] (DRATE_E) and MDMCFG3 (DRATE_M): R = (256 + M) * 2^E / 2^28 * fxosc
inline void dataRate(uint32_t bps, uint8_t& e, uint8_t& m) {
    if (bps < 100) bps = 100;
    if (bps > 500000) bps = 500000;
    int ee = (int)floor(log2((double)bps * 1048576.0 / kXosc));
    if (ee < 0) ee = 0;
    if (ee > 15) ee = 15;
    int mm = (int)floor((double)bps * 268435456.0 / (kXosc * (double)(1 << ee)) - 256.0 + 0.5);
    if (mm > 255) { mm = 0; ee++; }
    if (mm < 0) mm = 0;
    if (ee > 15) { ee = 15; mm = 255; }
    e = (uint8_t)ee; m = (uint8_t)mm;
}
// MDMCFG4[7:4] = CHANBW_E << 2 | CHANBW_M: BW = fxosc / (8 * (4 + M) * 2^E); the nearest setting to the requested kHz
inline uint8_t rxBandwidth(uint32_t khz) {
    double best = 1e18; uint8_t code = 0xF;
    for (int e = 0; e < 4; e++) for (int m = 0; m < 4; m++) {
        const double bw = kXosc / (8.0 * (4 + m) * (double)(1 << e)) / 1000.0;
        const double d = fabs(bw - (double)khz);
        if (d < best) { best = d; code = (uint8_t)((e << 2) | m); }
    }
    return code;
}
// DEVIATN = DEVIATION_E << 4 | DEVIATION_M: dev = fxosc / 2^17 * (8 + M) * 2^E; the nearest setting to the requested Hz
inline uint8_t deviation(uint32_t hz) {
    double best = 1e18; uint8_t code = 0x47;
    for (int e = 0; e < 8; e++) for (int m = 0; m < 8; m++) {
        const double dv = kXosc / 131072.0 * (8 + m) * (double)(1 << e);
        const double d = fabs(dv - (double)hz);
        if (d < best) { best = d; code = (uint8_t)((e << 4) | m); }
    }
    return code;
}
// RSSI register to dBm (datasheet 17.3, RSSI offset 74)
inline int rssiDbm(uint8_t r) { const int v = r >= 128 ? (int)r - 256 : (int)r; return v / 2 - 74; }
// MDMCFG2 MOD_FORMAT for the wire modulation (0 2-FSK, 1 GFSK, 2 OOK/ASK, 3 4-FSK)
inline uint8_t modFormat(uint8_t mod) { return mod == 1 ? 1 : mod == 2 ? 3 : mod == 3 ? 4 : 0; }
// output power steps (wire index 0..7: about -30, -20, -15, -10, 0, +5, +7, +10 dBm); PATABLE bytes for the 433 MHz band, approximate elsewhere
inline uint8_t paByte(uint8_t idx) { static const uint8_t t[8] = {0x12, 0x0E, 0x1D, 0x34, 0x60, 0x84, 0xC8, 0xC0}; return t[idx & 7]; }
} // namespace cc1101calc

#ifdef ARDUINO
#include <Arduino.h>
#include <SPI.h>
namespace cc1101 {
enum { IOCFG2 = 0x00, IOCFG1 = 0x01, IOCFG0 = 0x02, FIFOTHR = 0x03, SYNC1 = 0x04, SYNC0 = 0x05, PKTLEN = 0x06, PKTCTRL1 = 0x07, PKTCTRL0 = 0x08, ADDR = 0x09,
       CHANNR = 0x0A, FSCTRL1 = 0x0B, FSCTRL0 = 0x0C, FREQ2 = 0x0D, FREQ1 = 0x0E, FREQ0 = 0x0F, MDMCFG4 = 0x10, MDMCFG3 = 0x11, MDMCFG2 = 0x12,
       MDMCFG1 = 0x13, MDMCFG0 = 0x14, DEVIATN = 0x15, MCSM2 = 0x16, MCSM1 = 0x17, MCSM0 = 0x18, FOCCFG = 0x19, BSCFG = 0x1A, AGCCTRL2 = 0x1B,
       AGCCTRL1 = 0x1C, AGCCTRL0 = 0x1D, FREND1 = 0x21, FREND0 = 0x22, FSCAL3 = 0x23, FSCAL2 = 0x24, FSCAL1 = 0x25, FSCAL0 = 0x26,
       FSTEST = 0x29, TEST2 = 0x2C, TEST1 = 0x2D, TEST0 = 0x2E };
enum { SRES = 0x30, SCAL = 0x33, SRX = 0x34, STX = 0x35, SIDLE = 0x36, SFRX = 0x3A, SFTX = 0x3B, SNOP = 0x3D, PATABLE = 0x3E, FIFO = 0x3F };
enum { ST_PARTNUM = 0x30, ST_VERSION = 0x31, ST_LQI = 0x33, ST_RSSI = 0x34, ST_MARCSTATE = 0x35, ST_TXBYTES = 0x3A, ST_RXBYTES = 0x3B };   // read with the burst bit
constexpr uint8_t kRead = 0x80, kBurst = 0x40;

// parameters as they arrive on the wire (see onair_wire.h)
struct Cfg {
    uint32_t freqKhz = 433920; uint8_t mod = 0; uint32_t rate = 4800; uint16_t bwKhz = 100; uint32_t devHz = 0; uint8_t sync = 2; uint16_t syncWord = 0xD391;
    uint8_t pkt = 1; uint8_t len = 32; uint8_t crc = 1; uint8_t power = 4;
};

class Radio {
public:
    int pinCs = -1, pinGdo0 = -1, pinSw1 = -1, pinSw0 = -1;
    Cfg c;
    bool ok = false;
    static SPISettings& spiSet() { static SPISettings s(4000000, MSBFIRST, SPI_MODE0); return s; }
    uint8_t strobe(uint8_t s) { SPI.beginTransaction(spiSet()); digitalWrite(pinCs, LOW); wait(); const uint8_t st = SPI.transfer(s); digitalWrite(pinCs, HIGH); SPI.endTransaction(); return st; }
    void wr(uint8_t r, uint8_t v) { SPI.beginTransaction(spiSet()); digitalWrite(pinCs, LOW); wait(); SPI.transfer(r); SPI.transfer(v); digitalWrite(pinCs, HIGH); SPI.endTransaction(); }
    uint8_t rd(uint8_t r) { SPI.beginTransaction(spiSet()); digitalWrite(pinCs, LOW); wait(); SPI.transfer(r | kRead); const uint8_t v = SPI.transfer(0); digitalWrite(pinCs, HIGH); SPI.endTransaction(); return v; }
    uint8_t status(uint8_t r) { SPI.beginTransaction(spiSet()); digitalWrite(pinCs, LOW); wait(); SPI.transfer(r | kRead | kBurst); const uint8_t v = SPI.transfer(0); digitalWrite(pinCs, HIGH); SPI.endTransaction(); return v; }
    void burstRead(uint8_t r, uint8_t* o, size_t n) { SPI.beginTransaction(spiSet()); digitalWrite(pinCs, LOW); wait(); SPI.transfer(r | kRead | kBurst); for (size_t i = 0; i < n; i++) o[i] = SPI.transfer(0); digitalWrite(pinCs, HIGH); SPI.endTransaction(); }
    void burstWrite(uint8_t r, const uint8_t* d, size_t n) { SPI.beginTransaction(spiSet()); digitalWrite(pinCs, LOW); wait(); SPI.transfer(r | kBurst); for (size_t i = 0; i < n; i++) SPI.transfer(d[i]); digitalWrite(pinCs, HIGH); SPI.endTransaction(); }

    // reset, then check the part number / version registers (datasheet: PARTNUM 0x00, VERSION 0x04 or 0x14)
    bool begin() {
        pinMode(pinCs, OUTPUT); digitalWrite(pinCs, HIGH);
        if (pinGdo0 >= 0) pinMode(pinGdo0, INPUT);
        if (pinSw1 >= 0) { pinMode(pinSw1, OUTPUT); pinMode(pinSw0, OUTPUT); }
        digitalWrite(pinCs, LOW); delayMicroseconds(10); digitalWrite(pinCs, HIGH); delayMicroseconds(50);   // reset sequence (datasheet 19.1.2)
        strobe(SRES); delay(5);
        const uint8_t v = status(ST_VERSION);
        ok = status(ST_PARTNUM) == 0x00 && v != 0x00 && v != 0xFF;
        return ok;
    }
    // validates, then programs the registers; false on a parameter the chip cannot do
    bool apply() {
        using namespace cc1101calc;
        if (!freqInBands(c.freqKhz) || c.mod > 3 || c.pkt > 2 || c.rate < 100 || c.rate > 500000) return false;
        selectBand();
        strobe(SIDLE);
        wr(IOCFG2, 0x2E);                      // high impedance
        wr(IOCFG1, 0x2E);                      // SO is also GDO1: high impedance when CS is high, so the shared SPI bus keeps working
        wr(IOCFG0, c.pkt == 2 ? 0x0D : 0x06);  // serial data output (raw) / sync word seen until end of packet
        wr(FIFOTHR, 0x07);
        wr(SYNC1, c.syncWord >> 8); wr(SYNC0, c.syncWord & 0xFF);
        const uint8_t pktFormat = c.pkt == 2 ? 3 : 0;
        wr(PKTCTRL1, 0x04);                    // append RSSI + LQI/CRC status bytes
        wr(PKTCTRL0, (uint8_t)((pktFormat << 4) | (c.crc && c.pkt != 2 ? 0x04 : 0) | (c.pkt == 1 ? 1 : 0)));
        wr(PKTLEN, c.len ? c.len : 32);
        wr(FSCTRL1, 0x06); wr(FSCTRL0, 0x00);
        const uint32_t fw = freqWord(c.freqKhz);
        wr(FREQ2, (fw >> 16) & 0xFF); wr(FREQ1, (fw >> 8) & 0xFF); wr(FREQ0, fw & 0xFF);
        uint8_t e, m; dataRate(c.rate, e, m);
        wr(MDMCFG4, (uint8_t)((rxBandwidth(c.bwKhz) << 4) | e)); wr(MDMCFG3, m);
        const uint8_t syncMode = c.pkt == 2 || c.sync == 0 ? 0 : c.sync;   // 0 none, 1 15/16, 2 16/16, 3 30/32
        wr(MDMCFG2, (uint8_t)((modFormat(c.mod) << 4) | syncMode));
        wr(MDMCFG1, 0x22); wr(MDMCFG0, 0xF8);   // 4 preamble bytes, default channel spacing
        wr(DEVIATN, c.devHz ? deviation(c.devHz) : 0x47);
        wr(MCSM2, 0x07); wr(MCSM1, 0x3C); wr(MCSM0, 0x18);   // stay in RX after a packet, idle after TX, calibrate when going from idle
        wr(FOCCFG, 0x1D); wr(BSCFG, 0x1C); wr(AGCCTRL2, 0xC7); wr(AGCCTRL1, 0x00); wr(AGCCTRL0, 0xB0);
        wr(FREND1, 0xB6); wr(FREND0, c.mod == 2 ? 0x11 : 0x10);
        wr(FSCAL3, 0xEA); wr(FSCAL2, 0x2A); wr(FSCAL1, 0x00); wr(FSCAL0, 0x1F);
        wr(FSTEST, 0x59); wr(TEST2, 0x81); wr(TEST1, 0x35); wr(TEST0, 0x0B);
        uint8_t pa[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        if (c.mod == 2) { pa[0] = 0; pa[1] = paByte(c.power); } else pa[0] = paByte(c.power);   // OOK/ASK keys between PATABLE[0] (off) and [1]
        burstWrite(PATABLE, pa, 8);
        strobe(SFRX); strobe(SFTX);
        return true;
    }
    void selectBand() {
        if (pinSw1 < 0) return;
        const bool low = c.freqKhz <= 348000, mid = c.freqKhz >= 387000 && c.freqKhz <= 464000;
        digitalWrite(pinSw1, (low || mid) ? HIGH : LOW);
        digitalWrite(pinSw0, (low && !mid) ? LOW : HIGH);
    }
    void startRx() { strobe(SIDLE); strobe(SFRX); strobe(SRX); }
    void stop() { strobe(SIDLE); }
    // one packet from the FIFO when a whole one is waiting; returns payload length (data only), -1 for nothing yet
    int readPacket(uint8_t* data, size_t cap, int& rssi, uint8_t& lqi, bool& crcOk) {
        uint8_t n = status(ST_RXBYTES);
        if (n & 0x80) { strobe(SIDLE); strobe(SFRX); strobe(SRX); return -1; }   // FIFO overflow
        n &= 0x7F;
        if (n < 3) return -1;
        if (pinGdo0 >= 0 && digitalRead(pinGdo0)) return -1;                       // the packet is still arriving
        if ((status(ST_RXBYTES) & 0x7F) != n) return -1;                           // the count was still moving (datasheet errata: read twice)
        uint8_t buf[64]; const size_t take = n > sizeof buf ? sizeof buf : n;
        burstRead(FIFO, buf, take);
        if (take < n) { strobe(SIDLE); strobe(SFRX); strobe(SRX); return -1; }
        size_t off = 0, dl = n - 2;
        if (c.pkt == 1) { off = 1; dl = n - 3; }                                    // first byte is the length
        if (n < off + 2 || dl > cap) { return -1; }
        for (size_t i = 0; i < dl; i++) data[i] = buf[off + i];
        rssi = cc1101calc::rssiDbm(buf[n - 2]); lqi = buf[n - 1] & 0x7F; crcOk = (buf[n - 1] & 0x80) != 0 || !c.crc;
        return (int)dl;
    }
    // sends one packet and goes back to idle; res 0 sent, 2 error
    uint8_t send(const uint8_t* d, size_t n) {
        if (c.pkt == 2 || n == 0 || n > 60) return 2;
        strobe(SIDLE); strobe(SFTX);
        if (c.pkt == 1) { SPI.beginTransaction(spiSet()); digitalWrite(pinCs, LOW); wait(); SPI.transfer(FIFO | kBurst); SPI.transfer((uint8_t)n); for (size_t i = 0; i < n; i++) SPI.transfer(d[i]); digitalWrite(pinCs, HIGH); SPI.endTransaction(); }
        else { wr(PKTLEN, (uint8_t)n); burstWrite(FIFO, d, n); }
        strobe(STX);
        const uint32_t t0 = millis();
        while (status(ST_TXBYTES) & 0x7F) { if (millis() - t0 > 500) { strobe(SIDLE); strobe(SFTX); return 2; } delay(1); }
        strobe(SIDLE);
        if (c.pkt == 0) wr(PKTLEN, c.len ? c.len : 32);
        return 0;
    }
private:
    void wait() { delayMicroseconds(2); }
};
} // namespace cc1101
#endif
