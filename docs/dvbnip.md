# DVB-NIP (native IP over DVB-S2)

DVB-NIP (ETSI TS 103 876) sends IP multicast over a DVB-S2 or DVB-S2X satellite carrier, in GSE-Lite (GSE-HEM and plain GSE are read too), instead of
an MPEG transport stream. OnAir SDR receives it; it does not transmit it. Set the carrier in the tuning bar; the symbol rate is found from the spectrum
(Auto) or set by hand, the same as for DVB-S/S2.

## What OnAir SDR decodes

* the physical layer: everything DVB-S/S2/S2X mode does (symbol rate, MODCOD, S2X, input stream selection),
* GSE-Lite, GSE-HEM and GSE de-encapsulation, the IP and UDP headers,
* the announcement channel (FLUTE, 224.0.23.14 port 3937): the Network Information File (networks, orbital position, carriers), the Service Information
  File, DVB-I service lists and the multicast gateway configuration,
* the sessions the gateway configuration names (FLUTE): their files are received whole, checked against the MD5 of the FDT and kept; the Files view has a
  Save button for each complete file,
* a sessions table with the packets, files and bytes of every session.

## Not covered

* ROUTE sessions are listed (the gateway configuration is read) but not received,
* IPv6 multicast (FF0X::12D),
* ROHC-U compressed IP headers,
* FEC encoding ids other than 0 (no AL-FEC repair),
* content protection,
* playing the DASH services: the segments are saved, a player is not built in,
* gzip-encoded files are inflated but this was only tested on generated files,
* EXT_FTI is read as the transfer length, symbol length and maximum source block length only.

## Test signal

The synthetic source plays a test stream (announcement channel, gateway configuration and one media session) in DVB-S2 QPSK. Simulated signals only:
no real DVB-NIP signal has been tested.

## Tests

`dvbnip_flute`, `dvbnip_loop`, `dvbnip_impair` (offsets, off-centre, clock error, noise), `dvbnip_engine` (engine standard 906, active standard 905, family 904),
`dvbnip_mode` (wiring).
