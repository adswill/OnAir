# OnAir modes

Every mode in OnAir's mode list, grouped as in the app. Generated from `app/ui/mode_table.cpp` by `tools/gen_modes_list.py`; don't edit by hand. The quick gate fails when this file is out of date.

**410 modes.**

## TV (20)

- **DVB** - DVB-T2 and DVB-T, automatic (Europe, Middle East, Africa, Asia, Australia)
- **TV (auto)** - TV, automatic: the standard and its parameters are measured from the signal
- **ATSC** - ATSC 1.0, 8-VSB (US, Canada, Mexico, South Korea)
- **ATSC 3.0** - ATSC 3.0, NextGen TV
- **ISDB-T** - ISDB-T (Japan, Brazil, South America)
- **ISDB-TSB** - ISDB-TSB: Japanese narrow-band broadcasting of one or three ISDB-T segments (430 kHz or 1.3 MHz). Tune the centre of the band, 2 Msps
- **DVB-S/S2** - DVB-S / S2 / S2X satellite television, needs a dish and an LNB
- **DVB-NIP** - DVB-NIP: internet data over DVB-S2, service lists and files (receive only)
- **Internet TV (IPTV)** - Internet TV: playlists and stream addresses (HLS, MPEG-TS, UDP, RTP), no radio needed
- **TV sat beacon decoder** - TV sat beacon decoder: carrier level, offset and drift, with telemetry frames and a decoded view when the beacon carries data
- **DTMB** - DTMB digital terrestrial television (China, Hong Kong, Macau, Cuba, Pakistan)
- **ISDB-S (BS)** - ISDB-S, BS satellite TV of Japan (ARIB STD-B20), clear streams only
- **DVB-SH** - DVB-SH: satellite and terrestrial mobile TV (S band 2170 - 2200 MHz, also UHF and L band), OFDM and TDM forms
- **DVB-C2** - DVB-C2 second generation digital cable television (OFDM), needs the cable network as the input (not an antenna)
- **DVB-C** - DVB-C digital cable television, needs the cable network as the input (not an antenna)
- **Analog TV** - Analogue television (PAL, SECAM, NTSC)
- **FPV video (analog)** - Analog FPV video (frequency modulated PAL / NTSC, 5.8 GHz bands A / B / E / F / Raceband / Low race and 1.2 GHz): every channel with its level, a scan that tunes to the strongest transmitter, the live picture with its sound subcarrier (6.0 / 6.5 MHz), snapshots and a recording as numbered pictures. The on-screen display of the flight controller is part of the picture, not decoded. Needs a radio with 20 Msps (a HackRF)
- **MAC** - MAC/packet satellite TV: picture, 4:3 / 16:9, channel name, digital sound, EuroCrypt detected
- **MUSE** - MUSE Hi-Vision: the 1125-line 16:9 analogue HDTV of the Japanese BS satellites, FM, about 27 MHz wide; picture only, the sound is not decoded
- **CMMB** - CMMB, the Chinese mobile multimedia broadcasting channel (GY/T 220.1-2006): beacon, OFDM, RS and LDPC, transport stream out

## Broadcast Radio (11)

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

## Aircraft Datalinks (12)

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

## Navaids & Radar (9)

- **Airband** - Airband: tower, ground and ATIS voice on several channels at once
- **VOR** - VOR: your bearing from a navigation beacon, its Morse identification and voice
- **ILS** - ILS: left / right of the runway centreline and above / below the glide path
- **NDB** - NDB: the Morse identification of a long-wave navigation beacon
- **SELCAL (aircraft tone call)** - SELCAL: which aircraft is being called on the channel
- **GBAS VDB** - GBAS VDB: burst structure of satellite landing data
- **DME** - DME: distance measuring equipment beacons, pulse pairs and ident
- **eLoran / Loran-C** - eLoran / Loran-C: 100 kHz hyperbolic navigation pulses, GRI and station arrival times
- **ILS marker beacons (75 MHz)** - ILS marker beacons: outer, middle and inner marker tones and keying

## Radar (7)

- **Mode S uplink** - Mode S uplink: interrogators, rotation periods, aircraft asked for registers, TCAS coordination
- **Marine radar (detect)** - Marine radar: rotation and pulse pattern
- **Weather radar (detect)** - Weather radar: scan pattern and pulse timing
- **GRAVES meteor echoes** - GRAVES: meteor echo list
- **Radar pulse analyser** - Radar pulses: PRI, width, stagger, antenna turn
- **CODAR / HF ocean radar** - CODAR / HF ocean radar: the coastal radar chirps on the HF bands (receive only)
- **SSR interrogations (1030 MHz)** - SSR interrogations: which modes the radars around you ask, and how often

