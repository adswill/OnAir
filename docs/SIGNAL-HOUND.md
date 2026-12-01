# Signal Hound BB60, SP145 and SM200

**Experimental, receive only. Tried on a real BB60D (see "Measured on a BB60D" below). The SP145 and the SM200 / SM435 have their
own API libraries of the same shape: they are listed, but nobody has tried them with OnAir, and their part of the driver was written
from the manuals of Signal Hound's SDK. Reports are welcome (the checklist at the end).**

OnAir drives Signal Hound's USB real-time spectrum analysers through Signal Hound's device APIs, the C libraries that come with
Spike and with Signal Hound's SDK. OnAir does not ship them; they are loaded at run time when they are there.

| Devices | Library | Rates | Frequency range | Tried |
|---|---|---|---|---|
| BB60A, BB60C, BB60D | `bb_api` (with `ftd2xx`) | 40 Msps divided by 1, 2, 4 ... 8192 | 9 kHz to 6 GHz (BB60D: 6.4 GHz) | BB60D |
| SP145 | `sp_api` | 61.44 Msps divided by 1, 2, 4 ... 4096 | 9 kHz to 15 GHz | no |
| SM200A, SM200B, SM435B (USB) | `sm_api` | 50 Msps divided by 1, 2, 4 ... 4096 | 100 kHz to 20.6 GHz (SM435B: 44.2 GHz) | no |

The SM200C and SM435C (10 GbE) are not supported.

## Install

Windows:

1. Install Signal Hound's **Spike** ([signalhound.com/spike](https://signalhound.com/spike/)). It brings the USB driver and the three
   libraries (`bb_api.dll` with `ftd2xx.dll`, `sp_api.dll`, `sm_api.dll`), which OnAir finds in Spike's folder
   (`C:\Program Files\Signal Hound\Spike`).
2. Close **Spike** and any other program that uses the analyser: a device can be open in one program at a time.
3. Start OnAir and press the refresh button next to the radio list. The device appears as `Signal Hound BB60D <serial>
   (experimental)`.

