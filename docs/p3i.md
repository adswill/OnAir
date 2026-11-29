# PilotAware P3i (core)

Receive only, 869.525 MHz, 2-FSK 38.4 kbit/s, deviation 10 kHz. Frame: preamble AA..., sync b4 2b, net ID (0), length 0x18, CRC seed 0x71, 24 payload bytes XORed with a fixed pattern, CRC-8 (x^8+x^2+x+1, seed 0x71) over the whitened bytes.
Payload: '$', ICAO, longitude and latitude (float32), altitude (m, GNSS), track (deg), 4 sequencer bytes, speed (knots), aircraft type byte, XOR checksum. No climb rate is sent.

Sources of every fact: the SoftRF project (Linar Yusupov, GPL-3.0-or-later): software/firmware/source/SoftRF/src/protocol/radio/P3I.h, P3I.cpp and driver/radio/radiolib.cpp; CRC-8 table in libraries/CRC/lib_crc.cpp (Lammert Bies).
Not public: the aircraft type numbering (only 0x1f = ground station appears in the example), so the raw byte is shown; the meaning of the 4 sequencer bytes.
Code: core/src/p3i, tests/p3i/test_p3i_rx.cpp.

## In the app

Pick PilotAware P3i in the mode list (Drones and light aviation). Tune 869.525 MHz at 0.4 Msps or more. The Aircraft tab has a live map (the shared ADS-B map, the same receiver position) and a table with ICAO address, type code, altitude, speed, track, level, last heard, distance and bearing. Receive only; nothing is transmitted.
Results (the aircraft list and the counters) are saved with the other results files.

## Test signal

The synthetic source plays four made-up aircraft circling around your receiver position, a packet each per second. Simulated signals only: no real P3i signal has been tested.

## Tests

`p3i_rx` (protocol, loopback at several rates, offsets, clock error, noise threshold), `p3i_engine` (the engine's test signal, ranges, results save / load), `p3i_mode` (wiring), `setup_logic`.