## Drones & Light Aviation (6)

- **Drone Remote ID** - Drone Remote ID: drones and their operators, from the identification every drone must broadcast
- **FANET** - FANET: paragliders and gliders over LoRa
- **OGN tracker** - OGN tracker: gliders broadcasting on 868 MHz
- **FLARM** - FLARM aircraft: gliders and light aircraft on 868 MHz
- **PilotAware P3i** - PilotAware P3i aircraft on 869.525 MHz
- **DJI drones** - DJI drones: OcuSync / Lightbridge-like signals by shape, and DroneID packets decoded

## Maritime (7)

- **AIS** - AIS: ship positions and identities
- **VDES** - VDES: ASM frames decoded, VDE-TER bursts logged and classified
- **NAVTEX** - NAVTEX: safety messages for ships on 518 and 490 kHz
- **DSC** - DSC: digital selective calling between ships and coast stations
- **Weather fax** - Weather fax: HF radiofax charts for ships
- **Marine VHF** - Marine VHF: channel picker, scan, 16 watch, whole-span activity list, recording; regional plans (ITU, Europe, Baltic, USA, Canada)
- **ATIS (inland waterways)** - ATIS: identity of the ship that just stopped talking (country, call sign, name), message list, stations heard, narrow FM audio of the channel

## Navigation (6)

- **GNSS** - GNSS: satellite tracking and position fix
- **DGPS beacon** - DGPS beacons: the differential correction stations that broadcast GPS corrections
- **GNSS interference detector** - GNSS interference: class, level, sweep
- **NavIC** - NavIC navigation message, L5
- **SBAS** - SBAS: the correction messages of the geostationary augmentation satellites
- **RTK radio (RTCM3)** - RTK radio links: RTCM 3 corrections, base position and message counts (receive only)

## Mobile & Data Satellites (16)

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
- **Inmarsat (all carriers)** - Inmarsat: all Aero P and Inmarsat-C carriers at once, needs an L-band antenna and a wide radio (needs a user test)
- **Inmarsat BGAN** - Inmarsat BGAN: forward carriers, bearer types, spot beams and network from the broadcast signalling (needs a user test, signalling only)

## CubeSats & Small Sats (20)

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

## Rescue & Tracking (5)

- **COSPAS-SARSAT 406 MHz** - COSPAS-SARSAT: 406 MHz distress beacon messages decoded, with the country and position on a map (receive only; test and self-test beacons are marked)
- **Argos** - Argos: PTT uplink IDs and data at 401.65 MHz, or the 465.9875 MHz satellite downlink with its Doppler (receive only)
- **GOES DCS** - GOES DCS: river gauges, weather stations and buoys reporting through the GOES and Meteosat satellites
- **Meteosat HRDCP** - Meteosat HRDCP: high rate weather and hydrology platforms reporting through Meteosat
- **ELT 121.5 MHz** - ELT 121.5 MHz: swept-tone detection

## Weather Sats - Low Rate (13)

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

## Weather Sats - High Rate (37)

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

## Weather & Sondes (6)

- **NOAA Weather Radio SAME** - NOAA Weather Radio SAME: weather and emergency alerts, decoded and explained (receive only)
- **Radiosonde** - Radiosonde weather balloons: position, altitude and weather data
- **Horus balloons** - Horus Binary and RTTY high-altitude balloons: position, altitude, temperature, voltage, satellites (receive only)
- **Time signals** - Time signals: the time stations and your computer clock against them
- **e-Czas (225 kHz, Poland)** - e-Czas: Polish official time on 225 kHz long wave, decoded; needs a long-wave capable radio or an upconverter
- **SSDV pictures** - SSDV: balloon and satellite pictures, built up packet by packet

## Science & Sensing (15)

