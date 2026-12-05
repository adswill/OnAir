# Auracast (Bluetooth LE Audio broadcast)

Auracast is the broadcast part of Bluetooth LE Audio: a transmitter announces a broadcast (a name, a language, program information) and sends its sound as
isochronous streams that any receiver can join. OnAir SDR receives it; it does not transmit it. It needs a wide capture of the 2.4 GHz band: 8 Msps or more
(16 Msps by default, centre 2440 MHz), so a radio like a HackRF or an Airspy listens to several of the 2 MHz Bluetooth channels at once.

## What is covered

* Every broadcast heard: name, broadcast ID, language, program information, public or encrypted, quality flags, codec settings, number of streams (BIS),
  presentation delay and signal strength. Announcements and the periodic train need no hop timing.
* The broadcast's stream group (BIG) is followed from its BIGInfo: the radio packets of each stream are predicted, received, checked and put back into
  audio frames. Listen plays them.
* The sound is LC3. OnAir does not bundle the codec: install liblc3 yourself (see CODECS.md); without it the screen says "audio not received" in plain words and the metadata still shows.
* Encrypted broadcasts show their metadata only. They play only with the Broadcast Code you type in (up to 16 characters); OnAir has no built-in keys and never tries to guess one.
* Listen has left, right and both, and a stream selector for broadcasts with several streams.

## Limits

* Only channels inside the capture can be heard; a stream that hops outside the window loses those subevents (the screen counts them).
* The 2M PHY needs about 18 dB signal to noise, the 1M PHY about 12 dB. The Coded PHY (long range) is not followed.
* Encrypted BIG control packets are skipped, so a channel map update inside an encrypted broadcast is not applied.
* The LC3 path was tested with a stand-in decoder; real liblc3 is untested.
* No real capture has been tested: simulated signals only.

## Tests

`auracast_proto`, `auracast_big`, `auracast_crypto`, `auracast_iso`, `auracast_lc3`, `auracast_ctrl`, `auracast_bis`, `auracast_loop` (core), `auracast_mode` (wiring),
`auracast_engine` (engine standard 904, active standard 903, family 902).
