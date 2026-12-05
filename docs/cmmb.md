# CMMB (China mobile TV broadcast)

CMMB (China Mobile Multimedia Broadcasting, GY/T 220.1-2006) is the Chinese mobile TV standard. OnAir SDR receives the broadcast channel; it does not
transmit it. The mode is in the list as "CMMB". Set the frequency in the tuning bar; the service uses the same channel plan as DTMB.

## What OnAir SDR decodes

* the 8 MHz channel (STiMi): the beacon, OFDM symbol timing, carrier offset and the channel estimate from the pilots,
* the transmission indication information, so the modulation (BPSK, QPSK, 16-QAM), LDPC rate (1/2, 3/4) and Reed-Solomon code are read from the signal,
* LDPC and Reed-Solomon error correction and the byte de-interleaver,
* the multiplex frames, which come out as an MPEG transport stream,
* in the window: lock state, slot number, C/N, MER, net bit rate and packet counts.

The 2 MHz channel is not received.

## Test signals

The generator makes a CMMB channel (any of the modulation, rate and Reed-Solomon settings, with echoes, carrier and clock offsets and noise) and the
receiver tests decode it packet for packet. No over-the-air recording has been tried.

## Credit

Based on a patch by xxj737 in issue #625; see THIRD_PARTY.md.
