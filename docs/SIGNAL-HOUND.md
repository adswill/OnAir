# Signal Hound BB60, SP145, SM200 and VSG60A

**Experimental. Receive: tried on a real BB60D and a real SP145 (see "Measured" below). The SM200 / SM435 have their own API
library of the same shape: they are listed, but nobody has tried them with OnAir SDR, and their part of the driver was written from the
manuals of Signal Hound's SDK. Transmit: the VSG60A / VSG200 vector signal generators, tried on a real VSG60A; the VSG200 is untested.
Reports are welcome (the checklist at the end).**

OnAir drives Signal Hound's USB real-time spectrum analysers and vector signal generators through Signal Hound's device APIs, the C
libraries that come with Spike and with Signal Hound's SDK. OnAir does not ship them; they are loaded at run time when they are there.

| Devices | Library | Rates | Frequency range | Tried |
|---|---|---|---|---|
| BB60A, BB60C, BB60D | `bb_api` (with `ftd2xx`) | 40 Msps divided by 1, 2, 4 ... 8192 | 9 kHz to 6 GHz (BB60D: 6.4 GHz) | BB60D |
| SP145 | `sp_api` | 61.44 Msps divided by 1, 2, 4 ... 8192 | 9 kHz to 15 GHz | SP145 (A) |
| SM200A, SM200B, SM435B (USB) | `sm_api` | 50 Msps (or 61.44 Msps) divided by 1, 2, 4 ... 4096 | 100 kHz to 20.6 GHz (SM435B: 44.2 GHz) | no |
| VSG60A, VSG200 (transmit only) | `vsg_api` | any rate from 12.5 kHz to 54 Msps | 30 MHz to 6 GHz (VSG200: 100 kHz to 20 GHz) | VSG60A |

The SM200C and SM435C (10 GbE) are not supported.

## Install

Windows:

1. Install Signal Hound's **Spike** ([signalhound.com/spike](https://signalhound.com/spike/)). It brings the USB driver and the
   libraries of the analysers (`bb_api.dll` with `ftd2xx.dll`, `sp_api.dll`, `sm_api.dll`), which OnAir finds in Spike's folder
   (`C:\Program Files\Signal Hound\Spike`).