- **Radio Jove bursts** - Radio Jove: burst list
- **Beacon propagation monitor** - Beacon monitor: path class, level, Doppler spread
- **Fading analyser** - Fading: K-factor, fade rate and depth, Doppler spread
- **Sferics (lightning)** - Sferics: lightning strikes counted from their radio crackle
- **Lightning position (network)** - Lightning position: strikes located from several stations' arrival times
- **Schumann resonance monitor** - Schumann resonances: ELF peaks near 7.83 Hz, a spectrogram, the fundamental over time and transient events (needs an ELF sensor input)
- **Whistler and tweek detector** - Whistlers and tweeks: VLF lightning-launched tones found in a spectrogram, with time and dispersion (needs a VLF audio input)
- **Radio Jove** - Radio Jove: bursts and the background at 20.1 MHz in a spectrogram, with an event list and CSV (receive only)
- **e-CALLISTO solar bursts** - e-CALLISTO style solar bursts: spectrogram, burst list with drift rate, CSV (one capture of the radio, no frequency sweep)
- **SuperSID (VLF)** - SuperSID: VLF station levels and the sudden changes of solar flares, receive only
- **Riometer** - Riometer: ionospheric absorption from the cosmic noise level, receive only
- **Pulsar folding** - Pulsar folding: dedisperse and fold a record to find a pulsar, needs a dish or array
- **Meteor scatter** - Meteor scatter: pings of meteor trails reflecting a distant beacon, counted and logged
- **Ionospheric sounders** - Ionospheric sounders: chirp ionosondes and the ionogram they give
- **Radio astronomy** - Radio astronomy: the hydrogen line of the Milky Way

## Two-way Radio (24)

- **DMR** - DMR (Digital Mobile Radio), two-slot TDMA
- **Digital voice (auto)** - Digital voice, automatic: every system in the span found from the signal itself, with how sure
- **NXDN** - NXDN: unit IDs, talkgroups, status and short data, site information
- **P25** - P25: talkgroups, unit IDs, trunking sites and channels, voice grants (receive only; encrypted calls are only reported)
- **P25 Phase 2** - P25 Phase 2: two time slots, talkgroups, unit IDs, voice channel grants, site status (receive only; encrypted calls are only reported; AMBE+2 voice needs your own codec plug-in)
- **dPMR / PMR446** - dPMR: own and called IDs, colour codes, status and short messages, PMR446 channel scan
- **CB radio** - CB radio: channel 9 and 19, AM / FM / USB / LSB per transmission, a busy-channel list, call log and recording (receive only)
- **FRS / GMRS** - FRS / GMRS: channels 1 to 22, the CTCSS / DCS tone heard on each, call log and recording (receive only)
- **PMR446 analog** - PMR446 analog: channels 1 to 16, the CTCSS / DCS tone heard on each, call log and recording (receive only)
- **FM (two-way radio)** - FM two-way radio: PMR446, FRS / GMRS, MURS and business channels, in the general receiver (narrow FM, squelch on)
- **MDC-1200** - MDC-1200: unit ID, opcode and argument of each burst, with the carrier it came on (receive only; Kenwood FleetSync is a separate mode)
- **Wireless mic finder** - Wireless mic finder: candidates in the microphone bands, analog FM or not, audio of the one you pick (needs a wide radio)
- **Kenwood FleetSync** - Kenwood FleetSync: fleet and unit number of each burst, with the carrier it came on (receive only)
- **Tone decoders (CTCSS, DCS, DTMF, selcall)** - Tone decoders: CTCSS, DCS, DTMF, ZVEI / CCIR / EEA selcall, SELCAL and two-tone pages from FM audio or a sound card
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

## Cellular & Rail (12)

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

## Pagers (6)

- **ERMES paging** - ERMES: European paging on 169 MHz
- **MOBITEX** - MOBITEX: packet data frames from base stations (receive only)
- **POCSAG** - POCSAG pager messages
- **FLEX** - FLEX pager messages
- **Golay paging (GSC)** - GSC pager messages
- **Multitone Paging** - Multitone Paging: tone and FFSK pagers for hospitals and sites, detector only (receive only)

## Smart Devices & RFID (12)

