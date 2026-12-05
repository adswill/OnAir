# Aaronia SPECTRAN V6 and V6 ECO

**Experimental: written from Aaronia's public documentation. The V6 ECO part has since run on a real device (a V6 ECO 150XA-6, see
"Measured on a V6 ECO" below); the full-size V6 has only run against a fake RTSA API. Reports are welcome (issue #482).**

OnAir SDR drives the SPECTRAN V6 and the V6 ECO through Aaronia's **RTSA API**, the C library that comes with the **RTSA-Suite PRO**.
OnAir does not ship it; it is loaded at run time when it is installed. Receive and transmit both go through it.

## Install

1. Install the **RTSA-Suite PRO** from [aaronia.com/downloads](https://aaronia.com/downloads) (64-bit Windows or Linux; Aaronia
   offers no macOS build).
   - Windows: the default folder is `C:\Program Files\Aaronia AG\Aaronia RTSA-Suite PRO`. Choose "Install SPECTRAN V6 driver" in the
     installer.
   - Linux: the default folder is `/opt/aaronia-rtsa-suite/Aaronia-RTSA-Suite-PRO`. Add Aaronia's udev rule as its installer or manual
     explains, then unplug and replug the device. For the high rates, raise the USB buffer memory (kernel parameter
     `usbcore.usbfs_memory_mb`, often 16 MB by default) as Aaronia's Linux notes describe.
2. Start the RTSA-Suite PRO once with the device plugged in, so that it can update the device's firmware, then **close it**: the device
   can be open in one program at a time.
3. Start OnAir and press the refresh button next to the radio list. The device appears as `Aaronia SPECTRAN V6 <serial> (experimental)`
   or `Aaronia SPECTRAN V6 ECO <serial> (experimental)`.

OnAir looks for the library in these places:

- Windows: `<install>\sdk\AaroniaRTSAAPI.dll`, then `<install>\AaroniaRTSAAPI.dll`, where `<install>` is the folder above (under
  `ProgramW6432` / `ProgramFiles`). The libraries it needs are loaded from `<install>`.
- Linux: `<install>/libAaroniaRTSAAPI.so`, then `<install>/sdk/libAaroniaRTSAAPI.so`. If the library cannot find its own dependencies,
  start OnAir with `LD_LIBRARY_PATH=/opt/aaronia-rtsa-suite/Aaronia-RTSA-Suite-PRO`.
- Installed elsewhere: set `ONAIR_RTSA_DIR` to the install folder before starting OnAir.

The log (the terminal, or `onair.log` on Windows) says which library was loaded and how many devices the RTSA API lists. Without the
library, starting the device says "Aaronia RTSA-Suite PRO is not installed", and the Fix it panel links to Aaronia's download page.
When an Aaronia USB device (vendor id 2f72) is plugged in but the library is missing, the radio list shows a hint as well.

## What it does

- **Receive.** The device is opened as `spectranv6/iqreceiver` (or `spectranv6eco/iqreceiver`). The RTSA API resamples, so any sample
  rate works: OnAir sets `main/spanfreq` to the rate / 1.5 (Aaronia's README: the packets come at 1.5 x the span) and uses the rate that the
  packets report. On the V6 the receiver clock is the slowest one that carries the rate (46.08 to 245.76 MHz), or the one chosen in the
  radio settings. OnAir sets no limit of its own; what the device cannot do it adjusts, and the start message says so.
- **Below 5 MHz on the V6 ECO.** Its `iqreceiver` takes no `main/centerfreq` below 5 MHz (a lower value comes back adjusted to 5 MHz).
  Below that the device stays at 5 MHz and runs a multiple of the rate, wide enough to hold the wanted frequency, and OnAir shifts it to
  the centre, filters and decimates. The log says so (`... is below the device's lowest centre`). The lowest centre is read from the
  device at every start, so a model with another one is handled the same way. Raw mode is not shifted.
- **Tuning down across 8 MHz on the V6 ECO takes about 12 s.** A V6 ECO that was started above 8 MHz and is tuned below it while it
  streams often stays set up for where it started: what is below about 4 MHz is then weak or missing. So OnAir closes the device, resets
  it and starts it on the new frequency. Tuning around below 8 MHz, and from there upwards, is immediate.
- **Starts.** The first samples come 1.5 to 3.7 s after a start. Before every open OnAir has the RTSA API look for the devices again and
  waits until the device is listed as ready. A start that delivers nothing within 6 s is closed, reset (`AARTSAAPI_ResetDevices`) and
  opened again, at most twice; the device is also reset between receiving and transmitting, which makes that change take 6 to 7 s.
  The reset is for every SPECTRAN the API knows, so it is left out while OnAir has a second one open.
- **Raw mode** (radio settings: Mode = Raw): `spectranv6/raw`, the receiver clock divided by 1 to 512 (`main/decimation`). OnAir takes the
  smallest of those rates at or above what the mode asks for. The V6 ECO runs at 61.44 MHz in this mode.
- **Gain** sets the reference level (`main/reflevel`, the level that fills the converter): 0 dB = +10 dBm, each dB more is 1 dB lower
  (30 dB = -20 dBm). It changes while the stream runs. The samples arrive in volts; OnAir scales them so that the reference level is 1.0.
  The V6 has no plain gain: the RTSA API takes the reference level together with the RF amplifier (`calibration/preamp`, a radio setting),
  and the reference level is only taken while `device/gaincontrol` is Manual (the V6's default, and OnAir writes it at every start; the V6 ECO
  has no such item). OnAir reads the level back after setting it: when the device kept another one (a Peak / Power gain control, a refused or
  clipped value) the start / retune message says so and the log has the reason. Auto gain uses the same slider.
- **Radio settings:** frequency correction (ppm), Mode, RF amplifier (`calibration/preamp`), USB compression, stream clock source (GPS,
  PPS, 10 MHz reference), TX lead time; on the V6 also the receiver clock, the RX 1 / RX 2 input and the gain control (manual, peak, power).
  "Keep" leaves the device's own setting alone.
- **Transmit** (the devices with the TX option): the device is opened as `spectranv6/iqtransmitter`. `main/centerfreq`, `main/spanfreq`
  (the sample rate, and never less than 20 MHz: with a narrower span a V6 ECO takes the packets and sends nothing) and `main/transgain`
  (the TX gain in dB) are set, and the samples go out as timed packets, kept a lead time ahead of the device's stream clock (50 ms on the
  V6, 500 ms on the V6 ECO, as Aaronia's samples; radio setting "TX lead time"). Full scale (1.0) is sent as 0 dBm before
  `main/transgain`. OnAir warns but never blocks a transmission; rate and level are passed as given. A frequency the transmitter adjusts
  (a V6 ECO's starts at 22 MHz) is refused with the nearest one it takes, since the signal would otherwise go out there.
- The receiver and the transmitter cannot have the device at the same time (it is opened in one mode at a time). Full duplex through
  `iqtransceiver` is not used yet.
- An unplugged device is opened again every second until it is back, as for OnAir's other radios.

## Measured on a V6 ECO

On a V6 ECO 150XA-6 (options: TX, preamplifier, 9 kHz) with the RTSA-Suite PRO 3.0.3 (RTSA API 1.4) on Windows 11 and a USB 3 port.
A second receiver (an RTL-SDR on the TX output behind an attenuator and a limiter, an IC-705 on the same antenna for short wave) said
what was really there.

- The library paths, `AARTSAAPI_Init_With_Path`, the packet and device-info layouts and the result codes are right.
- `iqreceiver`: the rate is 1.5 x `main/spanfreq`, exactly, and stops growing at 59.2137 Msps (not 61.44). The packets' band is
  `spanFrequency` wide: the centre is `startFrequency + spanFrequency / 2`.
- Samples are volts, 0 dBm = sqrt(0.05). `main/reflevel` goes from -55 to +23 dBm in 0.5 dB steps; it and the RF amplifier
  (`calibration/preamp`: auto, off, amp1, amp2) act while it streams. OnAir's gain slider still starts at +10 dBm.
- `main/centerfreq` has a minimum of 5 MHz in `iqreceiver` and of 22 MHz in `iqtransmitter`; a lower value returns
  `AARTSAAPI_WARNING_VALUE_ADJUSTED` and reads back as the minimum.
- `main/spanfreq` and `main/centerfreq` can change while the receiver streams; the new rate arrives within 0.1 s, behind a few packets
  still at the old one. A disconnect and connect of the open device leaves it without samples.
- An open has to wait for a finished `AARTSAAPI_RescanDevices` (not `AARTSAAPI_RETRY`) and a device that `AARTSAAPI_EnumDevice` reports
  as ready; otherwise it fails with "not found" or connects and delivers nothing. With that wait a start right after a stop takes 1.5 s.
- About one start in ten reaches the running state and delivers nothing; a reset cures it, at times only the second one. The device is
  ready again 2.7 s after a reset.
- After the transmitter, the receiver delivers nothing without a reset; after the receiver, the transmitter did not reach its running
  state at two of four starts without one.
- Transmit: `iqtransmitter` has `main/centerfreq` (22 MHz to 8 GHz), `main/spanfreq` and `main/transgain` (-100 to +10 dB), and
  `device/transmittermode` is "Stream" by default. A 1 Msps tone on 433.92 MHz: nothing at a span of 1 and 10 MHz, there at 20 and
  50 MHz, on the right frequency and side, gone after the stop. A lead of 0.15 s was enough.
- Started at 10.1 or 9 MHz and tuned to 5.5 or 5 MHz while streaming, a broadcast carrier on 3.955 MHz was missing in 11 of 21 tries;
  started at 8 MHz or lower, or on the frequency itself, in none of 19. Small retunes afterwards did not bring it back. A change of the
  rate alone never did that.

Not tried on the ECO: raw mode, USB 2, Linux, the absolute transmit level, other transmit rates than 1 Msps from OnAir's TX window.

## Not verified on a device

Everything below comes from Aaronia's public samples and README and from how SDR++ and SatDump use the API, not from a measurement
(for the V6 ECO, see above for what has been measured since):

- the library paths and `AARTSAAPI_Init_With_Path` with the install folder (older libraries without it get `AARTSAAPI_Init`)
- the layouts of `AARTSAAPI_Packet` and `AARTSAAPI_DeviceInfo` and the result codes (declared in `core/src/source/aartsa_min.h`)
- the sample scale: volts, 0 dBm = an amplitude of sqrt(0.05); a different scale only moves OnAir's level meter, the AGC copes
- the reference level range (the device adjusts it; OnAir reads back what it took) and the RF amplifier names of each model
- that the iqreceiver rate is 1.5 x the span on every model, and the receiver clock names the V6 accepts
- transmit: the packet times and `startFrequency` = centre - rate / 2, the span OnAir sets (= the rate), the `main/transgain` range, the
  lead times, and the end of a transmission (a short silent packet with the end flags)
- the frequency ranges OnAir shows (9 kHz to 20 GHz for the V6, 9 kHz to 8 GHz for the ECO) are notes only; the RTSA API decides

The tests (`tests/source/test_spectran.cpp`, `tests/source/test_spectran_missing.cpp`) run the driver against
`tests/source/spectran_fake.cpp`, a stand-in library with the same function names: listing, both receive modes, the rate plan, the
level and scale, the order of I and Q (a tone at +rate/8 must come out at +rate/8), live retunes, rate changes (nothing that sets the rate
is sent while the device streams), an unplug, a busy device, transmit pacing, gaps and flags, a missing library and a library that does
not start. They show the driver follows the documentation; they cannot show the documentation matches the device. With `eco_real` set,
the fake behaves as the measured V6 ECO (the lowest centres, a span that changes while it streams, a start that delivers nothing): the
tests then check the shift below 5 MHz, a retune and a rate change without a stop, the new start below 8 MHz, the reset after an empty
start and before the transmitter, and the refusal of a transmit frequency below 22 MHz.

## Test checklist (for someone with the device)

Close the RTSA-Suite PRO first. Note OnAir's version, the operating system, the model (V6 / V6 PLUS / V6 ECO) and the RTSA-Suite PRO
version. Attach the log (the terminal output, or `onair.log` on Windows) to the report.

1. **Listing.** Is the device in the radio list? Does the log show `radio library: ...AaroniaRTSAAPI...` and `SPECTRAN: the RTSA API lists 1 device(s)`?
2. **FM broadcast.** Pick the device, mode FM, a strong local station, sample rate left at the default. Does it play? Is the station at
   the right frequency (no offset, not mirrored)? Does the log say `the device delivers ... Msps`, and is that the rate the app shows?
3. **Gain.** Move the gain slider from 0 to 60 dB while it plays. Does the level change smoothly, with no dropouts? Any "adjusted by the
   device" note? At what gain does a strong station start to distort?
4. **Rates.** Try 1, 10, 50 Msps (V6 ECO: up to 61.44) and on the V6 also 100 and 245.76 Msps. Does the waterfall stay continuous? Any
   USB errors in the log?
5. **Raw mode.** Radio settings, Mode = Raw, restart. Same FM station: does it still play, and at which rate?
6. **Retune.** Click across the band and type frequencies far apart (100 MHz, 1 GHz, 2.4 GHz). Does it follow at once?
7. **Unplug.** Pull the USB cable while receiving, wait 5 s, plug it in. Does the stream come back by itself?
8. **Transmit (into a dummy load or an attenuator, on a frequency you may use).** Open the TX window, choose the SPECTRAN, send a carrier
   or a test tone at -30 dB TX gain. Is it on the right frequency? Is the level roughly 0 dBm + TX gain? Any gaps or clicks (try TX lead
   time 0.05, 0.2 and 0.5 s)? Does it stop cleanly when you stop it?
9. **Other model.** If a second SPECTRAN model is at hand (V6 PLUS and V6 ECO), repeat 1, 2 and 8 with it.