2. For a VSG60A: Spike does not have `vsg_api.dll`. Take it from Signal Hound's **SDK**
   ([signalhound.com, Software Development Kit](https://signalhound.com/software/signal-hound-software-development-kit-sdk/)), folder
   `device_apis/vsg60_vsg200_series/lib/win_x64`, and put it next to `OnAir.exe`.
3. Close **Spike** and any other program that uses the device: a device can be open in one program at a time.
4. Start OnAir and press the refresh button next to the radio list. An analyser appears as `Signal Hound BB60D <serial>
   (experimental)`, a generator as `Signal Hound VSG60A <serial> (generator, experimental)`.

Linux, or without Spike: take the library of your device from the SDK's `device_apis` folder:

- Linux: `libbb_api.so` (with `libftd2xx.so`), `libsp_api.so`, `libsm_api.so` or `libvsg_api.so` from the `lib/linux_x64` folder of
  your system, copied to `/usr/local/lib` under these names (the SDK's files carry a version number, `libbb_api.so.5.0.9`), and the
  udev rule `sh_usb.rules`.
- Windows: `bb_api.dll` with `ftd2xx.dll`, `sp_api.dll`, `sm_api.dll` or `vsg_api.dll` next to `OnAir.exe`. They need Microsoft's
  Visual C++ 2015-2022 runtime (x64).
- Anywhere else: set `ONAIR_SIGNALHOUND_DIR` to the folder that holds the library before starting OnAir. It is looked at first.

Each library is looked for by itself: with only `bb_api` there, a BB60 is listed and the other families are not. The log (the
terminal, or `onair.log` on Windows) says which libraries were loaded, their versions and how many devices each one lists. Without
any library, when a Signal Hound device is plugged in (USB vendor 2817) the radio list and Help > Hardware show a hint, and the
Fix it panel has a button that opens the download page.

## The analysers: what the driver does

- **Rates.** The APIs' IQ streaming runs at the family's full rate divided by a power of two (the table above). OnAir takes the
  slowest one at or above the rate that was asked for and works with that rate, with the widest bandwidth the manual gives for it
  (BB60: 27 MHz at 40 Msps, 17.8 MHz at 20 Msps, 8 MHz at 10 Msps ...; SP145: 40 MHz at 61.44 Msps; SM200: 41.5 MHz at 50 Msps)
  and the API's software filter on. So the widest view of a BB60 is 27 MHz.
- **Retunes.** In these APIs a setting only counts at the next configure, which ends the stream that runs. So OnAir ends the
  stream, sets the values and starts it again at every new frequency or rate: a gap of about 60 ms on a BB60D and an SP145.
- **Gain** is the reference level: 0 dB = +20 dBm, each dB more is 1 dB lower. The attenuator and the amplifier are left to the
  API, which chooses them from the reference level. The samples arrive calibrated in mW (I*I + Q*Q is the power); OnAir scales
  them so that the reference level is 1.0.
  - The devices change their attenuator in steps of about 10 dB, and every new level ends the stream. So the device is set in
    **steps of 5 dB** (the next one at or above the level asked for), and the rest of the gain is the scale of the samples, which
    is exact. While the stream runs the device stays on its step as long as the level asked for is less than 8 dB below it: a
    small gain change is free, with no gap and no change of the noise floor.
  - The slider ends where more gain adds no sensitivity: 60 dB (-40 dBm) for a BB60 and an SM200, 50 dB (-30 dBm) for an SP145
    (measured: a BB60D's noise stops falling at -30 to -40 dBm, an SP145's at -20 dBm). A newly selected device starts at 60 %
    of it (-16 dBm, -10 dBm).
  - With a busy band on the antenna the input is overdriven before the samples show it (the converter sees more than the stream's
    bandwidth). The API says so ("ADC overflow"): OnAir then shows it as clipping, and the log has a line. Lower the gain.
- **No automatic gain.** OnAir's Auto gain, Optimise once and Safe start are off for these devices, and the gain slider is the
  user's. The automatic gain judges a radio by how far its noise floor is above the noise of an ADC of so many bits; calibrated
  float samples whose full scale is the reference level always read as "far above", at every gain, and the loop walked the gain
  down to 0 dB (the least sensitive setting) on both devices that were tried. For the same reason the "ADC level low" advice is
  not shown: a signal far below the reference level is the normal case here.
- **Radio settings:**
  - Frequency correction (ppm).
  - Frequency reference: internal, or an external 10 MHz on the device's reference input (BB60C and BB60D: port 1; a BB60A has
    none). Accepted by a BB60D and an SP145; not tried with a 10 MHz source.
  - Follow the GPS (SP145, SM200 / SM435): the device corrects its reference from its GPS receiver once that has a lock. Accepted
    by an SP145; its effect was not tried (no GPS antenna).
  - Preselector (SM200 / SM435; an SP145B when its library has the call: the `sp_api` 1.0.9 of Spike 4.0.18 has not, so the
    setting is not listed with it). Not tried.
  - LTE sample rates (SM200 / SM435): 61.44 Msps divided by 1, 2, 4 ... instead of 50 Msps. Not tried.
  - Reset when opened: a full reset of the device, as unplugging it, before the first start. A BB60D is back after 7.7 s, an
    SP145 after 11.3 s.
- **The device stays open** from its first start until OnAir is closed (opening a BB60D takes 1.5 s, an SP145 0.6 s; the manual
  says about 20 s for an SM200). A stop only ends the stream; Spike can use the analyser again once OnAir is closed.
- **Several devices** are listed and can be used; the calls of one library take turns, so two devices of the same family at high
  rates share one thread's time. A BB60D and an SP145 were used one after the other, not at the same time.
- An unplugged device is closed, and looked for and opened again every second until it is back, as for OnAir's other radios.
- The log says once per start when samples were lost and when the input was overdriven.

## The generators: what the driver does

A VSG60A or VSG200 is in the radio list as a radio that only transmits: choose it as the radio to transmit with. As a receiver it
says what it is.

- **Level.** The transmit gain is the output level in dBm of a full-scale signal, -120 to +10 dBm.
- **Rate.** Any sample rate from 12.5 kHz to 54 Msps, so the mode's own rate is taken.
- **While it sends** the frequency and the level can be changed (the generator queues them with the samples); another sample rate
  cannot.
- The generator's queue holds about a fifth of a second; OnAir's writes wait for room in it, which paces the transmission.
  The driver sends 0.15 s of silence ahead of a transmission to fill it.
- At the end what is queued is sent, then the RF output is switched off. The generator stays open until OnAir is closed.
- Opening a VSG60A takes 5 s (16 s the first time after it was plugged in): the start of a transmission waits that long once.
- Radio settings: frequency correction (ppm), and the frequency reference (internal, or an external 10 MHz).

## Measured

### On a BB60D

BB60D (serial 2327...) with the BB API 5.0.9 of Spike 4.0.18 (USB driver 1.3.0.4) on Windows 11 and a USB 3 port.

- `bbGetSerialNumberList2` 5 ms; `bbOpenDeviceBySerialNumber` 1.5 s; `bbCloseDevice` 20 ms. The list no longer has a device this
  program has open (OnAir keeps it in its own list), and still has one that another program has open (opening it then fails, -14).
- A configure (`bbInitiate` with what was set) takes 8 to 50 ms and the first block of a fiftieth of a second arrives 45 ms after
  it; `bbAbort` 13 ms.
- The fourteen rates are exact: 40, 20, 10, 5, 2.5, 1.25 Msps, 625, 312.5, 156.25, 78.125 ksps, 39062.5, 19531.25, 9765.625 and
  4882.8125 sps, and `bbQueryIQParameters` reports the bandwidth that was asked for (27, 17.8, 8, 3.75, 2, 1, 0.5, 0.25 MHz, 140,
  65, 30, 15, 8 and 4 kHz).
- At 40 Msps for 60 s: 99.96 % of the samples in the time, no sample loss flag and no warning.
- Samples: `bbDataType32fc` is float I/Q in mW. I and Q are in their places.
- The noise against the reference level, at 400 MHz in 1 MHz: at +20, +10, 0, -10, -20, -30 and -40 dBm it reads -65.6, -65.6,
  -73.4, -83.2, -91.8, -96.0 and -95.9 dBm, and nothing changes below that. At 100 MHz the last step was at -40 dBm.
- With the FM band on a whip a reference level of -40 dBm gave the API's "ADC overflow" warning, and FM then played another
  station than the one tuned.
- In OnAir: FM broadcast on the right frequency, DAB decoded (2.048 Msps asked for, 2.5 Msps taken), the 27 MHz view at 40 Msps,
  retunes, gain changes while it plays, stop and start.
- Unplugged while it streamed: the read fails with -14, and the device was open and streaming again 4.6 s later. Once the stream
  ended by itself with -13 ("Device packet framing issues") at a high gain and was opened again a second later.

### On an SP145

SP145A (serial 2325...) with the SP API 1.0.9 of Spike 4.0.18, the same computer.

- `spOpenDeviceBySerial` 0.6 s. A configure takes about 35 ms and the first block arrives 20 ms after it.
- Fourteen rates, exact: 61.44, 30.72, 15.36, 7.68, 3.84, 1.92 Msps, 960, 480, 240, 120, 60, 30, 15 and 7.5 ksps (the manual's
  table ends at 15 ksps; the device has the 1/8192 step). The bandwidth asked for (40 MHz divided by the same) is taken.
- At 61.44 Msps for 10 s: 99.97 % of the samples in the time, no sample loss flag.
- The noise against the reference level, at 400 MHz in 0.75 MHz: at +20, +10, 0, -10 and -20 dBm it reads -78.7, -78.7, -88.2,
  -95.6 and -98.5 dBm, and nothing changes below -20 dBm.
- `spSetPreselector` is not in this version of the library. `spSetGPSTimebaseUpdate` and `spSetReference` are taken.
- In OnAir: FM broadcast with RDS, on the right frequency.

### The two on one antenna

A BB60D and an SP145 on the two outputs of a 3 dB splitter:

- The FM station on 107.4 MHz in 50 kHz: -76.0 dBm (BB60D) and -76.6 dBm (SP145). A pager transmitter on 169.7 MHz: -86.1 and
  -87.4 dBm. Both show the station on the same side of the centre, with the centre at 107.5 MHz and at 107.4 MHz.
- The driver's gain from 30 dB up, 1 dB at a time: the stream is ended and started only at every fifth dB (37 to 50 ms), the level
  that arrives stays within 1 dB (-72 to -73 dBm on the BB60D, -73 to -74 dBm on the SP145) and rises 1 dB per dB in dBFS.

### On a VSG60A

VSG60A (serial 2304...) with the VSG API 1.2.1 of the SDK, its output on the input of the BB60D through a cable with 9 dB of
attenuation, a full-scale tone 100 kHz above the centre at 433.92 MHz, sent by OnAir's driver.

- `vsgOpenDeviceBySerial` 15.7 s the first time, 4.9 s later; the end of a transmission (the queue sent, the output off) 0.45 s.
- The tone is at 434.020 MHz, on the right side. Level set to -10, -30 and -60 dBm: -18.6, -38.5 and -68.5 dBm arrive (9 dB of
  cable: within 0.5 dB).
- No gaps: the envelope in blocks of 1 ms stays within 0.02 dB over 0.84 s, at 1, 20 and 54 Msps and at 12.5 ksps; 40 s at 1 Msps
  and 16 s at 54 Msps were sent at the generator's pace (the writes wait for its queue).
- While it sends: 1 MHz higher and 10 dB lower were taken at once (435.020 MHz, -48.7 dBm).
- After the end nothing is left on the output (the analyser's noise, -106 dBm in 50 kHz).

- From OnAir's transmit panel into the BB60D as OnAir's receiver: a DAB ensemble at -30 dBm was received and decoded (locked, SNR
  30 dB, five services, audio without a bad frame), and DVB-C2 at 10 Msps was sent. The level was moved while it sent. The first
  version sent 70 short gaps of silence in the first moments (the generator's queue is empty at the start and a signal made in
  real time cannot fill it at once); the driver now fills the queue with 0.15 s of silence first, and no gap was reported since.

Not tried: the BB60A and BB60C, the SP145B, the VSG200, an external 10 MHz source, a GPS antenna, two devices at once, Linux, a signal of
known level (the absolute scale is the API's; the two devices agree within 1.3 dB).

## What an SM200 or a VSG200 has to confirm

Nothing of these was seen on a device:

- SM200 / SM435: that the library lists the device, the order of I and Q, the rates of both base rates, the bandwidths, how long
  opening and a retune take, the preselector, the GPS setting, where more gain stops adding sensitivity.
- VSG200: that it is listed, and what the VSG60A showed above 6 GHz and below 30 MHz.

Not covered at all: the SM200C / SM435C on 10 GbE, GPS time stamps, triggers, a manual attenuator.

## Tests

`tests/source/test_signalhound.cpp` and `tests/source/test_signalhound_missing.cpp` run the driver against
`tests/source/signalhound_fake.cpp`, one stand-in library with the function names of the four APIs that behaves as the manuals
say and as the devices that were measured. For each family of analysers: the list, a device in use elsewhere, every rate step, the
level and scale, the order of I and Q (a tone at +rate/8 must come out at +rate/8), retunes and a new rate, a gain change inside
one step of the device (the stream goes on) and across steps, the reference input, the preselector, the GPS, the LTE rates (each
set only while the stream is ended), a stop that keeps the device open, a refused reference level, the samples that came with
"ADC overflow", a stream that does not start, a reset at the open, an unplug, a second source for the same device, and two devices
of a family. For the generator: the list, the level, the rate and the frequency, the pace of the writes, a retune while it sends,
the end, and a generator that goes away. Then one library alone, and none.

## Test checklist (for someone with another model)

Close Spike first. Note OnAir's version, the operating system, the model and the API version (the log has it). Attach the log (the
terminal output, or `onair.log` on Windows) to the report.

1. **Listing.** Is the device in the radio list with its model? Does the log show `radio library: ...sm_api...` (or the library
   of your device) and `Signal Hound: opened ...` at the first start? How long does the first start take?
2. **FM broadcast.** Mode FM, a strong local station, gain at 20 dB. Does it play, at the right frequency (no offset, not mirrored)?
3. **Gain.** Move the gain slider while it plays. Does the level follow? From which value on does the log say "ADC overflow"?
4. **Rates.** Try a low, a middle and the full rate. Does the waterfall stay continuous? Any "samples were lost" line in the log?
5. **Retune.** Type frequencies far apart (7 MHz, 100 MHz, 1 GHz, the top of the model). How long until the signal is there?
6. **Settings.** Preselector off and on, LTE sample rates, the external reference with a 10 MHz source: does it start, and is
   the frequency right?
7. **Stop and start.** Ten times in a row. Is every start immediate after the first?
8. **Unplug.** Pull the USB cable while receiving, wait 5 s, plug it in. Does the stream come back by itself?
9. **Generator.** A tone at -30 dBm into an analyser: is the level right, the frequency, is the transmission free of gaps?
