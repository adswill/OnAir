# IQ stream (network radio, receive only)

Another program has the receiver and sends its IQ samples over the network; OnAir SDR takes them as a radio. That program can run on the
same computer (address `127.0.0.1`) or on another one. Two network radio types do it:

| Type | Who connects | Address | Port |
|---|---|---|---|
| **IQ stream** | OnAir connects to the sender (TCP) | the computer that sends | the port the sender serves the stream on |
| **IQ stream (UDP)** | the sender sends to OnAir (UDP datagrams) | `127.0.0.1` by default (this computer only); `0.0.0.0` for every network interface, one address of this computer, or a multicast group | the port the sender sends to |

**Network radios > Type IQ stream** (or **IQ stream (UDP)**), the address and the port, **Connect**. The default port 12000 is only a
placeholder: use the sender's. The entry is then in the Radio list and is remembered.

The sender has the receiver, so OnAir cannot tune it or set its gain. What OnAir does:

- **Frequency.** With a header (below) the stream says where it is. OnAir puts its frequency box there when the stream starts and
  whenever the sender retunes; a frequency typed in OnAir comes back to the stream's, with a line in the log. Without a header the
  frequency is the one set in OnAir: set there what the sender is tuned to.
- **Sample rate.** The stream's own. When the sender changes it the stream is opened again and the receivers start again at the new
  rate. A stream slower than the mode asks for is interpolated to a whole multiple of its rate (a 25 kHz stream of one channel for a
  mode that wants 250 kHz), up to 512 times.
- **Gain.** Digital only: the samples times a factor, 0 to 140 dB, 0 dB = as they arrive. Auto gain, Optimise once and Safe start
  are off for this radio (there is no receiver gain to move). A stream selected after another radio starts at 0 dB.
- **Status line.** `IQ stream: 100.803237 MHz, 0.2 Msps, 8-bit, 3.3 Mbit/s`, and the samples of the stream that were lost.

## With a header (automatic)

Every packet is a 36-byte header and interleaved I and Q, all little endian. Over TCP the packets follow one another in the
connection; over UDP every datagram is one whole packet.

| Offset | Type | Meaning |
|---|---|---|
| 0 | uint32 | size of the packet in bytes, header included |
| 4 | uint32 | sequence number, one more per packet |
| 8 | uint32 | sample rate, Hz |
| 12 | uint32 | bandwidth of the signal, Hz |
| 16 | uint32 | centre frequency, Hz, the low 32 bits |
| 20 | uint64 | time of the first sample, ns since 1970 |
| 28 | uint32 | centre frequency, bits 32 to 47 in the upper 16 bits |
| 32 | uint32 | sample format; the low byte is the bits per I and per Q: 32 (float), 16 (half float) or 8 |
| 36 | float32 | 8-bit only: a scale; the samples are the signed bytes divided by it |

A packet holds at most 20 000 IQ pairs. A missing sequence number is counted as lost samples. The rate, the frequency and the
sample type are read from every packet, so a sender that retunes or changes its sample type is followed without a new connection.

Over UDP one sender is listened to at a time (another is taken when the first was silent for two seconds), a datagram that is not
such a packet is left out, and so is a packet that comes late or twice.

## Without a header

Many programs send nothing but interleaved I and Q. Choose what they are under **Samples** in the Network radios window:

| Samples | I and Q are |
|---|---|
| `cu8` | unsigned bytes, 127.5 = zero (as rtl_tcp sends them) |
| `cs8` | signed bytes |
| `cs16`, `cs16be` | 16-bit integers, little or big endian |
| `cf32`, `cf32be` | 32-bit floats, little or big endian |

with the **Sample rate** and **Skip bytes**: bytes left out in front of every datagram (UDP) or of the connection (TCP), for a
sender that puts something of its own there. Over UDP every datagram must hold whole pairs; over TCP the bytes are one stream.

Nothing in such a stream says what it is, so a wrong sample type or rate cannot be noticed (the spectrum looks wrong), and lost
samples cannot be counted. The status line says `IQ stream without a header: taken as 2 Msps, 16-bit; 64.0 Mbit/s arrive`.

In the settings the choice is kept with the radio: `iqstreamudp,0.0.0.0,12001,cs16,rate=2000000,skip=12`.

## How much network it needs

Bytes per second = sample rate x 2 x bytes per value, plus the headers:

| Stream | 8-bit | 16-bit | 32-bit |
|---|---|---|---|
| 200 kHz | 3.2 Mbit/s | 6.4 Mbit/s | 12.8 Mbit/s |
| 2 MHz | 32 Mbit/s | 64 Mbit/s | 128 Mbit/s |
| 15 MHz | 240 Mbit/s | 480 Mbit/s | 960 Mbit/s |

On the same computer (`127.0.0.1`) this is no limit. Through a VPN or Wi-Fi prefer TCP for wide streams: a UDP datagram larger than
the network's packet size is carried in pieces, and one lost piece loses the whole datagram.

## Measured

On a real sender (a monitoring receiver's software that sends the stream with the header, 8-bit samples):

- TCP and UDP through a VPN (57 ms away), FM broadcast at 100 and 200 kHz: stereo and RDS decoded; a change of the sender's
  frequency and of its span (200 kHz to 100 kHz) is followed. UDP: datagrams of 4040 bytes (2000 pairs), 50 a second at 100 kHz,
  1 packet lost in 20 s.
- TCP on the same computer: DAB decoded from streams of 5 and 10 Msps and of a 16 MHz span; Iridium bursts decoded from 15 Msps
  (235 Mbit/s), with samples lost while it was watched through a remote desktop (next point).
- Working on that computer through a remote desktop made the sender lose samples whenever the remote desktop showed OnAir's
  moving spectrum (the remote desktop encodes every frame); with the remote desktop window minimised the losses were gone. It is
  not the stream.

Against a fake sender only (`tests/source/test_iqstream.cpp`, test `native_iqstream`): the 16-bit half float and 32-bit float
samples of the stream with a header, frequencies above 4.29 GHz, a sequence gap, a sender that closes, restarts its count or sends
something else, a second UDP sender, and every sample type of the stream without a header.

## Not verified

- A stream without a header from a real program.
- A multicast group, IPv6 (UDP is IPv4 only).
- Wide streams over UDP through a real network (only 100 kHz was run there).

## When it does not start

| Message | Meaning |
|---|---|
| `connected, but sent no samples within 5 s` | the sender is there and silent (a sender held by its squelch sends nothing) |
| `connected, but what it sends is not an IQ stream with a header` | another format: choose its sample type under **Samples** |
| `got nothing within 5 s` (UDP) | nothing arrives on that port: is the sender's destination this computer's address **as the sender reaches it** (through a VPN that is the VPN address), and does a firewall let the port in? |
| `got datagrams within 5 s, but none is a packet of an IQ stream with a header` (UDP) | something arrives, in another format |
| `cannot listen on UDP port ...` | another program has the port, or the address is not one of this computer |
| `the stream has ... Msps and this mode asks for ... Msps: too far apart` | more than 512 times: send a faster stream |