- **EM4100 LF RFID (125 kHz)** - EM4100 tags: ID and modulation depth
- **UHF RFID reader (EPC Gen2)** - UHF RFID: reader commands, Tari and tag rate
- **Qi wireless charging** - Qi: packets from the phone to the charger
- **OOK / ASK pulse analyser** - OOK analyser: modulation, bits, timings, repeats
- **ISM sensors** - ISM sensors: weather stations, TPMS, remotes and meters around you (the rtl_433 idea)
- **Sub-GHz sensors** - Sub-GHz sensors: the rtl_433 decoders with a live sensor list, history, export and an unknown signal analyser (RTL-SDR or HackRF at 250 kHz and up)
- **ANT+ sensors** - ANT+ sensors on 2457 MHz (and other ANT networks on their own channel): heart rate straps and watches, bike speed, cadence and power sensors, footpods, environment sensors, as a watch or bike computer hears them: 1 Mbit/s GFSK frames with the device number, type and the data page, the heart rate with the beat count and R-R interval plotted over time, power, cadence, speed, temperature, manufacturer, serial and battery pages. Receive only: nothing is sent, paired or acknowledged, and only the open broadcasts are shown. Needs a radio that reaches 2.4 GHz at 4 Msps (HackRF, Pluto, LimeSDR, BladeRF, USRP).
- **DECT cordless phones** - DECT cordless phones and base stations on the ten carriers 1881.792 - 1897.344 MHz (Europe; 1.152 Mbit/s GFSK, 10 ms frames of 24 slots): every base station from the beacon it sends every frame, with its RFPI (the manufacturer code and system number inside it), level and the slots it uses, the system information tails and a burst log with base and handset bursts. Activity and signalling only: calls are encrypted and the voice is not decoded, nothing is transmitted. Needs a radio that reaches 1.9 GHz at 5 Msps or more (HackRF, Pluto, LimeSDR, BladeRF, USRP, SDRplay).
- **Wireless M-Bus (meters)** - Wireless M-Bus: the utility meters around you, their IDs and readings (encrypted data stays encrypted)
- **NFC / RFID 13.56 MHz** - NFC / RFID 13.56 MHz: ISO 14443 A/B and ISO 15693 frames, tag UIDs and NDEF (receive only, nothing cloned)
- **Z-Wave** - Z-Wave: smart home networks, nodes and commands from the headers (receive only, encrypted payloads stay encrypted)
- **SCADA radio telemetry (Modbus, DNP3)** - SCADA telemetry: Modbus RTU and DNP3 over utility data radios (receive only; check local law)

## Mesh & LoRa (17)

- **LoRaWAN** - LoRaWAN: IoT devices around you, from the headers every gateway receives
- **LR-FHSS** - LR-FHSS: long-range hopping LoRa uplinks, with hop pattern, DevAddr and frame counter
- **Meshtastic** - Meshtastic: LoRa mesh network nodes and messages
- **MeshCore** - MeshCore: LoRa mesh network nodes and messages
- **Zigbee / 802.15.4** - Zigbee / 802.15.4: networks and devices from the headers every sniffer sees (receive only, no decryption; needs a fast 2.4 GHz radio)
- **WirelessHART** - WirelessHART: networks, devices and packet types from the link and network headers (payloads encrypted)
- **Thread** - Thread: networks and devices from beacons and 802.15.4 headers, 6LoWPAN where sent in the clear (receive only, encrypted traffic is shown as encrypted; needs a fast 2.4 GHz radio)
- **Wi-Fi HaLow (802.11ah)** - Wi-Fi HaLow / 802.11ah: the long-range sub-GHz networks around you from their beacons (receive only, no decryption)
- **Amazon Sidewalk** - Amazon Sidewalk (Echo, Ring and Tile devices bridge it), sub-GHz 50 kbit/s FSK on 902.2 - 927.8 MHz, receive only: every 200 kHz channel of the capture at once, the beacons (gateway and network IDs, hop seed) and the data frame headers (source, destination, sequence, length). The payloads are encrypted and are not decoded.
- **Wi-SUN FAN** - Wi-SUN FAN: smart meter and street light mesh networks, nodes and links (receive only, no decryption)
- **LoRa (raw)** - LoRa (raw): point-to-point LoRa frames as hex and text, SF / bandwidth set or searched (receive only, no decryption)
- **Sigfox** - Sigfox: uplink device IDs, counters and payloads at 868 / 902 MHz (receive only, no keys)
- **LoRaWAN (all channels)** - LoRaWAN (all channels): every channel of a regional plan at once, headers only
- **Reticulum (RNode)** - Reticulum / RNode: LoRa mesh network monitor. Tune the channel and pick bandwidth and spreading factor under Advanced, or leave the automatic search on
- **mioty** - mioty: telegram-splitting LPWAN for sensors (868 MHz in Europe). Tune the channel centre (868.18 MHz), 1 Msps or more. Uplink only
- **DECT NR+** - DECT NR+ (ETSI TS 103 636): the license-exempt 1.9 GHz mesh standard. Tune the channel centre (1881.792 MHz and up in 0.864 MHz steps), 4 Msps. Control field only
- **Flipper Zero Sub-GHz chat** - Flipper Zero Sub-GHz chat: talk to Flippers on 433.92 MHz, plain or AES-encrypted (receive and send)

## Radio Control & Drones (10)

