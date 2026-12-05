# Thuraya (GMR-1)

Receive only. Thuraya satellite phone downlink (satellite to phone), 1525 - 1559 MHz, ETSI GMR-1 (TS 101 376): carriers on a 31.25 kHz grid
(f = 1525 MHz + 31.25 kHz x carrier number), pi/4-CQPSK at 23.4 ksymbol/s, 40 ms frames of 24 timeslots. One capture of a few MHz holds
every carrier of the spot beam you are in, and the receiver works on all of them at once.

## What it shows

- **Beams**: every broadcast carrier found, with its system information. That includes the network (MCC, MNC), location area, and the
  satellite position and beam centre that segment 3A sends. You also get the neighbour beams, the cell broadcast carrier, the radio link
  timeout and the power control tables. The frame number comes from segment 2A.
- **GPS broadcast channel** (GBCH, when the beam sends one): GPS time of week and the GPS satellites in view of the spot beam. For each
  satellite you get its number (PRN), Doppler and C/A code phase at the beam centre, and its orbit polynomials. From those the app works out
  where it is: latitude, longitude, height and speed. Thuraya sends this to help the phones' GPS receivers get a fix quickly.
- **GPS almanac**: when a paging block has slots it does not need for identities, the network fills them with words of the GPS almanac
  (segment 3I says so). They are collected into the full almanac: every GPS satellite's orbit, health and clock. With the GPS time from the
  GPS broadcast channel, the app shows where each satellite is now.
- **Carriers**: every active carrier in the capture with its role (broadcast, traffic, signalling), signal to noise, frequency error and the
  busy timeslots. Busy voice timeslots are counted as calls.
- **Events**:
  - paging, with the number of terminals paged (and almanac words carried) but never the identities
  - immediate assignments (channel type, carrier, timeslots, timing and frequency correction), rejects with their cause in words, the wait
    time, the position reporting they ask for and, for a redirect, the carrier and satellite to go to; position checks accepted
  - cell broadcast pages
  - call setup and release in the clear: SDCCH, FACCH3, FACCH6, FACCH9 and TACCH LAPSat frames, call control, mobility and radio resource
    messages, causes in words
- **Cell broadcast**: the texts, page by page (GSM 7-bit alphabet).
- **Alerts (BACH)**: the high-penetration alert bursts a beam sends to a handset that cannot hear normal paging (indoors, in a pocket).
  They are 6PSK, three to a frame in place of a paging block, each one of 16 sequences; 15 bursts make one alert. They are counted,
  in all and per minute; what they say is never read, because it is the address of one handset. A frame counts when its three bursts
  together match the sequences (in tests: 99 % found at -2 dB, none falsely in 6000 paging and noise frames).

