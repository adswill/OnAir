# WirelessHART (IEC 62591) monitor

WirelessHART is the industrial process-control mesh on the 2.4 GHz band. It uses the IEEE 802.15.4 O-QPSK physical layer on channels 11 - 25
and hops from channel to channel every 10 ms slot. OnAir SDR receives it; it does not transmit it. Set the radio near 2440 MHz: the 20 Msps window
is split into the 2 MHz 802.15.4 channels it holds, so the hopping does not matter, and each frame is read as WirelessHART link and network headers.

## What is shown

* Networks by network ID: devices, frames, advertisements, join control, advertised channel count, channels heard on.
* Devices by nickname or EUI-64, with a last-heard table (gateway / manager nicknames 0xF980 and 0xF981 are named).
* Packet types (ACK, Advertise, Keep-Alive, Disconnect, Data) per channel, and the decoded frames, newest first.
* Payloads are encrypted: headers only. Nothing is decrypted and no key is used.

## Checked against public sources

The address specifier bits (short / short 0x88, EUI-64 destination 0x8C, EUI-64 source 0xC8, both 0xCC; this follows the 802.15.4 frame control
field), the DLPDU specifier (priority bits 5-4, network key bit 3, packet type bits 2-0, types 0 ACK, 1 Advertise, 2 Keep-Alive, 3 Disconnect,
7 Data) and the advertise field order (ASN 5 bytes, join control, channel map size in bits, the map) were compared with a public dissector posted
to the Wireshark developer list. One difference was found and fixed: the advertise carries a size byte before the channel map.
That dissector marks the address bits the other way round for the two EUI-64 flags; the 802.15.4 frame control layout is used here.

## Not verified (no public document read in full, no real capture)

* The network header control bits 7-4 (destination EUI-64, source EUI-64, proxy route, source route), the TTL / ASN snippet / graph ID order.
* Anything after the channel map in an advertisement (graph ID, superframe list): not read.
* No real WirelessHART capture was available: everything is tested on simulated signals only.

## Not covered

* ISA100.11a: also 802.15.4, but its header layout is not in the open literature this mode was built from, so its frames are counted as
  "other 802.15.4" and not decoded.
* Payloads under session keys, join, security and the HART commands inside.