- **RC model PPM (72 MHz)** - RC model PPM: channel count and stick values
- **ExpressLRS** - ExpressLRS: open-source RC link. Receive only. Tune the middle of the hop plan (EU868 866.4 MHz) with a wide sample rate
- **MAVLink (SiK radio)** - MAVLink over SiK telemetry radios (ArduPilot, PX4). Receive only. A wider capture covers more hop channels
- **FrSky RC (D8 / D16)** - FrSky ACCST D8 / D16: 2.4 GHz RC link monitor, receive only. Needs a 2.4 GHz SDR
- **FlySky RC (AFHDS / 2A)** - FlySky AFHDS / AFHDS 2A: 2.4 GHz RC link monitor, receive only. Needs a 2.4 GHz SDR
- **Futaba RC (S-FHSS)** - Futaba S-FHSS: 2.4 GHz RC link monitor, receive only. Needs a 2.4 GHz SDR
- **Spektrum RC (DSM2 / DSMX)** - Spektrum DSM2 / DSMX: 2.4 GHz RC link monitor, receive only. 8 Msps or more around 2.44 GHz
- **TBS Crossfire** - TBS Crossfire 868 / 915 MHz long-range RC link, identification and measurements only: the radio protocol is not published, so no packet is decoded. The 150 Hz FSK mode is recognised from its hop pattern (6.67 ms hops on a 260 kHz grid, uplink and downlink); you see the band, the hop channels heard, the packet rate and the signal level. The 50 Hz and 4 Hz LoRa modes are not identified.
- **wfb-ng / OpenHD** - wfb-ng / OpenHD: open digital video links for drones (Wi-Fi radios in monitor mode). Receive only. 20 Msps. Video stays encrypted, structure only
- **nRF24L01 (needs a user test)** - nRF24L01: Enhanced ShockBurst frames of mice, sensors and remotes on one 2.4 GHz channel (needs a 2.4 GHz SDR)

## Wireless Networks (8)

- **Auracast** - Auracast: Bluetooth LE Audio broadcasts, with name, language and LC3 sound
- **Bluetooth LE** - Bluetooth LE: the advertising packets devices broadcast openly
- **BLE tracker detector** - BLE tracker detector: item trackers around you, and an alert for one that follows you
- **ESP-NOW** - ESP-NOW: ESP8266 / ESP32 packets on a 2.4 GHz Wi-Fi channel, devices and payloads (receive only; needs 20 MHz of bandwidth)
- **Bluetooth Classic** - Bluetooth Classic: devices and piconets by LAP, discoverable devices with address and class of device (receive only)
- **Wi-Fi networks** - Wi-Fi networks: the access points around you, from the beacons they broadcast
- **New Packet Radio (NPR-70)** - New Packet Radio (NPR-70): 4GFSK IP modems on 70 cm. Tune the channel centre, 4 Msps. Sync words and network ID only
- **WINMOR** - WINMOR: Winlink HF sound card modem, retired in 2020. Tune the dial frequency (upper sideband), any sample rate. Pilot detection only

## Vehicles & Roads (3)

- **DSRC road toll (EN 12253)** - Road toll beacons: frame structure only
- **802.11p V2X (ITS-G5, DSRC)** - 802.11p: vehicle safety messages on 5.9 GHz
- **C-V2X (structure)** - C-V2X: LTE sidelink, structure only

## Amateur - Weak Signal (18)

- **QRSS grabber** - QRSS: very slow Morse read from a spectrogram, receive only
- **DFCW grabber** - DFCW: slow Morse with a frequency for dots and one for dashes, receive only
- **FSK441** - FSK441: meteor scatter pings, 441 baud 4-FSK, receive only
- **JT6M** - JT6M: 6 m meteor and ionospheric scatter, 44-tone FSK, receive only
- **Moon echo (EME) test** - Moon echo test: delay, Doppler shift, level and spread of your own signal reflected from the Moon (receive only)
- **Aurora / Es / TEP beacons** - Beacon events: openings of a VHF beacon logged with time, S/N, Doppler width and a character class (aurora / TEP / sporadic-E like)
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

## Amateur - Text Modes (19)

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
- **ROS (HF)** - ROS (HF): detects the ROS weak-signal mode and its sub-mode, marks it on the waterfall; text decoding partial (needs a public spec)

## Amateur - Images & Data (2)

- **SSTV** - SSTV: slow-scan television pictures
- **HamDRM** - HamDRM: digital SSTV pictures (EasyPal, QSSTV DRM)

## Amateur - Voice & Packet (11)

