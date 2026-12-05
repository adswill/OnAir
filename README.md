<p align="center"><img src="packaging/icons/onair_1024.png" width="140" alt="OnAir logo"></p>

<h1 align="center">OnAir SDR</h1>

<p align="center"><b>Receive TV, radio, aircraft, ships, satellites, two-way radio, pagers, time signals and more: <!-- modecount -->410<!-- /modecount --> modes with one software-defined radio.</b><br>
Free and open source, for macOS, Windows, Linux and Android.</p>

<p align="center">
  <a href="https://github.com/adswill/OnAir-SDR/releases/latest"><img src="https://img.shields.io/github/v/release/adswill/OnAir-SDR?label=download&color=2ea44f" alt="Latest release"></a>
  <a href="https://github.com/adswill/OnAir-SDR/releases"><img src="https://img.shields.io/github/downloads/adswill/OnAir-SDR/total?color=blue" alt="Downloads"></a>
  <a href="https://github.com/adswill/OnAir-SDR/stargazers"><img src="https://img.shields.io/github/stars/adswill/OnAir-SDR?style=flat&color=yellow" alt="Stars"></a>
  <a href="https://github.com/adswill/OnAir-SDR/issues?q=is%3Aissue+is%3Aclosed"><img src="https://img.shields.io/github/issues-closed/adswill/OnAir-SDR?color=success&label=issues%20closed" alt="Issues closed"></a>
  <a href="https://github.com/adswill/OnAir-SDR/pulls?q=is%3Apr+is%3Aclosed"><img src="https://img.shields.io/github/issues-pr-closed/adswill/OnAir-SDR?color=success&label=pull%20requests%20closed" alt="Pull requests closed"></a>
  <a href="https://github.com/adswill/OnAir-SDR/actions/workflows/ci.yml"><img src="https://github.com/adswill/OnAir-SDR/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://app.codacy.com/gh/adswill/OnAir-SDR/dashboard?branch=0.2.7"><img src="https://img.shields.io/badge/code%20quality-A-brightgreen?logo=codacy" alt="Code quality: Codacy grade A"></a> <!-- swap for the dynamic badge: Codacy > Repository settings > General > Badges (Markdown) -->
  <img src="https://img.shields.io/badge/platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android-lightgrey" alt="Platforms">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-orange" alt="License: GPL-3.0"></a>
  <a href="https://on-air.dev"><img src="https://img.shields.io/badge/website-on--air.dev-1b232b" alt="Website"></a>
  <a href="https://discord.gg/ptxkzCuzR"><img src="https://img.shields.io/badge/chat-Discord-5865F2?logo=discord&logoColor=white" alt="Discord"></a>
</p>

<p align="center">
  <a href="https://on-air.dev"><b>Website</b></a> &nbsp;·&nbsp;
  <a href="https://on-air.dev/docs/"><b>Docs</b></a> &nbsp;·&nbsp;
  <a href="https://github.com/adswill/OnAir-SDR/releases/latest"><b>Download</b></a> &nbsp;·&nbsp;
  <a href="https://github.com/adswill/OnAir-SDR/releases/download/v0.2.7/OnAir_promo_v0.2.7.mp4"><b>Overview video</b></a> &nbsp;·&nbsp;
  <a href="https://discord.gg/ptxkzCuzR"><b>Discord</b></a> &nbsp;·&nbsp;
  <a href="https://files.on-air.dev"><b>Signal samples</b></a> &nbsp;·&nbsp;
  <a href="https://map.on-air.dev"><b>Live map</b></a> &nbsp;·&nbsp;
  <a href="https://github.com/adswill/OnAir-channels"><b>Channel list</b></a>
</p>

<p align="center"><a href="docs/img/main.jpg"><img src="docs/img/main.jpg" width="640" alt="Spectrum, waterfall and DVB-T constellations"></a><br><sub>Spectrum, waterfall and DVB-T constellations, from the built-in test signal. More screenshots: <a href="docs/FEATURES.md">Features</a>.</sub></p>

## What it is

OnAir turns a low-cost software-defined radio (a HackRF, an RTL-SDR, an Airspy and many others) into a receiver for most of what is on the air. Plug in an antenna, pick a mode, and watch the spectrum, the sync, the error correction and the decoded data.

- <!-- modecount -->410<!-- /modecount --> modes in 35 groups, from TV and DAB to aircraft, ships, satellites, two-way radio, pagers and sensors.
- Works with HackRF, RTL-SDR, Airspy, SDRplay, BladeRF, LimeSDR, USRP, Pluto and more, plus network radios, sound cards and Hamlib rigs.
- Runs on macOS, Windows, Linux and Android. Free and open source (GPL-3.0-or-later).
- A receiver first. It can also send test signals through a transmit-capable radio into a dummy load (off by default, behind a licence notice; see [Transmit](docs/TRANSMIT.md)).

> [!TIP]
> New here? Press **Tour** in the app: a built-in demo signal walks you through OnAir, so you can look around before you buy a radio.

## Download and install

