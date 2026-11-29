# ANAN / OpenHPSDR Protocol 2 radios

Radios that speak the openHPSDR "Ethernet Protocol V2": ANAN-7000DLE, ANAN-8000DLE, ANAN G2 (Saturn), ANAN-100/200 with Protocol 2 firmware.
Add one under Network radios, type "ANAN / OpenHPSDR (Protocol 2)": Search finds it on your networks, or type its address (UDP port 1024).

## What works
- Discovery (broadcast or by address), with the board name, MAC and firmware shown. A radio streaming to another program is reported as in use.
- One receiver (DDC0) at the tuned frequency, 48, 96, 192, 384, 768 or 1536 ksps, 24-bit samples, up to 61.44 MHz.
- The gain control is the step attenuator of ADC0 (0 to -31 dB; 0 is full sensitivity).
- Lost network packets (sequence gaps) are counted and reported in plain words; ADC overload and a silent radio (3 s) are reported too, and the receiver reopens.

## Not done
- Transmit: nothing is sent to the radio's transmit side, PTT is only read.
- A second DDC, the preamp and alex filter selection, the 10 MHz reference.

## Untested on real hardware
Written from the public specification and checked only against a fake radio (tests/net/test_hpsdr2.cpp). The packet byte positions (general
packet ports and the phase-word bit, DDC specific, high priority) are from the specification and open programs and have not met a real radio.
If the radio does not answer or no samples arrive, please send the diagnostic codes 481917 to 481966 from the log.