- **Simplex FM** - Simplex FM: amateur voice on 2 m, 70 cm and 10 m, in the general receiver (narrow FM, squelch on)
- **CATS** - CATS: balloon packet radio, 9600 bd 2-FSK, callsign, position, altitude, comment
- **FreeDV** - FreeDV: open digital voice on HF
- **M17** - M17: open digital voice, text messages and positions on VHF / UHF
- **D-STAR** - D-STAR: callsigns, repeaters, messages and D-PRS positions on VHF / UHF
- **Yaesu Fusion** - Yaesu Fusion: source / destination callsigns, repeater, call mode and slow data (voice only with a codec you install)
- **APRS (AFSK)** - APRS and AX.25 packet radio, 1200 bd AFSK on VHF (not LoRa APRS)
- **LoRa APRS** - LoRa APRS: APRS stations over LoRa on 433 MHz
- **MeshCom** - MeshCom: amateur LoRa mesh messages and positions on 433 MHz
- **Ham FM repeaters** - Ham FM repeaters: 2 m and 70 cm outputs with offsets, the tone heard on each, call log and recording (receive only)
- **HF packet 300 Bd** - HF packet 300 Bd: AX.25 frames, full decode

## HF Data (16)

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
- **Robust Packet (RPR, needs a user test)** - Robust Packet: HF AX.25 packet, 8 OFDM carriers, speed level and bursts (physical layer only, needs a recording)
- **HF ALE** - HF ALE: who calls whom, soundings and AMD messages
- **PACTOR-I (experimental)** - PACTOR-I: HF ARQ and FEC packets of both stations, monitor only (experimental)

## HF Telegraph & FSK (17)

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

## HF Monitoring (8)

- **EFR teleswitch** - EFR: DCF49 / DCF39 radio teleswitch telegrams
- **UVB-76 buzzer monitor** - UVB-76: buzz rate and breaks
- **VLF MSK transmitter monitor** - VLF MSK: carrier, bit rate, on / off
- **Datawell Buoy HF Link** - Datawell Buoy HF Link: wave heights, periods and spectra from wave buoys on HF (receive only)
- **Shortwave** - Shortwave listening with one-click decoders: retune and they follow
- **HF waveform ID** - HF waveform ID: what kind of HF data signal this is (an estimate; identification only)
- **HF beacons** - HF beacons: what is open from here, band by band
- **HFGCS / HF voice** - HFGCS / HF voice: USB on the HFGCS and VOLMET frequencies, VOLMET minute schedules, a scan that steps through them (receive only)

## Receivers & Analysers (4)

- **Signal workbench** - Signal workbench: analyse, demodulate and read any recording
- **General receiver** - General receiver: NFM, WFM, AM, USB, LSB and CW anywhere
- **Spectrum explorer** - Spectrum explorer: look, measure and sweep
- **Spectrum analyser** - Spectrum analyser: fast wide sweeps with markers and band labels

## Meters (17)

