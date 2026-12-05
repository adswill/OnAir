# TBS Crossfire (identification only)

Crossfire is a long range radio-control link on 868 MHz (Europe) and 915 MHz (America, Australia). Its over-the-air frame format is not published, so OnAir SDR
**identifies and measures it; it does not decode any packet**. The CRSF serial protocol that is published is the wired protocol between a receiver and a
flight controller, not the radio one.

## As its own mode
"TBS Crossfire" is its own entry in the mode list (family 906, engine standard 908, minimum capture rate 6 Msps, 860 - 930 MHz, default 915 MHz). It runs the
RC link receiver (`RcLinkReceiver`) with only the Crossfire identifier on, so it never names another RC link. The screen lists the links recognised (band,
packet rate, hop channels heard, spread, signal level) and the measurements behind each. Below 6 Msps too few of the hop channels are inside the capture to see the
pattern, so the mode refuses lower rates. Receive only; identification and measurements only.

## What OnAir SDR shows
A "TBS Crossfire" link line (protocol bit `rclink::Crossfire`) with: packet rate (about 150 Hz), number of channels used and the span they cover, FSK shift,
burst length, signal strength, the band (when the radio's centre frequency is known) and whether the uplink and downlink bursts are both seen.

## How it is recognised
Three things must agree over about half a second (a link failing any of them is never named): bursts on a 6.67 ms timing lattice (the measured period is
shown, so a sample clock error up to 2.5 % is tolerated, and at least two bursts are exactly one period apart); bursts on a 260 kHz (or 112 kHz, CE plan)
frequency lattice over at least four channels; every burst 60 - 400 kHz wide, 0.6 - 6 ms long and with an FSK shift of 32 - 54 kHz.
Only the 150 Hz FSK mode is identified. The 50 Hz and 4 Hz modes use LoRa and their parameters are not public.

## Public facts used
- g3gg0, "FPV analysis of TBS Crossfire" (www.g3gg0.de/wordpress/fpv/fpv-analysis-of-tbs-crossfire/): 150 Hz mode is 2-FSK, shift 42.48 kHz, 85.1 kBd, a packet every
  6.666 ms, downlink within 2.6 ms of the uplink, 260 kHz grid, 50 uplink + 50 downlink channels (race modes: 100 shared), bands 860.165 - 885.905 and
  902.165 - 927.905 MHz, CE plan 50 channels 112 kHz apart from 863.093 MHz, AU plan from 915.165 MHz. Packets are 23 bytes up and 13 down.
- TBS Crossfire manual: 868 / 915 MHz bands, update rates 4 / 50 / 150 Hz, sensitivity down to -130 dBm.
- Hackaday, 2022-02-20, summary of the above.

## Not covered
The frame contents (channel data, telemetry), the per-hop CRC seeds and the hop sequence are not decoded. The preamble and sync word are not known. The 50 Hz
and 4 Hz LoRa modes, and the binding / firmware-update LoRa mode, are not identified. The grid and band edges come from one analysis of two hardware
units (about 15 kHz apart), so only the lattice, not an absolute frequency, is used.

## Tests
`tests/crossfire/test_crossfire_engine.cpp` runs the mode's receiver at 6 and 8 Msps with carrier offset, off-centre capture, clock error, the 868 plan and an unknown
centre; `tests/app/test_crossfire_mode.cpp` checks the wiring. The signal generator is `tests/rclink/xf_test_gen.h`.

`tests/rclink/test_rclink_crossfire.cpp` builds its signal from the facts above only (random payload, assumed preamble and Gaussian filter: it is not a
recording and not the real frame). Hop pattern, both bands, race / paired / CE / AU plans, carrier offsets, off-centre capture, clock error and a noise sweep
are covered; FrSky, FlySky, S-FHSS, a fixed periodic transmitter, a 9 ms and a 50 Hz hopper, a hopper off the grid, a 500 kHz LoRa hopper and noise are never named.
