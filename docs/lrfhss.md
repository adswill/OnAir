# LR-FHSS (long-range frequency-hopping LoRa)

LR-FHSS is the uplink LoRa devices use for long range: a packet is sent as many short pieces on narrow carriers (488 Hz symbols) that hop over a
137, 336 or 1523 kHz channel. LoRaWAN devices and satellite IoT services use it. OnAir SDR receives it; it does not transmit it. Set the channel
frequency in the tuning bar (868.3 MHz is only a start; the mode takes 400 - 1000 MHz). Sample rate: 500 ksps at least, 2 Msps by default; the
1523 kHz channel width needs 2 Msps or more.

## Bands and data rates

* EU868: DR8 - DR11 (137 kHz and 336 kHz channels),
* US915: DR5 and DR6 (1523 kHz channel).

The channel width selector in the mode screen has Auto (tries 137, 336 and 1523 kHz), 137, 336 and 1523 kHz. Tested widths: all three, in the
loopback and impairment tests. The code rate (1/3, 2/3, 1/2, 5/6) is read from each packet header.

## What OnAir SDR decodes

* the sync word and header of every packet (header copies, code rate, hop sequence number, packet length),
* the hop pattern (where each payload fragment is), then the payload fragments combined with a soft-decision decoder, accepted on a good CRC-16,
* the LoRaWAN frame inside: message type, DevAddr, frame counter and port. The payload stays encrypted.

The framing (convolutional codes, header interleaver, CRC polynomials, whitening, hop sequences) matches Semtech's published transmit driver; the
credit is in THIRD_PARTY.md. Keys: OnAir shows the clear headers only here; there is no key import for this mode yet.

## Test signal

The synthetic source sends LoRaWAN uplinks as LR-FHSS with noise (four different frames in turn), so the mode can be tried without a radio.
Simulated signals only: no real LR-FHSS recording has been tested.

## Tests

`lrfhss_loop` (generator and receiver), `lrfhss_impair` (frequency offset, clock error, off-centre, noise sweep, overlapping transmitters),
`lrfhss_mode` (wiring), `lrfhss_engine` (engine standard 905, active standard 904, family 903).