- **Modulation quality (MER) meter** - Modulation quality meter: the MER and EVM of a BPSK, QPSK or 8-PSK carrier found blind (symbol rate, order, carrier offset, roll-off), 300 baud to about 40 kBd in the default 250 ksps channel. Hard decisions: below about 8 dB MER the number reads too good. QAM, APSK, FSK and OFDM are not measured. Simulated signals only
- **Carrier frequency accuracy meter** - Carrier frequency accuracy meter: tune a carrier of a known frequency (a time-signal or broadcast station, a GPS-locked beacon) and read the radio's error in Hz and parts per million, its drift in ppm per hour, the Allan deviation from 1 to 32 s, and steps or loss of the carrier. The reading is the radio's error plus the transmitter's. Simulated signals only
- **PTT and duty-cycle logger** - PTT and duty-cycle logger for one 12.5 kHz channel: every transmission with its start, length, strength and the gap since the one before; kerchunks (key-ups under half a second), a stuck key after 3 minutes, the duty cycle over the run and the last ten minutes, and the rate per hour. Short fades inside one over do not split it. Simulated signals only
- **SDR input health meter** - SDR input health meter: the level of the samples that reach the program (RMS, peak, crest factor, dB re full scale), clipping, the DC offset, and the IQ gain and phase mismatch read blind from the samples with the image rejection they cause, with a plain verdict (too low, good, high, overload). Reads this input, not the radio's specification. Simulated signals only
- **Phase noise meter** - Phase noise meter: the single-sideband phase noise of a carrier (a generator, an oscillator, a beacon) in dBc/Hz at 10 Hz to 100 kHz offsets, the spurs next to it and the integrated jitter, from averaged high-resolution spectra. The radio's own oscillator and noise floor are part of the reading: tuning a good source on a poor SDR measures the SDR. Simulated signals only
- **SSB transmitter test meter** - SSB transmitter test meter: tune the dial frequency while the transmitter sends one test tone or two: carrier leak, opposite sideband and audio harmonics (one tone), or IMD3, IMD5 and IMD7 under one tone and under PEP (two tones), with the sideband detected. Products under the noise are reported as such. It measures at this radio: use the attenuator to see that the numbers are the transmitter's. Simulated signals only
- **FM SINAD meter** - FM SINAD meter: a carrier modulated with a test tone (1 kHz) read through the radio: SINAD in 300 - 3000 Hz (flat weighting), THD, peak deviation and carrier offset, with the 12 dB SINAD crossing logged. Measures the transmitter, the path and this SDR together; FM thresholding makes it fall faster than theory under about 10 dB carrier to noise. Simulated signals only
- **FSK parameter analyser** - FSK parameter analyser for an unknown FSK or GFSK signal: the symbol rate, 2 or 4 levels, the shift, the modulation index (MSK is 0.5), the centre frequency and the eye quality, to know which decoder to try and with what settings. A plain FM discriminator in the whole channel: needs a clean signal (about 18 dB over the noise in 50 kHz for 9600 Bd). Does not decode. Simulated signals only
- **Noise figure (Y-factor) meter** - Noise figure (Y-factor) meter: switch a noise source on and off in front of the receiver and read the step in the middle 200 kHz of the capture: Y in dB, and the receiver noise figure NF = ENR - 10 log(Y - 1) for the common source values (ENR 5, 6.5, 15, 25 dB; read the line for your source). Needs fixed gain (no AGC) and only noise in the band. Simulated signals only
- **CW keying quality meter** - CW keying quality meter for a keyed carrier within 1.5 kHz of the tuned frequency: speed in wpm (PARIS), dit and dah lengths and their ratio (ideal 3), element, character and word gaps as multiples of the dit, weight, dit scatter (keyer or hand), rise and fall times of the edges (key clicks) and chirp. Rise times under about 1.5 ms read 1.5 ms. Does not copy the text. Simulated signals only
- **Noise floor logger** - Noise floor logger for a wide capture: the noise floor in 16 sub-bands, once a second, over hours (the median bin power, so narrow signals do not count), with the 10th, 50th and 90th percentiles, a baseline from the last ten minutes, and rows when a sub-band rises 3 dB or more for 3 s (a switching supply, an inverter, an LED lamp, a neighbour) and when it falls back; a gain change that moves every sub-band is logged as one whole-band row. Relative dB, not calibrated. Simulated signals only
- **Narrowband FM deviation and CTCSS meter** - Narrowband FM deviation and CTCSS meter for two-way radio: the voice peak deviation (300 - 3000 Hz), the CTCSS tone (frequency, nearest of the 50 standard tones, deviation in Hz and as a share of 2.5 and 5 kHz), the carrier offset, and over-deviation events over 2.5 and 5 kHz. DCS is not measured. Not a type-approval instrument. Simulated signals only
- **AFSK (TNC) tone tuner** - AFSK tone tuner for 1200 baud packet (Bell 202, APRS, AX.25) on FM: for each burst the mark and space tones (error against 1200 and 2200 Hz), the twist (space over mark, dB), the peak deviation (3 kHz is the usual aim on 25 kHz), the length and the gap before it, for setting a TNC or a radio's data input level. Does not decode the packets. Simulated signals only
- **Transmitter frequency stability meter** - Transmitter frequency stability meter for one channel: for every transmission of a second or more the frequency at the start and at the end, the key-up step, the settling time, the drift in Hz per second and the mean offset in Hz and ppm, to see a transmitter warm up and drift. Best with a carrier, a tone or a quiet transmission (speech skews single readings). Simulated signals only
- **Crest factor (PAPR / CCDF) meter** - Crest factor meter: the distribution of the instantaneous power of the captured signal against its mean: crest factor, and the levels exceeded 10, 1, 0.1 and 0.01 percent of the time (CCDF), with Gaussian theory beside them (3.6, 6.6, 8.4, 9.6 dB) to tell OFDM or multi-carrier (Gaussian), single-carrier PSK, constant-envelope FM or FSK, clipped or impulsive signals. Includes the radio's own noise and limits. Simulated signals only
- **Occupied bandwidth meter** - Occupied bandwidth meter (ITU-R SM.328): for the strongest signal of a wide capture, the 99 percent occupied bandwidth, the bandwidths at 3, 6, 20 and 26 dB below the peak, the centre against the tuned frequency, the signal to noise ratio and the adjacent and alternate power (dB under the signal, bands as wide as the signal at 1.25 and 2.5 bandwidths). What arrives at this radio, noise and neighbours included. Simulated signals only
- **SDR stream glitch detector** - SDR stream glitch detector, for debugging a radio link or a driver: dropped and repeated samples (a phase step of the strongest steady tone, with the number of samples), runs of zero samples, a block sent twice, and level steps of 1 dB or more (an AGC or gain change), each with its time. A drop cannot be seen without a steady tone 20 dB over the noise. Simulated signals only