- **Investigate** (a page of its own, with a Copy report button): what can be measured about the network itself.
  - Satellites: each beam's satellite number and the position the network broadcasts for it, and broadcast carriers of other satellites
    listed as "also here" (a second satellite answering in the same area shows up here).
  - Does each satellite move? The range of the position its beams broadcast (segment 3A sends the latitude in 0.1 degree steps) and its
    broadcast carrier's frequency every 30 s for up to 24 h, with an event once the latitude moves. An inclined satellite moves north
    and south once a day (Thuraya-2, also at 44 E, is inclined about 8 - 9 degrees); Thuraya-4 should stay at 0. The receiver's own
    drift is in the frequency too.
  - Activity: pages (and terminals paged), assignments, refusals and the busiest timeslot count, minute by minute for the last 24 h
    (counts only). After ten minutes an event calls a minute with three times the usual pages and assignments (and at least 20 more),
    or a minute with none when there usually are ten or more while the broadcast carrier is still received.
  - Broadcast changes: every form of each broadcast segment seen in a beam's first minute is known (some segments rotate); after that a
    new form seen twice is listed with its bits before and after, and an event says so. A segment that keeps changing is listed five
    times, then marked as such. Access barring, position policy, neighbours or power control changing during a recording show here.
  - Position policy. Every Thuraya phone puts its GPS position in its first access message, before any ciphering (GMR-1 04.008 clause
    4.3.1.3). The network decides from it whether to serve the phone. Shown:
    - what each beam asks for: position reporting required, optional, off, or "GPS forbidden", and how often phones must report
      (minutes and kilometres);
    - how many accesses were refused and for which reason ("invalid position for the selected spot beam", "... for the service
      provider", "position too old", "redirect to a new satellite"...);
    - position checks accepted, and redirects to another satellite's carrier.

    The country / region name the network sends a phone (worked out from that phone's position) is counted, never shown. The GPS
    discriminator (a short value worked out from a phone's position) is never shown.
  - Signals that are not GMR-1 carriers: anything in the capture that is not one 31.25 kHz carrier on the grid, with its frequency, width
    and what it fits: a GMR-1 3G packet carrier (62.5, 125, 156.25 or 312.5 kHz at 2, 4, 5 or 10 x 23.4 ksymbol/s, TS 101 376-5-5;
    the width at half power is the symbol rate, and an even-width carrier sits 15.625 kHz above the grid), an NB-IoT / NB-NTN
    carrier, a narrow tone (also one right next to a carrier), or unknown. Two GMR-1 carriers side by side are told apart by the notch
    between them. No GMR-1 carrier is tried inside a wide signal. Found down to about 2 dB over the floor.
  - 3GPP NB-IoT / NB-NTN carriers (Skylo's direct-to-device service runs on Thuraya-4 from 2026): a signal of their width (about 180
    kHz) is searched once for its narrowband sync signal (NPSS, 36.211 clause 10.2.7.1, every 10 ms) on 0.2 s of it at 1.92 Msps;
    one that has it is named so, with an event, and its physical cell ID (0 - 503, a network setting) is read from the secondary sync
    signal (NSSS, clause 10.2.7.2) in the same 0.2 s; a clear winner only. Both found down to about 1 dB over the floor (2 Msps or more). Such a carrier next to the
    GMR-1 ones no longer pulls the receiver's channel grid off (the grid is scored on the centre against the higher channel edge).
    Its master block (MIB-NB, on the NPBCH in subframe 0: 36.211 clause 10.2.4, 36.212 clause 6.4.1) is then read from 0.7 s (one
    640 ms block): frame number, how it is deployed (standalone, LTE guard band or inside an LTE carrier), access barring on or off,
    system information version, SIB1 repetitions, antenna ports (1 or 2, from the CRC mask), and whether spare bits are set (a newer
    release's field). Channel from the reference signal of port 2000 (one port assumed); read down to about 1.5 dB over the floor.
    With the master block read (one antenna port), SIB1-NB is read from the same 0.8 s (subframe 4, 36.213 clause 16.4.1.3; CRC24A):
    the network (MCC-MNC), the band (255 = satellite L-band), tracking area, cell identity, whether the cell is barred, the lowest
    level a phone may use it at, and the phone power cap if sent. Network fields only; nothing about any phone.
    Several NB-NTN carriers side by side merge into one wider signal (N x 180 kHz, or 180 kHz plus (N - 1) x 200 kHz): it is labelled
    so, and each carrier is probed and read in turn; the results are listed by frequency. The reader was checked against the NB-IoT
    mode's own test cell (written separately): every deployment mode, SIB1 repetition count and one or two antenna ports. Two
    ports (transmit diversity, SFBC) are combined with each port's own channel from its NRS, for the master block and SIB1.
  - 5G NR (NR-NTN, band n255 lies in this L-band): a signal 3 MHz or wider that fits nothing else is captured once for 0.1 s and
    searched for SS blocks at every point of the global sync raster inside it (N x 1.2 MHz + 50 / 150 / 250 kHz, 38.104 5.4.3.1),
    15 and 30 kHz subcarriers, with the NR mode's own search: PCI, where the SS block is, and its MIB (frame number, barred, whether
    a SIB1 is announced). Needs a sample rate that holds the signal (10 Msps for a 5 MHz carrier).
    A wide signal that touches a stronger carrier is still found: a stretch of spectrum wider than 150 kHz and much wider than its peak
    is also measured at half its own median level, not only at half its peak.
    Channels on a wide signal's roll-off (up to a tenth of its width outside it) that show no block and no traffic burst in 20 s are
    dropped and not tried again for 5 minutes; a real carrier there shows bursts and stays.
  - Any other unknown carrier (1.5 kHz to 3 MHz wide, seen in three scans): measured once from the signal alone, nothing of its
    content read. The symbol rate is the spectral line of |x|^2; the modulation order is the lowest power of x with a line (x^2 BPSK,
    x^4 QPSK or square QAM, x^8 8PSK); twin lines a symbol rate apart in x^4 mark pi/4-QPSK, twin lines in x^2 MSK / GMSK, or
    pi/2-BPSK when |x|^2 also has a line (MSK is constant in amplitude). A line with neighbours of its own strength is a comb (TDMA
    bursts, or known symbols repeated in each frame): its spacing is shown as the frame ("a pattern repeats every 40.0 ms") and the
    modulation is then not read (the test signal's own GMR-1 broadcast carrier showed such a comb in x^2 and read as BPSK before). Tested
    down to 0 dB in the carrier's band; noise alone shows no line. The GMR-1 rate (23.4 ksymbol/s) and the Inmarsat-C form (BPSK,
    1200 symbol/s) are named.
    With no line in x^2, x^4 or x^8, x^12 is tried: the 12 outer points of 16APSK and 32APSK (GMR-1 3G 45.004 table 5.1c) all go to
    one phase there, so a line means APSK (needs about 10 dB). Bursts make that line a comb, which here still means APSK.
  - Carriers on the channel grid with nothing decoded (no block, under 20 traffic bursts) are measured the same way over 24 stretches
    of about 90 ms each (their spectra averaged, empty timeslots zeroed). GMR-1 3G and GmPRS packet bursts share the grid and can be
    16APSK or 32APSK, which circuit bursts never are: a carrier at 23.4 ksymbol/s with no pi/4-QPSK line (nor the unique words' comb)
    is listed under "not known to the decoder" as likely packet bursts. Quiet circuit carriers (pi/4-QPSK, or the comb) are not
    listed. In the receiver's own channel samples the x^12 line stayed buried even at 30 dB, so on air the hint comes from the missing
    pi/4-QPSK line; it is found from about 8 dB.
  - GMR-1 3G broadcast carriers: a carrier on the grid with nothing decoded is searched for the GMR-1 3G frequency correction burst
    (FCCH3: the same chirp, twelve timeslots long; TS 101 376-5-4 V3.2.1 clause 8.2.1) every 10 s. One that has it is listed under "not
    known to the decoder" (found down to about 0.5 dB over the floor).
  - GPS check: each GPS satellite's position from the GPS broadcast channel's orbit, against the position from the almanac sent in the
    paging slots. A fresh almanac agrees to a few km; a large difference is flagged.
  - Not known to the decoder: broadcast segments and control channel message types the decoder does not know, counted. Broadcast ones keep
    their raw bits (the same for every terminal); control channel ones keep only their type (they could hold identities).

Never shown: voice, short messages (only the fact that one was sent), IMSI / TMSI / IMEI, handset positions or anything worked out from
them, and ciphered blocks (counted only). Nothing tries to break the A5-GMR ciphers.

## Weak signals

- FCCH (the frequency correction chirp) is found by correlation with the up and down chirps, folded over three repeats, with a CFAR
  threshold. A carrier is added once it stands 6 times the spread of the empty channels over the noise floor (about 0.15 dB after a few
  seconds), unless it is only the leakage of a much stronger neighbour. A weak carrier that shows nothing for 20 s is set aside for a minute.
- The receiver's frequency error comes from where the spectrum's power sits on the 31.25 kHz grid, each channel weighted by how far it
  stands over the floor (in a 10 Msps capture nearly all of the 320 channels are empty, and their noise would otherwise hide the few
  carriers). A new estimate has to win clearly in two scans running, so weak carriers are not retuned (and emptied) again and again.
- A carrier is first locked provisionally. It becomes a broadcast carrier after three more chirps at the predicted place or one block with
  a good CRC.
- BCCH blocks that fail are summed with earlier ones that repeat the same segment (every 8 or 16 blocks). Failed paging blocks are summed
  the same way. A sum is accepted only when the CRC passes, the message parses, and the re-encoded bits agree with every burst that went
  into it.
- Traffic carriers take their timing, frame number and frequency error from their beam's broadcast carrier. They need no FCCH of their own.
- A timeslot with a steady stream of clear bursts is tracked: its weaker bursts are taken too, on a lower unique word threshold. Bursts on a
  slot that is not tracked count as nothing, so noise does not make up calls.
- A call's first FACCH blocks come before its timeslot is tracked: they are kept by frame number and decoded when four are in, and only a
  block that passes its CRC and parses into a known message is shown.
- CRC-aided list decoding: when the best Viterbi path fails its CRC, the next 15 are tried (about 0.6 dB). Only where a burst is clearly
  there (BCCH frames, DC6 bursts with a clear unique word, busy traffic slots), because every extra path is another chance for a false pass.
- The GPS broadcast channel repeats the same satellite data every 64 frames (only the time changes), so failed blocks are summed with
  earlier ones the same way.
- Timing: a second-order loop on the FCCH, BCCH and good paging blocks follows the radio's sample clock error (tested to 100 ppm at 6 dB, to 50 ppm at
  -1 dB; good GPS broadcast blocks feed it too).

The signal figure shown is the broadcast carrier's Es/N0: every burst's error against the nearest symbols, averaged, with the bias of that
measure at low SNR taken out (within about 1 dB of the truth from -3 to 20 dB).

On the test signal (Es/N0 per carrier, 2 to 10 Msps):

| What | Works down to |
|---|---|
| Finding and locking the broadcast carrier | about -3 dB |
| System information (combined repeats) | about -2 dB |
| Clear call setup and release | about 0 to 2 dB |
| Assignments | about 0 dB |
| Paging | about 2 dB (every page is different, so nothing to combine) |
| GPS satellites in view, Dopplers, orbits (repeats combined) | about -2 dB (a few blocks a minute at -3 dB) |
| GPS time | about 0 dB (the time changes, so nothing to combine) |

## In the app

Pick Thuraya in the mode list (Satellites). Tune the middle of the beam's carriers (1540 MHz on the test signal). Use 0.25 Msps or more: 2 - 10
Msps takes in more of the beam. Decoder: the most carriers followed at once (more carriers cost more CPU), and Clear results. Results (events,
cell broadcast texts, counters) are saved with the other results files.

## Recording

An antenna for 1525 - 1559 MHz pointed at the satellite (Thuraya-4 is at 44.3 E; a GPS antenna filters this band out). Thuraya is
reported to be left-hand circular (osmocom); Inmarsat and Iridium are right-hand, so an Inmarsat patch may lose a lot, while a vertical
whip loses only 3 dB against either. Where the carriers are depends on your spot beam: anywhere in 1525 - 1559 MHz (beams seen in Europe
sit at 1533 and 1553 - 1557 MHz). Look first: a waterfall over the band shows them, about 30 kHz wide, in groups, with the broadcast
carrier always on. Then record around them, for example with a HackRF (here 1540 MHz; put your beam's frequency instead):

```bash
hackrf_transfer -r thuraya.cs8 -f 1540015625 -s 10000000 -a 1 -l 32 -g 20 -n 600000000
```

This takes 60 s at 10 Msps, centred half a channel above 1540 MHz so that the radio's DC spike falls between two carriers. Then open the
file in OnAir SDR with the file source and set the dial frequency to 1540.015625 MHz.

A frequency error over about 15 kHz (10 ppm at 1.5 GHz, common on a HackRF without a TCXO) cannot be told apart from a whole channel
step by the spectrum alone: the carriers are still found and decoded, but at first their numbers are one or more off. The first channel
assignments fix this: an assignment names a carrier and a timeslot, and the carrier near that number with that timeslot busy shows how far
off the numbers are (the timeslot must carry the kind of channel assigned: voice or data; anywhere in the capture, so a dial frequency
entered wrongly is caught too). After three that agree, every carrier number and the frequency error are corrected (an event says so, with the error to
set as the radio's LO correction). With no calls in the beam the numbers stay as measured.

Some radios and file formats swap I and Q, which mirrors the spectrum. Then the broadcast carrier is still found, but no block passes. Until
something decodes, each failed broadcast burst is also tried mirrored: one that passes its CRC and parses turns the input round (within a
second or two on a clear signal; an event says so). On a weak signal, about 20 s of clear bursts with nothing passing does the same, and if
the mirror image does not decode either, it goes back to the spectrum as received.

## Test signal

The synthetic source plays one made-up spot beam:
- a broadcast carrier: FCCH, eight system information segments, paging, assignments, a reject, a two-page cell broadcast and a GPS
  broadcast channel (eight made-up GPS satellites), and a small made-up GPS almanac in paging slots
- two voice carriers: calls with setup and release in the clear, then ciphered
- a signalling carrier: SDCCH and data bursts
- with "alert bursts" ticked: one BACH alert (15 bursts with random sequences) every 5.12 s on the broadcast carrier
- with "a packet carrier" ticked: two 6-slot 16APSK packet bursts per frame (GMR-1 3G PNB(1,6), random data) at 1539.5625 MHz

Scenarios: the whole beam, broadcast carrier only, noise only. Simulated signals only: no real Thuraya recording has been tested yet. The
specification leaves open where layer 1 puts the GPS broadcast channel's last half octet. The decoder learns it from the signal: satellites 5
and 11 have their Doppler last in one message and again in the middle of another, and the reading that agrees is kept (it only touches the
last few bits of each message).

## Sources

ETSI TS 101 376 (GMR-1) parts 4-x and 5-x: frame structure, bursts, channel coding, layer 3. The osmo-gmr project (Sylvain Munaut, AGPL)
was read for orientation only; no code was copied. Code: core/src/thuraya. Tests: `thuraya_coding`, `thuraya_engine`, `thuraya_mode`.
