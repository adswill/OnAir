# GNSS RTK-lite, part A: RTCM 3 and NTRIP corrections (4.8)

Part A adds the two input pieces that carrier-phase corrections need. It does not yet change any position the GNSS mode shows.

- **RTCM 3 decoder** (`core/include/dect2/gnss/rtcm3.h`): CRC-24Q framing and decoding of the reference station position (1005, 1006) and antenna text (1033), the GPS (1019), GLONASS (1020), BeiDou (1042) and Galileo I/NAV (1046) ephemerides, the GLONASS code-phase biases (1230) and the MSM4 and MSM7 observations of GPS, GLONASS, Galileo, QZSS and BeiDou. Everything else is counted and skipped. The layouts were compared with RTKLIB `rtcm3.c`, and two short RTKLIB recordings are test data (credited in `THIRD_PARTY.md`).
- **NTRIP client** (`core/include/dect2/gnss/ntrip.h`): fetches a caster's source table for a mountpoint picker, and streams one mountpoint into the decoder. NTRIP v1 ("ICY 200 OK") and v2 (HTTP/1.1, plain or chunked) are both understood.

## Opt-in

Nothing connects anywhere until the user asks for it: a source table is fetched when the user presses the button, and the stream starts when the user starts it. No default caster is built in.

## Free casters

Many national CORS networks give free access after a free registration, and RTK2go (rtk2go.com) is a free community caster. Use the caster's plain TCP port, usually 2101: OnAir SDR has no TLS stack, so casters that only accept TLS are not supported. Pick a mountpoint close to you (a reference station within about 20 km works best), and one that sends MSM4 or MSM7 observations (the older 1004 and 1012 messages are not decoded).

## Privacy

- Mountpoints that are virtual reference stations (shown as "needs position" in the picker) want your position. When one is set, OnAir sends it to the caster as an NMEA GGA sentence every 10 seconds, after the stream has started. That position leaves your computer and goes to the caster operator. Mountpoints that do not need it receive nothing but the request.
- The user name and password are sent only to the caster you entered, in the standard Basic authorisation header of the request, over plain TCP. Plain TCP is not encrypted, so use a password you use nowhere else. They are stored as a secret preference (key names containing "password", see `isSecretPrefKey`), which keeps them out of the normal backup file, and they are never written to a log or shown in a status message.

## Tests

`gnss_rtcm` covers the decoder and `gnss_ntrip` covers the client against a fake caster on 127.0.0.1: source table (v1 and v2), "ICY 200 OK" and chunked streams, the authorisation header, the GGA format and timing, a refused login, and `stop()` returning promptly.