## Interference Hunting (8)

- **Power-line noise locator** - Power-line and impulse noise analyser: finds the impulses in a band and measures their rate and level, and tells a repetition at twice the mains frequency (100 / 120 Hz, an arcing insulator or a faulty lamp) from a half-wave one (50 / 60 Hz), a steady switching supply and random static. For hunting the source of interference with an antenna in hand. Simulated signals only
- **Spectrum occupancy monitor** - Spectrum occupancy monitor: the whole captured span in 25 kHz channels, judged busy or idle every 10 ms against a noise floor that follows the quietest channels. Per channel the share of the time it was busy, the number of transmissions and the longest one; the band occupancy; every finished transmission is listed with its length and strength. What this radio hears in this place. Simulated signals only
- **Intermodulation finder** - Intermodulation finder for a wide capture: finds the strong signals and the peaks at 2 f1 - f2, 2 f2 - f1 and f2 - f1, and tests whether such a peak follows the law of a product as the signals fade (it moves 2 dB per dB of f1 and 1 dB per dB of f2 for a third-order product) or is a transmitter of its own. With steady signals it says it cannot tell. Simulated signals only
- **Spur and image finder** - Spur and image finder for your own SDR: the DC spike, the mirror image of each strong signal at -f (image rejection in dB and the gain or phase mismatch it implies), second and third harmonics folded into the span, and steady spurs at multiples of fs / 16. A peak counts as an image only if it follows the signal; steady signals give "cannot tell". Simulated signals only
- **Frequency-hopper analyser** - Frequency-hopper analyser for a wide capture: the hop rate, dwell and guard time, the number of channels, their spacing and the span of one hopper (the strongest narrow signal), from at least 40 dwells on 3 channels. Needs a clear signal (about 12 dB over the noise in 25 kHz); channels closer than about 1.5 bins (fs / 256) are not told apart. Does not follow the sequence. Simulated signals only
- **Persistent carrier (birdie) finder** - Persistent carrier finder for a wide capture: the narrow, steady carriers (birdies, spurs, switching supplies, a neighbour's equipment) present most of the time, with frequency to a few Hz, level, drift in Hz per minute, scatter, and whether each is a bare carrier or something modulated. A new and a vanished carrier are logged. It lists; it does not name the source. Simulated signals only
- **Burst finder** - Burst finder for a wide capture: every short transmission wherever it is in the span, with frequency, length, bandwidth (narrow or wide) and level, many at once; bursts at one frequency that repeat with a steady spacing (a telemetry sensor, a key fob, a beacon) are reported as repeating every T s. Needs about 14 dB over the noise in a bin of fs / 256. Lists and times; does not decode. Simulated signals only
- **Spectral kurtosis RFI finder** - Spectral kurtosis RFI finder (the estimator used in radio astronomy) for a wide capture: which frequencies hold something that is not Gaussian noise, and whether it is a steady carrier (SK under 1) or pulsed (SK over 1: radar, TDMA bursts, arcing, switching supplies), with the share of the band that is clean and the share of frames at full power for pulsed ones. Lists and classifies; does not say what the source is. Simulated signals only

## Plugins (1)

- **Plugins** - Plugins: manage the decoder and action plugins you installed

## Kris custom modes (6)

- **KAAL** - KAAL: digital voice with a station beacon, receive and transmit
- **KAVB** - KAVB: KAAL video link, 1-2 MHz wide (no video decoder in this build)
- **KAIT** - KAIT: pictures in 10 s bursts, receive and transmit
- **KAPP** - KAPP: KAAL packet data, 100 kHz wide
- **KAFT** - KAFT: KAAL file transfer, 200 kHz to 1 MHz wide
- **KAWS** - KAWS: HF weak-signal chat and beacons, 2.4 kHz

## Custom Modes (1)

- **Mode Builder** - Mode Builder: decoders built from a description, and the custom modes you registered
