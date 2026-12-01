// USB vendor:product ids of every radio OnAir opens through libusb, for the browser build (WebUSB filters).
//
// Collected from the drivers' own source: core/src/source/usb_fd.cpp (the RTL-SDR list is librtlsdr's known_devices, and the
// HackRF, Airspy, Airspy HF+ and SDRplay / Mirics ids), usb_diag.cpp (bladeRF, LimeSDR), rx888_usb.h (RX-888 MkII),
// icom_r8600.h (Icom IC-R8600 IQ) and hackrf_usb.cpp. Keep this table in step with those files when a driver adds an id.
//
// Not listed, on purpose: radios that OnAir opens through a vendor library, not libusb directly, and whose ids this tree does
// not carry (Fobos SDR, HydraSDR beyond the Airspy id it shares, FUNcube). PlutoSDR, USRP and the other SoapySDR / UHD radios go
// through their own stacks (libiio, UHD), not libusb in OnAir's drivers.

#pragma once

#include <cstdint>

namespace webusb {

struct UsbId {
    uint16_t vid, pid;
    const char* radio;   // the radio, for the picker and the tests
};

inline constexpr UsbId kUsbIds[] = {
    // RTL-SDR (RTL2832U) and the DVB-T / DAB sticks sold under other names: every id of librtlsdr's known_devices list
    {0x0bda, 0x2832, "RTL-SDR"}, {0x0bda, 0x2838, "RTL-SDR"},   // Realtek generic
    {0x0413, 0x6680, "RTL-SDR"}, {0x0413, 0x6f0f, "RTL-SDR"},   // DigitalNow, Leadtek
    {0x0458, 0x707f, "RTL-SDR"},                                 // Genius
    {0x0ccd, 0x00a9, "RTL-SDR"}, {0x0ccd, 0x00b3, "RTL-SDR"}, {0x0ccd, 0x00b4, "RTL-SDR"}, {0x0ccd, 0x00b5, "RTL-SDR"},
    {0x0ccd, 0x00b7, "RTL-SDR"}, {0x0ccd, 0x00b8, "RTL-SDR"}, {0x0ccd, 0x00b9, "RTL-SDR"}, {0x0ccd, 0x00c0, "RTL-SDR"},
    {0x0ccd, 0x00c6, "RTL-SDR"}, {0x0ccd, 0x00d3, "RTL-SDR"}, {0x0ccd, 0x00d7, "RTL-SDR"}, {0x0ccd, 0x00e0, "RTL-SDR"},   // Terratec
    {0x1554, 0x5020, "RTL-SDR"},                                 // PixelView
    {0x15f4, 0x0131, "RTL-SDR"}, {0x15f4, 0x0133, "RTL-SDR"},   // Astrometa, HanfTek
    {0x185b, 0x0620, "RTL-SDR"}, {0x185b, 0x0650, "RTL-SDR"}, {0x185b, 0x0680, "RTL-SDR"},   // Compro
    {0x1b80, 0xd393, "RTL-SDR"}, {0x1b80, 0xd394, "RTL-SDR"}, {0x1b80, 0xd395, "RTL-SDR"}, {0x1b80, 0xd397, "RTL-SDR"},
    {0x1b80, 0xd398, "RTL-SDR"}, {0x1b80, 0xd39d, "RTL-SDR"}, {0x1b80, 0xd3a4, "RTL-SDR"}, {0x1b80, 0xd3a8, "RTL-SDR"},
    {0x1b80, 0xd3af, "RTL-SDR"}, {0x1b80, 0xd3b0, "RTL-SDR"},   // GIGABYTE, DIKOM, Peak, KWorld, Zaapa, SVEON, Twintech, ASUS
    {0x1d19, 0x1101, "RTL-SDR"}, {0x1d19, 0x1102, "RTL-SDR"}, {0x1d19, 0x1103, "RTL-SDR"}, {0x1d19, 0x1104, "RTL-SDR"},   // Dexatek, MSI
    {0x1f4d, 0xa803, "RTL-SDR"}, {0x1f4d, 0xb803, "RTL-SDR"}, {0x1f4d, 0xc803, "RTL-SDR"}, {0x1f4d, 0xd286, "RTL-SDR"},
    {0x1f4d, 0xd803, "RTL-SDR"},                                 // Sweex, GTek, Lifeview, MyGica, PROlectrix

    // HackRF One, HackRF Pro (the board id tells them apart), Jawbreaker, rad1o
    {0x1d50, 0x6089, "HackRF"}, {0x1d50, 0x604b, "HackRF Jawbreaker"}, {0x1d50, 0xcc15, "HackRF (rad1o)"},

    // Airspy R2 and Airspy Mini; HydraSDR RFOne also shows this id (source_native.cpp)
    {0x1d50, 0x60a1, "Airspy"},

    // Airspy HF+ (Dual, Discovery)
    {0x03eb, 0x800c, "Airspy HF+"},

    // bladeRF 1 (legacy id 1d50:6066), bladeRF 2.0
    {0x2cf0, 0x5246, "bladeRF"}, {0x2cf0, 0x5250, "bladeRF 2.0"}, {0x1d50, 0x6066, "bladeRF"},

    // LimeSDR-USB (1d50:6108); LimeSDR Mini uses FTDI's FT601 id, 0403:601f
    {0x1d50, 0x6108, "LimeSDR-USB"}, {0x0403, 0x601f, "LimeSDR Mini"},

    // RX-888 MkII: the Cypress FX3 in its application firmware (00f1) and the bootloader it starts in (00f3)
    {0x04b4, 0x00f1, "RX-888 MkII"}, {0x04b4, 0x00f3, "RX-888 MkII (bootloader)"},

    // SDRplay RSP1 and its clones (Mirics MSi2500 + MSi001), and the DVB-T sticks that carry the same chips
    {0x1df7, 0x2500, "SDRplay RSP1 / Mirics MSi2500"},
    {0x2040, 0xd300, "Hauppauge WinTV 133559 LF"},
    {0x07ca, 0x8591, "AverMedia A859 Pure DVBT"},
    {0x04bb, 0x0537, "IO-DATA GV-TV100"},
    {0x0511, 0x0037, "Logitec LDT-1S310U/J"},

    // Icom IC-R8600 IQ: the FX2 loader (0022) and the streaming stage (0023), vendor id 0c26
    {0x0c26, 0x0022, "Icom IC-R8600 (loader)"}, {0x0c26, 0x0023, "Icom IC-R8600 (IQ stream)"},
};

}  // namespace webusb