Linux, or without Spike: take the library of your device from Signal Hound's **SDK**
([signalhound.com, Software Development Kit](https://signalhound.com/software/signal-hound-software-development-kit-sdk/)), folder
`device_apis`:

- Linux: `libbb_api.so` (with `libftd2xx.so`), `libsp_api.so` or `libsm_api.so` from the `lib/linux_x64` folder of your system,
  copied to `/usr/local/lib` under these names (the SDK's files carry a version number, `libbb_api.so.5.0.9`), and the udev rule
  `sh_usb.rules`.
- Windows: `bb_api.dll` with `ftd2xx.dll`, `sp_api.dll` or `sm_api.dll` next to `OnAir.exe`. They need Microsoft's Visual C++
  2015-2022 runtime (x64).
- Anywhere else: set `ONAIR_SIGNALHOUND_DIR` to the folder that holds the library before starting OnAir. It is looked at first.

Each library is looked for by itself: with only `bb_api` there, a BB60 is listed and the other two families are not. The log (the
terminal, or `onair.log` on Windows) says which libraries were loaded, their versions and how many devices each one lists. Without
any library, when a Signal Hound device is plugged in (USB vendor 2817) the radio list and Help > Hardware show a hint, and the
Fix it panel has a button that opens the download page.

## What it does

- **Rates.** The APIs' IQ streaming runs at the family's full rate divided by a power of two (the table above). OnAir takes the
  slowest one at or above the rate that was asked for and works with that rate, with the widest bandwidth the manual gives for it
  (BB60: 27 MHz at 40 Msps, 17.8 MHz at 20 Msps, 8 MHz at 10 Msps ...; SP145: 40 MHz at 61.44 Msps; SM200: 41.5 MHz at 50 Msps)
  and the API's software filter on. So the widest view of a BB60 is 27 MHz.
- **Retunes.** In these APIs a setting only counts at the next configure, which ends the stream that runs. So OnAir ends the
  stream, sets the values and starts it again at every new frequency, level or rate. On a BB60D that is a gap of about 60 ms.
- **Gain** sets the reference level: 0 dB = +20 dBm, each dB more is 1 dB lower, up to 60 dB = -40 dBm. The attenuator and the
  amplifier are left to the API, which chooses them from the reference level. Below -40 dBm a BB60D adds no sensitivity, and with
  a busy band on the antenna its input is overdriven before that (the log says "ADC overflow", and what plays can then be another
  station): lower the gain. Auto gain works. The samples arrive scaled to mW (I*I + Q*Q is the power); OnAir scales them so that
  the reference level is 1.0.
- **Radio settings:** frequency correction (ppm), and the frequency reference: internal, or an external 10 MHz on the device's
  reference input (BB60C and BB60D: port 1; a BB60A has none). Not tried.
- **The device stays open** from its first start until OnAir is closed (opening a BB60D takes 1.5 s; the manual says about 20 s
  for an SM200). A stop only ends the stream; Spike can use the analyser again once OnAir is closed.
- **Several devices** can be listed and used; the calls of one library take turns, so two devices of the same family at high rates
  share one thread's time. Not tried.
- An unplugged device is closed, and looked for and opened again every second until it is back, as for OnAir's other radios.
- The log says once per start when samples were lost and when the input was overdriven.

## Measured on a BB60D

On a BB60D (serial 2327...) with the BB API 5.0.9 of Spike 4.0.18 (USB driver 1.3.0.4) on Windows 11 and a USB 3 port, a whip for
the FM band on its input.

- `bbGetSerialNumberList2` 5 ms; `bbOpenDeviceBySerialNumber` 1.5 s; `bbCloseDevice` 20 ms. The list no longer has a device this
  program has open (OnAir keeps it in its own list), and still has one that another program has open (opening it then fails, -14).
- A configure (`bbInitiate` with what was set) takes 8 to 50 ms and the first block of a fiftieth of a second arrives 45 ms after
  it; `bbAbort` 13 ms. Ten retunes in a row, each one delivering samples.
- The fourteen rates are exact: 40, 20, 10, 5, 2.5, 1.25 Msps, 625, 312.5, 156.25, 78.125 ksps, 39062.5, 19531.25, 9765.625 and
  4882.8125 sps, and `bbQueryIQParameters` reports the bandwidth that was asked for (27, 17.8, 8, 3.75, 2, 1, 0.5, 0.25 MHz, 140,
  65, 30, 15, 8 and 4 kHz).
- At 40 Msps for 60 s: 99.96 % of the samples in the time, no sample loss flag and no warning. Reads of 131072 pairs take up to
  33 ms. 73 starts in OnAir at 2.5, 5 and 40 Msps without a "samples were lost" line.
- Samples: `bbDataType32fc` is float I/Q in mW. An FM station on 107.4 MHz reads -54.6 dBm in 50 kHz; the whole FM band reads
  -42 dBm with peaks of -31 dBm in 27 MHz.
- I and Q are in their places: the station is on 107.4 MHz with the centre at 107.5 and at 107.3 MHz.
- The reference level against the noise, with next to no signal on the input, at 5 Msps: at +20, 0, -20, -40, -60, -80 and -100 dBm the samples read -61,
  -69, -89, -100, -100, -100 and -100 dBm. Below -40 dBm nothing changes, so the gain ends there. With the FM band on the whip a
  reference level of -40 dBm gave the API's "ADC overflow" warning, and FM then played another station than the one tuned; at
  0 dBm (gain 20 dB) it is clean.
- In OnAir: FM broadcast on the right frequency, DAB decoded (2.048 Msps asked for, 2.5 Msps taken), the 27 MHz view
  at 40 Msps with a smooth waterfall, retunes, gain changes while it plays, auto gain, stop and start.
- Unplugged while it streamed: the read fails with -14 ("Device connection issues detected"), and the device was open and
  streaming again 4.6 s later. Once the stream ended by itself with -13 ("Device packet framing issues") at a high gain and was
  opened again a second later.

Not tried: the BB60A and BB60C, the external 10 MHz reference, a second device, Linux, a signal of known level (the absolute scale
is the API's).

## What an SP145 or an SM200 has to confirm

Nothing of these two families was seen on a device:

- That the library loads and lists the device, and the model names in the list.
- The order of I and Q, and that a signal at the reference level arrives as 1.0.
- The real rates and bandwidths of every step, and whether the SP145 has a 1/8192 step (its header says so, its manual's table ends
  at 1/4096).
- How long opening, a start and a retune take.
- Whether the full rates (61.44 and 50 Msps) arrive without lost samples.
- Where more gain stops adding sensitivity (the slider ends at -40 dBm, the BB60D's value).

Not covered at all: the SM200C / SM435C on 10 GbE, the GPS and its time stamps, triggers, the preselector, a manual attenuator.

## Tests

`tests/source/test_signalhound.cpp` and `tests/source/test_signalhound_missing.cpp` run the driver against
`tests/source/signalhound_fake.cpp`, one stand-in library with the function names of the three APIs that behaves as the manuals
say and as the BB60D that was measured. For each family: the list, a device in use elsewhere, every rate step, the level and scale,
the order of I and Q (a tone at +rate/8 must come out at +rate/8), retunes and a new rate, the reference input (set only while the
stream is ended), a stop that keeps the device open, a refused reference level, a stream that does not start, an unplug, a second
source for the same device, and two devices of a family. Then one library alone, and none.

## Test checklist (for someone with another model)

Close Spike first. Note OnAir's version, the operating system, the model and the API version (the log has it). Attach the log (the
terminal output, or `onair.log` on Windows) to the report.

1. **Listing.** Is the device in the radio list with its model? Does the log show `radio library: ...sp_api...` (or `sm_api`,
   `bb_api`) and `Signal Hound: opened ...` at the first start? How long does the first start take?
2. **FM broadcast.** Mode FM, a strong local station, gain at 20 dB. Does it play, at the right frequency (no offset, not mirrored)?
3. **Gain.** Move the gain slider while it plays. Does the level follow? From which value on does the log say "ADC overflow"?
4. **Rates.** Try a low, a middle and the full rate. Does the waterfall stay continuous? Any "samples were lost" line in the log?
5. **Retune.** Type frequencies far apart (7 MHz, 100 MHz, 1 GHz, the top of the model). How long until the signal is there?
6. **External reference.** Radio settings, Frequency reference = External 10 MHz with a 10 MHz source connected: does it start,
   and is the frequency right?
7. **Stop and start.** Ten times in a row. Is every start immediate after the first?
8. **Unplug.** Pull the USB cable while receiving, wait 5 s, plug it in. Does the stream come back by itself?