Get the file for your system from the **[latest release](https://github.com/adswill/OnAir-SDR/releases/latest)**. Nothing to compile.

| System | File | Install |
|---|---|---|
| **macOS** 15+ | `.dmg` (Apple silicon or Intel) | Drag OnAir to Applications. Not signed with a developer certificate: right-click and choose *Open* on first launch. |
| **Windows** 10 / 11, 64-bit | `-setup.exe` or `.zip` | Run the installer, or unpack the zip. For a HackRF, RTL-SDR or Airspy install the WinUSB driver once with [Zadig](https://zadig.akeo.ie). |
| **Linux** x86-64 and arm64 | `.deb`, `.AppImage` or portable `.tar.gz` | Debian / Ubuntu / Linux Mint: `sudo apt install ./onair_<version>_<arch>.deb`. If nothing opens, run `onair` in a terminal. Linux Mint steps: [docs/LINUX-MINT-4.0.md](docs/LINUX-MINT-4.0.md). |
| **Android** 9+, arm64 | `.apk` | Sideload it. Receive only; see [Android app](docs/INSTALL.md#android-app). |

Nightly: the `main` branch is built from source and is not tested like a release; see [Development version](docs/INSTALL.md#development-version-nightly). Docker, SDRplay and the Windows driver notes: [docs/INSTALL.md](docs/INSTALL.md).

## Quick start

1. Connect your radio and antenna, then start OnAir. Connected radios appear in the source menu.
2. Pick what you want to receive in the mode list.
3. Enter a frequency, or open the **Scan** tab to find channels.
4. Press **Start**. When the receiver locks, the channels appear on the right: click one to watch or listen.
5. If the picture breaks up, use **Auto-tune** or **Optimise gain** and move the antenna while you watch the quality score.

No radio? Open an IQ recording through the *IQ recording file* source (cs8, cu8, cf32, ci16, cu16, SigMF, two-channel WAV), or press **Tour**. Real recordings are in the [signal sample library](https://files.on-air.dev).

## Radios supported

| Kind | Radios |
|---|---|
| **USB radios** | HackRF One / Pro (the reference radio), RTL-SDR, Airspy R2 / Mini / HF+, HydraSDR, SDRplay RSP, BladeRF, LimeSDR, USRP, PlutoSDR, Fobos, RX888, RFNM, DXpatrol, Icom IC-R8600 and more |
| **Network radios** | rtl_tcp, SpyServer, SDR++ server, SoapyRemote, KiwiSDR, TCI, IQ stream (TCP / UDP), Hermes Lite 2, Red Pitaya |
| **Other** | Sound cards and Hamlib rigs |

Which radio suits which mode, tested limits and per-radio notes: [docs/RADIOS.md](docs/RADIOS.md) and [DEVICES.md](DEVICES.md). Network radios: [docs/NETWORK_RADIOS.md](docs/NETWORK_RADIOS.md).

## Modes

<!-- MODES:START -->
410 modes in 36 groups. Open a group to see every mode in it.

<details><summary><b>TV</b> (20 modes)</summary>

- **DVB** - DVB-T2 and DVB-T, automatic (Europe, Middle East, Africa, Asia, Australia)
- **TV (auto)** - TV, automatic: the standard and its parameters are measured from the signal
- **ATSC** - ATSC 1.0, 8-VSB (US, Canada, Mexico, South Korea)
- **ATSC 3.0** - ATSC 3.0, NextGen TV
- **ISDB-T** - ISDB-T (Japan, Brazil, South America)
- **ISDB-TSB** - ISDB-TSB: Japanese narrow-band broadcasting of one or three ISDB-T segments (430 kHz or 1.3 MHz)
- **DVB-S/S2** - DVB-S / S2 / S2X satellite television, needs a dish and an LNB
- **DVB-NIP** - DVB-NIP: internet data over DVB-S2, service lists and files (receive only)
- **Internet TV (IPTV)** - Internet TV: playlists and stream addresses (HLS, MPEG-TS, UDP, RTP), no radio needed
- **TV sat beacon decoder** - TV sat beacon decoder: carrier level, offset and drift
- **DTMB** - DTMB digital terrestrial television (China, Hong Kong, Macau, Cuba, Pakistan)
- **ISDB-S (BS)** - ISDB-S, BS satellite TV of Japan (ARIB STD-B20), clear streams only
- **DVB-SH** - DVB-SH: satellite and terrestrial mobile TV (S band 2170 - 2200 MHz, also UHF and L band), OFDM and TDM forms
- **DVB-C2** - DVB-C2 second generation digital cable television (OFDM), needs the cable network as the input
- **DVB-C** - DVB-C digital cable television, needs the cable network as the input (not an antenna)
- **Analog TV** - Analogue television (PAL, SECAM, NTSC)
- **FPV video (analog)** - Analog FPV video (frequency modulated PAL / NTSC
- **MAC** - MAC/packet satellite TV: picture, 4:3 / 16:9, channel name, digital sound, EuroCrypt detected
- **MUSE** - MUSE Hi-Vision: the 1125-line 16:9 analogue HDTV of the Japanese BS satellites, FM
- **CMMB** - CMMB, the Chinese mobile multimedia broadcasting channel (GY/T 220.1-2006): beacon, OFDM, RS and LDPC

</details>

<details><summary><b>Broadcast Radio</b> (11 modes)</summary>

- **DAB / DAB+** - DAB and DAB+ digital radio
- **FM** - FM broadcast radio with stereo and RDS
- **DRM** - DRM digital radio: DRM30 below 30 MHz, DRM+ in the VHF bands
- **HD Radio** - HD Radio: the digital part of hybrid FM and AM stations
- **AM broadcast** - AM broadcast: medium wave 531 - 1602 kHz and the shortwave broadcast bands, in the general receiver (AM mode)
- **AM stereo (C-QUAM)** - AM stereo: C-QUAM on medium wave, stereo found by its 25 Hz pilot
- **CDR** - CDR: China's digital radio in the FM band
- **FM modulation monitor** - FM monitor: deviation, pilot, RDS, MPX power
- **STL link (studio-to-transmitter)** - STL link: composite or mono analogue studio-to-transmitter audio
- **DARC** - FM 76 kHz data subcarrier
- **AM modulation monitor** - AM monitor: depth, peaks, hum, bandwidth

</details>

<details><summary><b>Aircraft Datalinks</b> (12 modes)</summary>

- **ADS-B** - ADS-B aircraft position and identity reports
- **Mode A/C** - Mode A/C: squawks and altitudes of aircraft answering secondary radar
- **ACARS** - ACARS: short messages between aircraft and the ground
- **VDL2** - VDL Mode 2: ACARS and ATN messages between aircraft and ground stations, positions on a map
- **VDL4** - VDL Mode 4: synchronization and DLS bursts, CPR positions when decoded in the clear
- **VDL3** - VDL Mode 3: management, voice and data bursts on a 25 kHz VHF channel, receive only
- **HFDL** - HFDL: ACARS, squitters and positions of aircraft over oceans and remote areas, on HF
- **UAT** - UAT 978 MHz: ADS-B, FIS-B weather and TIS-B relay
- **LDACS (structure)** - LDACS: L-band data link, structure only
- **AeroMACS (structure)** - AeroMACS: airport data link, structure only
- **ADS-L** - ADS-L: light aircraft conspicuity on 868 and 869.5 MHz
- **ASTERIX** - ASTERIX: radar and ADS-B surveillance data from UDP or a file

</details>

<details><summary><b>Navaids & Radar</b> (9 modes)</summary>

- **Airband** - Airband: tower, ground and ATIS voice on several channels at once
- **VOR** - VOR: your bearing from a navigation beacon, its Morse identification and voice
- **ILS** - ILS: left / right of the runway centreline and above / below the glide path
- **NDB** - NDB: the Morse identification of a long-wave navigation beacon
- **SELCAL (aircraft tone call)** - SELCAL: which aircraft is being called on the channel
- **GBAS VDB** - GBAS VDB: burst structure of satellite landing data
- **DME** - DME: distance measuring equipment beacons, pulse pairs and ident
- **eLoran / Loran-C** - eLoran / Loran-C: 100 kHz hyperbolic navigation pulses, GRI and station arrival times
- **ILS marker beacons (75 MHz)** - ILS marker beacons: outer, middle and inner marker tones and keying

</details>

<details><summary><b>Radar</b> (7 modes)</summary>

- **Mode S uplink** - Mode S uplink: interrogators, rotation periods, aircraft asked for registers, TCAS coordination
- **Marine radar (detect)** - Marine radar: rotation and pulse pattern
- **Weather radar (detect)** - Weather radar: scan pattern and pulse timing
- **GRAVES meteor echoes** - GRAVES: meteor echo list
- **Radar pulse analyser** - Radar pulses: PRI, width, stagger, antenna turn
- **CODAR / HF ocean radar** - CODAR / HF ocean radar: the coastal radar chirps on the HF bands (receive only)
- **SSR interrogations (1030 MHz)** - SSR interrogations: which modes the radars around you ask, and how often

</details>

<details><summary><b>Drones & Light Aviation</b> (6 modes)</summary>

- **Drone Remote ID** - Drone Remote ID: drones and their operators, from the identification every drone must broadcast
- **FANET** - FANET: paragliders and gliders over LoRa
- **OGN tracker** - OGN tracker: gliders broadcasting on 868 MHz
- **FLARM** - FLARM aircraft: gliders and light aircraft on 868 MHz
- **PilotAware P3i** - PilotAware P3i aircraft on 869.525 MHz
- **DJI drones** - DJI drones: OcuSync / Lightbridge-like signals by shape, and DroneID packets decoded

</details>

<details><summary><b>Maritime</b> (7 modes)</summary>

- **AIS** - AIS: ship positions and identities
- **VDES** - VDES: ASM frames decoded, VDE-TER bursts logged and classified
- **NAVTEX** - NAVTEX: safety messages for ships on 518 and 490 kHz
- **DSC** - DSC: digital selective calling between ships and coast stations
- **Weather fax** - Weather fax: HF radiofax charts for ships
- **Marine VHF** - Marine VHF: channel picker, scan, 16 watch, whole-span activity list, recording; regional plans (ITU, Europe
- **ATIS (inland waterways)** - ATIS: identity of the ship that just stopped talking (country, call sign, name), message list

</details>

<details><summary><b>Navigation</b> (6 modes)</summary>

- **GNSS** - GNSS: satellite tracking and position fix
- **DGPS beacon** - DGPS beacons: the differential correction stations that broadcast GPS corrections
- **GNSS interference detector** - GNSS interference: class, level, sweep
- **NavIC** - NavIC navigation message, L5
- **SBAS** - SBAS: the correction messages of the geostationary augmentation satellites
- **RTK radio (RTCM3)** - RTK radio links: RTCM 3 corrections, base position and message counts (receive only)

</details>

<details><summary><b>Mobile & Data Satellites</b> (16 modes)</summary>

- **Inmarsat-C** - Inmarsat-C: satellite safety and news broadcasts, needs an L-band antenna
- **Inmarsat Aero** - Inmarsat Aero: aircraft satellite data link, needs an L-band antenna
- **Iridium** - Iridium satellite downlink bursts, needs an L-band antenna
- **Orbcomm** - Orbcomm satellite downlinks: satellite IDs, positions, channel assignments, messages
- **Thuraya** - Thuraya: spot beams, system information, paging, assignments, calls (receive only)
- **Globalstar** - Globalstar: channel activity and Doppler (content is not decoded)
- **UHF SATCOM skimmer** - Active channels on UHF military satellites (detection only)
- **Fleet Broadcast (UHF SATCOM)** - Fleet Broadcast: 16 x 75 Bd UHF SATCOM multiplex, framing and channel activity (receive only, nothing decoded)
- **Thuraya GMR-1 channels** - Active Thuraya channels, detection only
- **Starlink detector** - Starlink frame detection, no decoding
- **OneWeb detector** - OneWeb frame detection, no decoding
- **Tsikada / Parus** - Russian navigation satellite carriers
- **Gonets** - Gonets downlink bursts, no decoding
- **Tiantong signalling** - Tiantong activity, no decoding
- **Inmarsat (all carriers)** - Inmarsat: all Aero P and Inmarsat-C carriers at once, needs an L-band antenna and a wide radio
- **Inmarsat BGAN** - Inmarsat BGAN: forward carriers, bearer types, spot beams and network from the broadcast signalling

</details>

<details><summary><b>CubeSats & Small Sats</b> (20 modes)</summary>

- **Geoscan** - Geoscan cubesats: 9k6 FSK frames on 70 cm
- **Lucky-7** - Lucky-7 cubesat: 4k8 FSK frames
- **Spino** - Spino cubesat: 2k4 FSK frames
- **Erminaz** - Erminaz cubesat: 9k6 FSK CCSDS frames
- **QO-100** - QO-100: the amateur satellite's transponders with exact frequencies from its beacons
- **Satellite Doppler curve logger** - Doppler logger: TCA, Doppler span, slope, carrier
- **CubeSat telemetry** - CubeSat telemetry: frames from amateur satellites, named and dumped
- **AX100 Mode 5** - AX100 Mode 5 (ASM + Golay): GOMspace satellite frames, CSP packets
- **AX100 Mode 6** - AX100 Mode 6 (Reed-Solomon): GOMspace satellite frames, CSP packets
- **USP** - USP (Sputnix): satellite frames with CRC
- **NGHam** - NGHam: satellite frames with Reed-Solomon
- **U482C** - U482C (AFSK 4800): GOMspace satellite frames
- **BEESAT / Mobitex** - BEESAT (Mobitex): satellite frames from TU Berlin cubesats
- **Zombie satellites** - Zombie satellite carriers: found and checked against their orbits
- **What satellite is this?** - Names an unknown satellite carrier from its Doppler curve (mystery satellite hunter)
- **TDRS carriers** - TDRS forward link carriers
- **Tiangong / Shenzhou carriers** - Chinese crewed spacecraft carriers
- **Space station** - ISS downlinks, automatic per pass
- **LoRa satellites** - LoRa satellites: LoRa frames with the Doppler shift and its rate followed
- **PSK demodulator (experimental)** - PSK demodulator: blind symbol rate and order, constellation, bits

</details>

<details><summary><b>Rescue & Tracking</b> (5 modes)</summary>

- **COSPAS-SARSAT 406 MHz** - COSPAS-SARSAT: 406 MHz distress beacon messages decoded, with the country and position on a map
- **Argos** - Argos: PTT uplink IDs and data at 401.65 MHz, or the 465.9875 MHz satellite downlink with its Doppler
- **GOES DCS** - GOES DCS: river gauges, weather stations and buoys reporting through the GOES and Meteosat satellites
- **Meteosat HRDCP** - Meteosat HRDCP: high rate weather and hydrology platforms reporting through Meteosat
- **ELT 121.5 MHz** - ELT 121.5 MHz: swept-tone detection

</details>

<details><summary><b>Weather Sats - Low Rate</b> (13 modes)</summary>

- **Meteor-M LRPT** - Meteor-M LRPT: weather satellite pictures as the satellite passes
- **GOES HRIT** - GOES HRIT: geostationary weather images and EMWIN text (needs a dish and an LNA)
- **Elektro-L** - Elektro-L: geostationary weather images (HRIT / LRIT) and GGAK (needs a dish and an LNA)
- **GK-2A LRIT** - GK-2A LRIT: Korean geostationary weather pictures (needs a dish and an LNA, KMA keys for the pictures)
- **GK-2A HRIT** - GK-2A HRIT: Korean geostationary weather pictures, 3 Msym/s QPSK (needs a dish, an LNA and a fast radio)
- **FY-4 LRIT** - FY-4 LRIT: geostationary weather pictures from FengYun-4A or 4B (needs a dish and an LNA)
- **FY-4A HRIT-II/III** - FY-4A HRIT: full-resolution geostationary pictures from FengYun-4A (needs a dish and an LNA)
- **FY-2 S-VISSR** - FY-2 S-VISSR: full-disk scan-line pictures from FengYun-2 (needs a dish and an LNA)
- **NOAA APT** - NOAA APT: 137 MHz analogue weather pictures (retired 2025, recordings)
- **NOAA DSB** - NOAA DSB: TIP telemetry and HIRS at 137 MHz (retired 2025, recordings)
- **Elektro-L RDAS** - Elektro-L RDAS: MSU-GS discs at X-band (dish, 40 Msps)
- **Arktika-M RDAS** - Arktika-M RDAS: MSU-GS discs at X-band (dish, 40 Msps)
- **Arktika-M GGAK** - Arktika-M GGAK (experimental): space-weather telemetry on 1703 MHz

</details>

<details><summary><b>Weather Sats - High Rate</b> (37 modes)</summary>

- **HRPT / AHRPT** - HRPT / AHRPT: MetOp AVHRR pictures at 1.7 GHz (needs a dish and a fast radio)
- **NOAA HRPT** - NOAA HRPT: AVHRR pictures at 1.7 GHz (retired 2025, recordings)
- **NOAA GAC** - NOAA GAC: AVHRR tape dump (retired 2025, recordings)
- **Meteor HRPT** - Meteor HRPT: MSU-MR pictures at 1.7 GHz (needs a dish)
- **AWS L-band** - AWS: microwave sounder pictures on 1707 MHz (needs a dish)
- **MSG Raw Data** - MSG Raw Data: SEVIRI discs from Meteosat at 1686.83 MHz (needs a dish)
- **HimawariCast** - HimawariCast: Himawari full-disc pictures by C-band DVB-S2 (needs a dish)
- **GeoNetCast** - GeoNetCast: weather product files by C-band DVB-S2 (needs a dish and 52 Msps)
- **GOES GRB** - GOES GRB: ABI / SUVI / GLM rebroadcast (needs a dish, 12 Msps)
- **GOES GVAR** - GOES GVAR: imager broadcast (retired, recordings)
- **GOES CDA** - GOES CDA: telemetry frames at 1693 MHz (needs a dish)
- **GOES MDL** - GOES MDL: multi-use data link frames (needs a dish)
- **GK-2A UHRIT** - GK-2A UHRIT: xRIT files at X-band (dish, 28 Msps)
- **GK-2A CDAS** - GK-2A CDAS: frames (needs a dish, 8 Msps)
- **S-band CCSDS** - S-band CCSDS: satellite table, frames (needs a tracking dish)
- **JPSS HRD (NPP, NOAA-20)** - JPSS HRD (NPP, NOAA-20): X-band direct downlink, needs a dish; recordings
- **JPSS HRD (NOAA-21)** - JPSS HRD (NOAA-21): X-band direct downlink, needs a dish; recordings
- **EOS DB (Aqua, Aura)** - EOS DB (Aqua, Aura): X-band direct downlink, needs a dish; recordings
- **EOS DB (Terra)** - EOS DB (Terra): X-band direct downlink, needs a dish; recordings
- **MetOp X-band dump** - MetOp X-band dump: X-band direct downlink, needs a dish; recordings
- **MetOp-SG DDB** - MetOp-SG DDB: X-band direct downlink, needs a dish; recordings
- **Landsat 8/9 X-band** - Landsat 8/9 X-band: X-band direct downlink, needs a dish; recordings
- **Landsat 8/9 S-band** - Landsat 8/9 S-band: satellite direct downlink, needs a dish; recordings
- **Proba S-band dump** - Proba S-band dump: satellite direct downlink, needs a dish; recordings
- **Proba-V X-band dump** - Proba-V X-band dump: X-band direct downlink, needs a dish; recordings
- **GCOM-W1** - GCOM-W1: X-band direct downlink, needs a dish; recordings
- **GCOM-C1** - GCOM-C1: X-band direct downlink, needs a dish; recordings
- **STEREO high rate** - STEREO high rate: satellite direct downlink, needs a dish; recordings
- **Oceansat-2 DB** - Oceansat-2 DB: X-band direct downlink, needs a dish; recordings
- **Oceansat-3 L-band** - Oceansat-3 L-band: satellite direct downlink, needs a dish; recordings
- **Saral L-band** - Saral L-band: satellite direct downlink, needs a dish; recordings
- **Oceansat-3 X-band dump** - Oceansat-3 X-band dump: X-band direct downlink, needs a dish; recordings
- **Saral X-band dump** - Saral X-band dump: X-band direct downlink, needs a dish; recordings
- **Kanopus-V** - Kanopus-V: X-band direct downlink, needs a dish; recordings
- **DMSP RTD** - DMSP RTD: satellite direct downlink, needs a dish; recordings
- **FY-3 AHRPT** - FY-3 AHRPT: Fengyun-3 VIRR / MERSI pictures at 1.7 GHz (needs a dish and a fast radio)
- **FY-3 MPT** - FY-3 MPT: Fengyun-3 MERSI pictures in X-band (needs a dish, a down-converter and a very fast radio)

</details>

<details><summary><b>Weather & Sondes</b> (6 modes)</summary>

- **NOAA Weather Radio SAME** - NOAA Weather Radio SAME: weather and emergency alerts, decoded and explained (receive only)
- **Radiosonde** - Radiosonde weather balloons: position, altitude and weather data
- **Horus balloons** - Horus Binary and RTTY high-altitude balloons: position, altitude, temperature, voltage, satellites
- **Time signals** - Time signals: the time stations and your computer clock against them
- **e-Czas (225 kHz, Poland)** - e-Czas: Polish official time on 225 kHz long wave, decoded; needs a long-wave capable radio or an upconverter
- **SSDV pictures** - SSDV: balloon and satellite pictures, built up packet by packet

</details>

<details><summary><b>Science & Sensing</b> (15 modes)</summary>

- **Radio Jove bursts** - Radio Jove: burst list
- **Beacon propagation monitor** - Beacon monitor: path class, level, Doppler spread
- **Fading analyser** - Fading: K-factor, fade rate and depth, Doppler spread
- **Sferics (lightning)** - Sferics: lightning strikes counted from their radio crackle
- **Lightning position (network)** - Lightning position: strikes located from several stations' arrival times
- **Schumann resonance monitor** - Schumann resonances: ELF peaks near 7.83 Hz, a spectrogram, the fundamental over time and transient events
- **Whistler and tweek detector** - Whistlers and tweeks: VLF lightning-launched tones found in a spectrogram, with time and dispersion
- **Radio Jove** - Radio Jove: bursts and the background at 20.1 MHz in a spectrogram, with an event list and CSV (receive only)
- **e-CALLISTO solar bursts** - e-CALLISTO style solar bursts: spectrogram, burst list with drift rate, CSV (one capture of the radio
- **SuperSID (VLF)** - SuperSID: VLF station levels and the sudden changes of solar flares, receive only
- **Riometer** - Riometer: ionospheric absorption from the cosmic noise level, receive only
- **Pulsar folding** - Pulsar folding: dedisperse and fold a record to find a pulsar, needs a dish or array
- **Meteor scatter** - Meteor scatter: pings of meteor trails reflecting a distant beacon, counted and logged
- **Ionospheric sounders** - Ionospheric sounders: chirp ionosondes and the ionogram they give
- **Radio astronomy** - Radio astronomy: the hydrogen line of the Milky Way

</details>

<details><summary><b>Two-way Radio</b> (24 modes)</summary>

- **DMR** - DMR (Digital Mobile Radio), two-slot TDMA
- **Digital voice (auto)** - Digital voice, automatic: every system in the span found from the signal itself, with how sure
- **NXDN** - NXDN: unit IDs, talkgroups, status and short data, site information
- **P25** - P25: talkgroups, unit IDs, trunking sites and channels, voice grants
- **P25 Phase 2** - P25 Phase 2: two time slots, talkgroups, unit IDs, voice channel grants, site status
- **dPMR / PMR446** - dPMR: own and called IDs, colour codes, status and short messages, PMR446 channel scan
- **CB radio** - CB radio: channel 9 and 19, AM / FM / USB / LSB per transmission, a busy-channel list
- **FRS / GMRS** - FRS / GMRS: channels 1 to 22, the CTCSS / DCS tone heard on each, call log and recording (receive only)
- **PMR446 analog** - PMR446 analog: channels 1 to 16, the CTCSS / DCS tone heard on each, call log and recording (receive only)
- **FM (two-way radio)** - FM two-way radio: PMR446, FRS / GMRS, MURS and business channels, in the general receiver (narrow FM
- **MDC-1200** - MDC-1200: unit ID, opcode and argument of each burst, with the carrier it came on
- **Wireless mic finder** - Wireless mic finder: candidates in the microphone bands, analog FM or not, audio of the one you pick
- **Kenwood FleetSync** - Kenwood FleetSync: fleet and unit number of each burst, with the carrier it came on (receive only)
- **Tone decoders (CTCSS, DCS, DTMF, selcall)** - Tone decoders: CTCSS, DCS, DTMF, ZVEI / CCIR / EEA selcall
- **TETRA** - TETRA: the public broadcast information of TETRA cells
- **TETRAPOL** - TETRAPOL: system information and clear-call voice (receive only)
- **MPT1327 trunking** - MPT1327 trunking: the control channel messages of analog trunked radio systems
- **LTR trunking** - LTR trunking: the subaudible control words of an analog trunked system
- **Motorola Type II** - Motorola Type II trunking: SmartNet and SmartZone control channels and voice calls
- **TETRA DMO** - TETRA Direct Mode: DSB and DNB bursts, DM-SETUP and the calls
- **OpenSky identifier** - OpenSky: identification only, the channel is measured and nothing is decoded
- **EDACS trunking** - EDACS trunking: control channel frames, calls and analog voice following of a trunked system
- **Voice inversion scrambler** - Voice inversion scrambler: detection and descrambling of full-band inversion
- **DCR (Japan digital convenience radio)** - DCR: user codes, call signs, calls and data (351 MHz channel scan)

</details>

<details><summary><b>Cellular & Rail</b> (12 modes)</summary>

- **End of train (AAR EOT/HOT)** - End of train: US freight train telemetry
- **Cell towers** - Cell towers: the public broadcast information of LTE cells
- **5G NR cells** - 5G NR cells: the public broadcast of NR cells (PSS / SSS / PBCH, MIB)
- **NB-IoT cells** - NB-IoT cells: the public broadcast information of narrowband IoT carriers (receive only)
- **GSM-R** - GSM-R: the public broadcast information of railway GSM cells
- **KLW** - KLW: railway end-of-train data
- **TDCS** - TDCS: railway train dispatch data
- **LBJ** - LBJ: railway train warning broadcasts (821 MHz)
- **UMTS cells** - UMTS: 3G cells by primary scrambling code
- **CDMA2000 cells** - CDMA2000: base stations by pilot PN, SID / NID and system time from the Sync Channel
- **TD-SCDMA cells** - TD-SCDMA: cells by SYNC-DL code and cell parameter
- **EBICab / Eurobalise (needs a user test)** - Balise up-link: Eurobalise telegrams (SUBSET-036); EBICab bursts listed only (needs a user test)

</details>

<details><summary><b>Pagers</b> (6 modes)</summary>

- **ERMES paging** - ERMES: European paging on 169 MHz
- **MOBITEX** - MOBITEX: packet data frames from base stations (receive only)
- **POCSAG** - POCSAG pager messages
- **FLEX** - FLEX pager messages
- **Golay paging (GSC)** - GSC pager messages
- **Multitone Paging** - Multitone Paging: tone and FFSK pagers for hospitals and sites, detector only (receive only)

</details>

<details><summary><b>Smart Devices & RFID</b> (12 modes)</summary>

- **EM4100 LF RFID (125 kHz)** - EM4100 tags: ID and modulation depth
- **UHF RFID reader (EPC Gen2)** - UHF RFID: reader commands, Tari and tag rate
- **Qi wireless charging** - Qi: packets from the phone to the charger
- **OOK / ASK pulse analyser** - OOK analyser: modulation, bits, timings, repeats
- **ISM sensors** - ISM sensors: weather stations, TPMS, remotes and meters around you (the rtl_433 idea)
- **Sub-GHz sensors** - Sub-GHz sensors: the rtl_433 decoders with a live sensor list, history
- **ANT+ sensors** - ANT+ sensors on 2457 MHz (and other ANT networks on their own channel): heart rate straps and watches
- **DECT cordless phones** - DECT cordless phones and base stations on the ten carriers 1881.792 - 1897.344 MHz
- **Wireless M-Bus (meters)** - Wireless M-Bus: the utility meters around you, their IDs and readings (encrypted data stays encrypted)
- **NFC / RFID 13.56 MHz** - NFC / RFID 13.56 MHz: ISO 14443 A/B and ISO 15693 frames, tag UIDs and NDEF (receive only, nothing cloned)
- **Z-Wave** - Z-Wave: smart home networks, nodes and commands from the headers (receive only
- **SCADA radio telemetry (Modbus, DNP3)** - SCADA telemetry: Modbus RTU and DNP3 over utility data radios (receive only; check local law)

</details>

<details><summary><b>Mesh & LoRa</b> (17 modes)</summary>

- **LoRaWAN** - LoRaWAN: IoT devices around you, from the headers every gateway receives
- **LR-FHSS** - LR-FHSS: long-range hopping LoRa uplinks, with hop pattern, DevAddr and frame counter
- **Meshtastic** - Meshtastic: LoRa mesh network nodes and messages
- **MeshCore** - MeshCore: LoRa mesh network nodes and messages
- **Zigbee / 802.15.4** - Zigbee / 802.15.4: networks and devices from the headers every sniffer sees (receive only
- **WirelessHART** - WirelessHART: networks, devices and packet types from the link and network headers (payloads encrypted)
- **Thread** - Thread: networks and devices from beacons and 802.15.4 headers, 6LoWPAN where sent in the clear
- **Wi-Fi HaLow (802.11ah)** - Wi-Fi HaLow / 802.11ah: the long-range sub-GHz networks around you from their beacons (receive only
- **Amazon Sidewalk** - Amazon Sidewalk (Echo, Ring and Tile devices bridge it), sub-GHz 50 kbit/s FSK on 902.2 - 927.8 MHz
- **Wi-SUN FAN** - Wi-SUN FAN: smart meter and street light mesh networks, nodes and links (receive only, no decryption)
- **LoRa (raw)** - LoRa (raw): point-to-point LoRa frames as hex and text, SF / bandwidth set or searched (receive only
- **Sigfox** - Sigfox: uplink device IDs, counters and payloads at 868 / 902 MHz (receive only, no keys)
- **LoRaWAN (all channels)** - LoRaWAN (all channels): every channel of a regional plan at once, headers only
- **Reticulum (RNode)** - Reticulum / RNode: LoRa mesh network monitor
- **mioty** - mioty: telegram-splitting LPWAN for sensors (868 MHz in Europe)
- **DECT NR+** - DECT NR+ (ETSI TS 103 636): the license-exempt 1.9 GHz mesh standard
- **Flipper Zero Sub-GHz chat** - Flipper Zero Sub-GHz chat: talk to Flippers on 433.92 MHz, plain or AES-encrypted (receive and send)

</details>

<details><summary><b>Radio Control & Drones</b> (10 modes)</summary>

- **RC model PPM (72 MHz)** - RC model PPM: channel count and stick values
- **ExpressLRS** - ExpressLRS: open-source RC link
- **MAVLink (SiK radio)** - MAVLink over SiK telemetry radios (ArduPilot, PX4)
- **FrSky RC (D8 / D16)** - FrSky ACCST D8 / D16: 2.4 GHz RC link monitor, receive only
- **FlySky RC (AFHDS / 2A)** - FlySky AFHDS / AFHDS 2A: 2.4 GHz RC link monitor, receive only
- **Futaba RC (S-FHSS)** - Futaba S-FHSS: 2.4 GHz RC link monitor, receive only
- **Spektrum RC (DSM2 / DSMX)** - Spektrum DSM2 / DSMX: 2.4 GHz RC link monitor, receive only
- **TBS Crossfire** - TBS Crossfire 868 / 915 MHz long-range RC link
- **wfb-ng / OpenHD** - wfb-ng / OpenHD: open digital video links for drones (Wi-Fi radios in monitor mode)
- **nRF24L01 (needs a user test)** - nRF24L01: Enhanced ShockBurst frames of mice, sensors and remotes on one 2.4 GHz channel (needs a 2.4 GHz SDR)

</details>

<details><summary><b>Wireless Networks</b> (8 modes)</summary>

- **Auracast** - Auracast: Bluetooth LE Audio broadcasts, with name, language and LC3 sound
- **Bluetooth LE** - Bluetooth LE: the advertising packets devices broadcast openly
- **BLE tracker detector** - BLE tracker detector: item trackers around you, and an alert for one that follows you
- **ESP-NOW** - ESP-NOW: ESP8266 / ESP32 packets on a 2.4 GHz Wi-Fi channel, devices and payloads
- **Bluetooth Classic** - Bluetooth Classic: devices and piconets by LAP, discoverable devices with address and class of device
- **Wi-Fi networks** - Wi-Fi networks: the access points around you, from the beacons they broadcast
- **New Packet Radio (NPR-70)** - New Packet Radio (NPR-70): 4GFSK IP modems on 70 cm
- **WINMOR** - WINMOR: Winlink HF sound card modem, retired in 2020

</details>

<details><summary><b>Vehicles & Roads</b> (3 modes)</summary>

- **DSRC road toll (EN 12253)** - Road toll beacons: frame structure only
- **802.11p V2X (ITS-G5, DSRC)** - 802.11p: vehicle safety messages on 5.9 GHz
- **C-V2X (structure)** - C-V2X: LTE sidelink, structure only

</details>

<details><summary><b>Amateur - Weak Signal</b> (18 modes)</summary>

- **QRSS grabber** - QRSS: very slow Morse read from a spectrogram, receive only
- **DFCW grabber** - DFCW: slow Morse with a frequency for dots and one for dashes, receive only
- **FSK441** - FSK441: meteor scatter pings, 441 baud 4-FSK, receive only
- **JT6M** - JT6M: 6 m meteor and ionospheric scatter, 44-tone FSK, receive only
- **Moon echo (EME) test** - Moon echo test: delay, Doppler shift, level and spread of your own signal reflected from the Moon
- **Aurora / Es / TEP beacons** - Beacon events: openings of a VHF beacon logged with time, S/N, Doppler width and a character class
- **ISCAT** - ISCAT: 42-tone scatter mode, A and B found automatically, receive only
- **PI4** - PI4: microwave beacon mode, 27 s frames with an 8 character message, receive only
- **FT8** - FT8: weak-signal amateur contacts
- **FT4** - FT4: fast weak-signal amateur contacts
- **FT2** - FT2: the fastest of the FT modes
- **WSPR** - WSPR: weak-signal propagation reports
- **JT65** - JT65: weak-signal amateur contacts and EME
- **JT9** - JT9: narrow weak-signal amateur contacts
- **Q65** - Q65: weak-signal, EME and scatter contacts
- **FST4** - FST4: slow weak-signal contacts and FST4W beacons
- **MSK144** - MSK144: meteor scatter bursts
- **JT4** - JT4: EME and weak-signal contacts

</details>

<details><summary><b>Amateur - Text Modes</b> (19 modes)</summary>

- **Passband signal classifier** - Passband: what each signal in 48 kHz is
- **Throb** - Throb: two-tone keyboard mode, six variants found automatically, receive only
- **PSK31** - PSK31: keyboard chat, every signal in the passband
- **MT63** - MT63: robust keyboard chat on 64 carriers
- **FSQ** - FSQ: directed keyboard chat on 33 tones
- **IFKP** - IFKP: keyboard chat on 33 tones, three speeds
- **SITOR** - SITOR: the text of CCIR 476 FEC broadcasts (SITOR-B) and ARQ links (SITOR-A / AMTOR), found automatically
- **ARDOP** - ARDOP: Winlink HF modem frames, monitor only
- **JS8Call** - JS8Call: weak-signal messages, heartbeats and relays
- **RTTY** - RTTY: radio teletype text
- **CW** - CW: Morse code from every signal in the window, speed and callsigns
- **Olivia** - Olivia: text that gets through noise
- **Contestia** - Contestia: Olivia's faster cousin
- **MFSK** - MFSK: error-corrected keyboard text
- **THOR** - THOR: robust keyboard text
- **DominoEX** - DominoEX: keyboard text that ignores tuning
- **CP16** - CP16: Chinese characters drawn on the waterfall by 16 carriers (CRAC)
- **Hellschreiber** - Hell: text drawn as a picture
- **ROS (HF)** - ROS (HF): detects the ROS weak-signal mode and its sub-mode

</details>

<details><summary><b>Amateur - Images & Data</b> (2 modes)</summary>

- **SSTV** - SSTV: slow-scan television pictures
- **HamDRM** - HamDRM: digital SSTV pictures (EasyPal, QSSTV DRM)

</details>

<details><summary><b>Amateur - Voice & Packet</b> (11 modes)</summary>

- **Simplex FM** - Simplex FM: amateur voice on 2 m, 70 cm and 10 m, in the general receiver (narrow FM, squelch on)
- **CATS** - CATS: balloon packet radio, 9600 bd 2-FSK, callsign, position, altitude, comment
- **FreeDV** - FreeDV: open digital voice on HF
- **M17** - M17: open digital voice, text messages and positions on VHF / UHF
- **D-STAR** - D-STAR: callsigns, repeaters, messages and D-PRS positions on VHF / UHF
- **Yaesu Fusion** - Yaesu Fusion: source / destination callsigns, repeater, call mode and slow data
- **APRS (AFSK)** - APRS and AX.25 packet radio, 1200 bd AFSK on VHF (not LoRa APRS)
- **LoRa APRS** - LoRa APRS: APRS stations over LoRa on 433 MHz
- **MeshCom** - MeshCom: amateur LoRa mesh messages and positions on 433 MHz
- **Ham FM repeaters** - Ham FM repeaters: 2 m and 70 cm outputs with offsets, the tone heard on each, call log and recording
- **HF packet 300 Bd** - HF packet 300 Bd: AX.25 frames, full decode

</details>

<details><summary><b>HF Data</b> (16 modes)</summary>

- **PACTOR-II** - PACTOR-II: HF D-PSK carriers, symbols and frame structure (physical layer, PACTOR-II text unvalidated)
- **PACTOR-III** - PACTOR-III: HF multi-carrier D-PSK, carrier set and frame structure (physical layer only; no text)
- **PACTOR-IV** - PACTOR-IV: HF 1800 baud single carrier, detection and constellation estimate (physical layer only; no text)
- **MIL-STD-188-110 serial** - MIL-STD-188-110: serial tone HF data modem with STANAG 5066 framing
- **STANAG 4285** - STANAG 4285: NATO HF data modem with STANAG 5066 framing
- **STANAG 4539** - STANAG 4539: MIL-STD-188-110C high-rate HF data modem, 3200 to 12800 bit/s
- **3G-ALE** - 3G-ALE: third-generation HF link setup, traffic management and HDL / LDL data bursts BW0 to BW4
- **Link 11 CLEW** - Link 11 CLEW: message detector and frame structure, no data
- **ARQ-E** - ARQ-E: HF duplex ARQ teleprinter
- **ARQ-N** - ARQ-N: HF duplex ARQ teleprinter
- **AUTOSPEC** - AUTOSPEC: HF FEC teleprinter
- **SPREAD** - SPREAD: HF FEC teleprinter with bit spreading
- **G-TOR** - G-TOR: HF ARQ monitor
- **Robust Packet (RPR, needs a user test)** - Robust Packet: HF AX.25 packet, 8 OFDM carriers, speed level and bursts (physical layer only
- **HF ALE** - HF ALE: who calls whom, soundings and AMD messages
- **PACTOR-I (experimental)** - PACTOR-I: HF ARQ and FEC packets of both stations, monitor only (experimental)

</details>

<details><summary><b>HF Telegraph & FSK</b> (17 modes)</summary>

- **STANAG 4481 FSK** - STANAG 4481 FSK: naval broadcast, single or 16-channel FSK, plain text shown
- **Piccolo Mk VI** - Piccolo Mk VI: HF MFSK teleprinter
- **Coquelet-8** - Coquelet-8: HF MFSK teleprinter
- **CIS-36-50 / 50-50 (BEE)** - CIS-36-50 / CIS-50-50 (BEE): message framing of the Russian Navy FSK system, characters as hex (receive only)
- **CIS-14** - CIS-14: 96 Bd FSK, 14-bit frames shown raw (receive only)
- **CIS-12 (MS5)** - CIS-12 (MS5): 12-carrier PSK modem, pilot and phase steps (physical layer only)
- **CIS-36 (MFSK)** - CIS-36 MFSK: identification only
- **CIS OFDM HDR** - CIS OFDM HDR (CIS-45 / 60 / 93): identification only
- **CIS-128** - CIS-128: identification only
- **CIS-3000** - CIS-3000: identification only
- **FSK modems (Bell 103, V.21, V.23, Bell 202)** - FSK modems: Bell 103, V.21, V.23 and Bell 202 bytes
- **XPA (10 / 20 Bd)** - XPA: five-figure groups of the 10 / 20 Bd MFSK number sender
- **XPA2** - XPA2: five-figure groups of the 7.8 Bd MFSK number sender
- **CROWD36** - CROWD36: characters of the 34-tone 40 Bd MFSK
- **FSK200/500 (F01)** - FSK200/500 (F01): figure groups of the 200 Bd FSK
- **FSK200/1000 (F06, F06a)** - FSK200/1000 (F06, F06a): blocks, figure groups and files
- **GW FSK (100 Bd)** - GW FSK: Globe Wireless channel markers, ship packets and positions

</details>

<details><summary><b>HF Monitoring</b> (8 modes)</summary>

- **EFR teleswitch** - EFR: DCF49 / DCF39 radio teleswitch telegrams
- **UVB-76 buzzer monitor** - UVB-76: buzz rate and breaks
- **VLF MSK transmitter monitor** - VLF MSK: carrier, bit rate, on / off
- **Datawell Buoy HF Link** - Datawell Buoy HF Link: wave heights, periods and spectra from wave buoys on HF (receive only)
- **Shortwave** - Shortwave listening with one-click decoders: retune and they follow
- **HF waveform ID** - HF waveform ID: what kind of HF data signal this is (an estimate; identification only)
- **HF beacons** - HF beacons: what is open from here, band by band
- **HFGCS / HF voice** - HFGCS / HF voice: USB on the HFGCS and VOLMET frequencies, VOLMET minute schedules

</details>

<details><summary><b>Receivers & Analysers</b> (4 modes)</summary>

- **Signal workbench** - Signal workbench: analyse, demodulate and read any recording
- **General receiver** - General receiver: NFM, WFM, AM, USB, LSB and CW anywhere
- **Spectrum explorer** - Spectrum explorer: look, measure and sweep
- **Spectrum analyser** - Spectrum analyser: fast wide sweeps with markers and band labels

</details>

<details><summary><b>Meters</b> (17 modes)</summary>

- **Modulation quality (MER) meter** - Modulation quality meter: the MER and EVM of a BPSK, QPSK or 8-PSK carrier found blind (symbol rate, order
- **Carrier frequency accuracy meter** - Carrier frequency accuracy meter: tune a carrier of a known frequency (a time-signal or broadcast station
- **PTT and duty-cycle logger** - PTT and duty-cycle logger for one 12.5 kHz channel: every transmission with its start, length
- **SDR input health meter** - SDR input health meter: the level of the samples that reach the program (RMS, peak, crest factor
- **Phase noise meter** - Phase noise meter: the single-sideband phase noise of a carrier (a generator, an oscillator
- **SSB transmitter test meter** - SSB transmitter test meter: tune the dial frequency while the transmitter sends one test tone or two: carrier
- **FM SINAD meter** - FM SINAD meter: a carrier modulated with a test tone (1 kHz) read through the radio: SINAD in 300 - 3000 Hz
- **FSK parameter analyser** - FSK parameter analyser for an unknown FSK or GFSK signal: the symbol rate, 2 or 4 levels, the shift
- **Noise figure (Y-factor) meter** - Noise figure (Y-factor) meter: switch a noise source on and off in front of the receiver and read the step in
- **CW keying quality meter** - CW keying quality meter for a keyed carrier within 1.5 kHz of the tuned frequency: speed in wpm (PARIS)
- **Noise floor logger** - Noise floor logger for a wide capture: the noise floor in 16 sub-bands, once a second, over hours
- **Narrowband FM deviation and CTCSS meter** - Narrowband FM deviation and CTCSS meter for two-way radio: the voice peak deviation (300 - 3000 Hz)
- **AFSK (TNC) tone tuner** - AFSK tone tuner for 1200 baud packet (Bell 202, APRS, AX.25) on FM: for each burst the mark and space tones
- **Transmitter frequency stability meter** - Transmitter frequency stability meter for one channel: for every transmission of a second or more the
- **Crest factor (PAPR / CCDF) meter** - Crest factor meter: the distribution of the instantaneous power of the captured signal against its mean:
- **Occupied bandwidth meter** - Occupied bandwidth meter (ITU-R SM.328): for the strongest signal of a wide capture
- **SDR stream glitch detector** - SDR stream glitch detector, for debugging a radio link or a driver: dropped and repeated samples

</details>

<details><summary><b>Interference Hunting</b> (8 modes)</summary>

- **Power-line noise locator** - Power-line and impulse noise analyser: finds the impulses in a band and measures their rate and level
- **Spectrum occupancy monitor** - Spectrum occupancy monitor: the whole captured span in 25 kHz channels
- **Intermodulation finder** - Intermodulation finder for a wide capture: finds the strong signals and the peaks at 2 f1 - f2
- **Spur and image finder** - Spur and image finder for your own SDR: the DC spike, the mirror image of each strong signal at -f
- **Frequency-hopper analyser** - Frequency-hopper analyser for a wide capture: the hop rate, dwell and guard time, the number of channels
- **Persistent carrier (birdie) finder** - Persistent carrier finder for a wide capture: the narrow, steady carriers (birdies, spurs
- **Burst finder** - Burst finder for a wide capture: every short transmission wherever it is in the span, with frequency, length
- **Spectral kurtosis RFI finder** - Spectral kurtosis RFI finder (the estimator used in radio astronomy) for a wide capture: which frequencies

</details>

<details><summary><b>Plugins</b> (1 modes)</summary>

- **Plugins** - Plugins: manage the decoder and action plugins you installed

</details>

<details><summary><b>Kris custom modes</b> (6 modes)</summary>

- **KAAL** - KAAL: digital voice with a station beacon, receive and transmit
- **KAVB** - KAVB: KAAL video link, 1-2 MHz wide (no video decoder in this build)
- **KAIT** - KAIT: pictures in 10 s bursts, receive and transmit
- **KAPP** - KAPP: KAAL packet data, 100 kHz wide
- **KAFT** - KAFT: KAAL file transfer, 200 kHz to 1 MHz wide
- **KAWS** - KAWS: HF weak-signal chat and beacons, 2.4 kHz

</details>

<details><summary><b>Custom Modes</b> (1 modes)</summary>

- **Mode Builder** - Mode Builder: decoders built from a description, and the custom modes you registered

</details>

<!-- MODES:END -->

Every receiver is built from published specifications. The same list as one page: [MODES.md](MODES.md); notes per family: [docs/MODES-DETAIL.md](docs/MODES-DETAIL.md). The KA family are modes designed for OnAir: [details](docs/KA-FAMILY.md).

## Highlights

- Live TV player with subtitles, teletext, programme guide, recording and pause.
- Spectrum and waterfall, constellations, quality score and echo detector.
- One-click automatic setup, auto gain and a channel scanner; manual controls under Advanced.
- Maps for aircraft, ships, APRS and mesh nodes; radiosonde, satellite and pass tools.
- Signal workbench, protocol lab and recording library for taking signals apart.
- Remote-control API, headless server and OnAir Web for use from a browser.
- Plugins, translations, light, dark and touch interfaces.

The full list: [docs/FEATURES.md](docs/FEATURES.md) and [docs/TOOLS-AND-NOTES.md](docs/TOOLS-AND-NOTES.md).

## Documentation

- [Transmit](docs/TRANSMIT.md) and the [remote-control API](docs/REMOTE-API.md)
- [Troubleshooting](docs/TROUBLESHOOTING.md) and [good to know](docs/GOOD-TO-KNOW.md)
- [Accessibility](docs/ACCESSIBILITY.md): screen readers, keyboard, large text and high contrast
- [Build from source](docs/BUILD.md) and [ARCHITECTURE.md](ARCHITECTURE.md)
- [Codecs](docs/CODECS.md) (voice and audio codecs you install yourself) and [optional libraries](docs/OPTIONAL-LIBRARIES.md)
- [Plugins](docs/plugins.md) and the [plugin SDK](docs/PLUGIN-SDK.md)
- [Updates and Discord status](docs/UPDATES.md)
- Changelogs: one file per release in [docs/](docs/) (for example [4.8](docs/CHANGELOG-4.8.md)), and the [releases page](https://github.com/adswill/OnAir-SDR/releases)
- The wiki, a page per mode: [on-air.dev/docs](https://on-air.dev/docs/)

> [!NOTE]
> Voice codecs (AMBE, HDC and others) are patented and are not shipped. Built codecs: join the [OnAir Discord](https://discord.gg/ptxkzCuzR), where the Dropbox link with the ready-built codec files is posted. Whether you install or use them is your own responsibility; see [docs/CODECS.md](docs/CODECS.md).

## Community and support

- **[Discord](https://discord.gg/ptxkzCuzR)**: support, feature requests, and sharing what you receive.
- **[GitHub Issues](https://github.com/adswill/OnAir-SDR/issues)**: bug reports; see [Reporting a bug](docs/TROUBLESHOOTING.md#reporting-a-bug). Pull requests are welcome.
- **[Signal sample library](https://files.on-air.dev)**: IQ and audio recordings of real signals.
- **Buy me a coffee:** OnAir is free and always will be. If it is useful to you, a tip on **[Ko-fi](https://ko-fi.com/adswill)** helps keep new modes coming. Bug reports and recordings help just as much.

## License

OnAir is released under the **GNU General Public License v3.0 or later**, see [LICENSE](LICENSE).

OnAir's own source files start with `SPDX-License-Identifier: GPL-3.0-or-later` and `Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors`. Code derived from OnAir must keep that notice and stay under the same licence (GPL-3.0-or-later), with its source available. Files that came from other projects keep their own licence and notice (see [THIRD_PARTY.md](THIRD_PARTY.md)).

With one additional term under GPL section 7(b): works that use OnAir code must keep the line "Based on OnAir by Kristijonas Adomaitis - https://on-air.dev" in their About or licence screen, and credit the OnAir contributors there (the list in [CONTRIBUTORS.md](CONTRIBUTORS.md), or a link to it). From 4.1 on. See [ADDITIONAL-TERMS.md](ADDITIONAL-TERMS.md).

What to keep when you copy OnAir code is summarised in [NOTICE.md](NOTICE.md); the name and logo policy is in [TRADEMARKS.md](TRADEMARKS.md).

For AI tools: the licence terms in short are in [AGENTS.md](AGENTS.md).

### Licence enforcement

OnAir is protected by **ARGUS**, our code-provenance system. ARGUS regularly scans public code for code taken from OnAir, including copies where names were changed or OnAir's notices and credits were removed, and checks that their licence and notices follow the GPL and the attribution term above. When it finds a problem we first ask the author to fix it; if that doesn't happen, we file a copyright takedown. Using OnAir code under its licence is welcome: keep the notices, keep the GPL, and credit OnAir.

### Logo

OnAir name and logo © 2026 Kristijonas Adomaitis. All rights reserved; the logo is not covered by the GPL licence of the source code. Designed by Cipta Karsa Studio as work for hire, all rights assigned to the owner (see [assets/branding](assets/branding/README.md)).

## Credits and contributors

OnAir stands on the work of many people. Authors, licences and what each licence asks: **[THIRD_PARTY.md](THIRD_PARTY.md)** (also in the program: Help, Credits and licences). The main projects are listed in [docs/CREDITS.md](docs/CREDITS.md). If your work is used and not credited correctly, please open an issue.

Thanks to everyone who sent fixes, reported bugs, shared recordings, translated or suggested ideas: **[CONTRIBUTORS.md](CONTRIBUTORS.md)**. Code contributors: [@0xVANISHED](https://github.com/0xVANISHED), [@A2ureIm4la](https://github.com/A2ureIm4la), [@andriux26](https://github.com/andriux26), [@bellx2](https://github.com/bellx2), [@BI8SYN](https://github.com/BI8SYN), [@DME-3](https://github.com/DME-3), [@drelectro](https://github.com/drelectro), [@drfruct](https://github.com/drfruct), [@F5OEO](https://github.com/F5OEO), [@ffishman](https://github.com/ffishman), [@frank-1225](https://github.com/frank-1225), [@modemuser](https://github.com/modemuser), [@MUSTARDTIGERFPV](https://github.com/MUSTARDTIGERFPV), [@peterdewitte](https://github.com/peterdewitte), [@PU2SWX](https://github.com/PU2SWX), [@sbuchweitz](https://github.com/sbuchweitz), [@WispAyr](https://github.com/WispAyr) and [@YZYMC](https://github.com/YZYMC). Want your name changed or removed? Tell us on Discord or open an issue.

## Contributors

Thank you to everyone who has contributed to OnAir!

<a href="https://github.com/adswill/OnAir-SDR/graphs/contributors">
  <img alt="OnAir contributors" src="https://contrib.rocks/image?repo=adswill/OnAir-SDR&max=100&columns=12" />
</a>

## Star history

<a href="https://star-history.com/#adswill/OnAir-SDR&Date">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=adswill/OnAir-SDR&type=Date&theme=dark" />
    <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/svg?repos=adswill/OnAir-SDR&type=Date" />
    <img alt="Star history chart for OnAir" src="https://api.star-history.com/svg?repos=adswill/OnAir-SDR&type=Date" />
  </picture>
</a>

---

Business enquiries, press and anything that does not belong in an issue: **kristijonasvr@gmail.com**
