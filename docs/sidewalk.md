# Amazon Sidewalk (sub-GHz FSK link)

Amazon Sidewalk is the low-power network that Echo, Ring and Tile devices share. OnAir SDR receives its sub-GHz FSK link; it does not transmit it.
Set the frequency in the tuning bar (the 902.2 - 927.8 MHz band, default 915 MHz, 2 Msps): OnAir listens to every 200 kHz channel inside the capture at once.

## What OnAir SDR decodes

* the physical layer: 50 kbit/s GFSK (25 kHz deviation) on the 200 kHz channel grid from 902.2 MHz, an 802.15.4g-style frame (preamble, sync word, length field, whitening, 16-bit check),
* beacons: gateway ID, network (PAN) ID, hop seed and hop number,
* message frame headers: frame kind, source and destination (cloud or global device ID), sequence number, payload length,
* per packet: channel number (0 - 128), frequency, level and carrier offset.

The payloads are encrypted. OnAir shows headers only and never decrypts them.

## Assumptions made from the published specification

The specification text does not give every detail, so the receiver tries the usual variants and reports which one matched:

* sync word and length field are read most significant bit first,
* the whitening register is tried with the start values 0x1FF and 0x00F,
* the 16-bit frame check is tried in four CCITT conventions,
* the bit layout of the first Link Layer byte follows the specification figures as read from its text.

## Not covered

* the forward-error-correction mode and its interleaving,
* the SubG-CSS (LoRa-like) link and the Bluetooth LE link,
* which grid channels the hopping table uses (the text does not name them), so the hop sequence is shown but not checked against the channel heard,
* decrypting payloads.

## Test signal

The synthetic source plays a beacon and a data frame per second on hopping channels, with noise and a carrier offset. Simulated signals only: no real Sidewalk
signal has been tested.

## Tests

`sidewalk_loop` (modem, frames and headers), `sidewalk_engine` (wide capture: all channels, offsets, noise, grid numbers), `sidewalk_mode` (wiring), `setup_logic`.
