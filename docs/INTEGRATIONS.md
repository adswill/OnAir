# Integrations: MQTT, Home Assistant, webhook, JSON lines

View > Integrations. Send what OnAir SDR decodes to other programs. Everything is off until you tick a sink and type its address. There are no default servers, nothing is sent while a sink is off or its address is empty, and nothing goes to the OnAir map from here (the map guard that holds uploads while and after you transmit is untouched).

## Save decoded messages (files)

View > Integrations > Save messages. One tick, a folder, a format. Every message OnAir decodes is appended to a file in that folder: one file per day (UTC) per mode, named `onair-<mode>-<YYYY-MM-DD>.<jsonl|json|csv>`, for example `onair-Inmarsat-C-2026-10-31.jsonl`. Ticking it picks the folder `<data folder>/messages` when none is set.

* JSON Lines (default): one object per line. JSON: one array per file, valid after every message. CSV: header `timestamp,mode,type,source,freq_hz,quality,text,fields_json`, opens in a spreadsheet.
* Fields: `timestamp` (ISO-8601 UTC), `mode`, `type`, `source` (sender, aircraft, ship, station or id), `freq_hz`, `quality` and `quality_field` (SNR or similar when the decoder knows it), `text` (the message) and `fields` (every decoded value).
* Covered: everything that raises an automation event: ADS-B, ACARS, VDL2, HFDL, pagers (POCSAG/FLEX), AIS, DSC, APRS, sondes, GNSS, LoRa and mesh, Bluetooth, Remote ID, signals, and the text messages of Inmarsat-C, Inmarsat Aero and NAVTEX (`msg.inmarsat_c`, `msg.aero`, `msg.navtex`, new family "msg"). Voice calls, plug-ins, sessions, satellite passes, time and receiver status are not saved here.
* Saved messages are never rate-limited (the events-per-second limit protects a broker, not a file). It works with no other sink set up.
* This is not the same as the UDP output (Settings > Server > "Send decoded messages as UDP JSON lines"): that one only sends datagrams to an address and port and writes no file, and the message database (View > Message database) is a separate store. Before this change Inmarsat-C and Aero raised no events at all, so neither the UDP output, the message database nor Integrations ever saw them; they do now.

## MQTT

* Broker address, port (1883; 8883 with TLS), optional user and password, optional client id (random when empty).
* QoS 0 (at most once) or 1 (at least once: the hub waits for the PUBACK, reconnects after a drop and tries once more). Retain is off by default.
* TLS verifies the broker certificate against the system store. A build without TLS refuses to connect rather than fall back to plain MQTT; use a TLS proxy or port 1883 on a trusted network.
* The password is saved in `integrations/integrations.json` in the data folder (readable by you only, like the watchlist tokens). It is not written to a log, the status text, a message or a backup without the passphrase block.
* Connection failures retry with a back-off from 2 s to 60 s; events wait in a queue of 2000 (the oldest is dropped and counted).

### Topic template

Default: `onair/{family}/{sub}/{ident}`, for example `onair/adsb/aircraft/4840D6`.

| Placeholder | Value |
|---|---|
| `{family}` | `adsb`, `ais`, `aprs`, `pager`, `acars`, `vdl2`, `hfdl`, `sonde`, `lora`, `voice` ... |
| `{type}` | the whole event type, `adsb.aircraft` |
| `{sub}` | the part after the dot, `aircraft` |
| `{mode}` | the mode name (ADS-B, POCSAG ...) |
| `{ident}` | the best identifier: ICAO hex, MMSI, call sign, id, serial, address, source ... |
| `{freq_mhz}` | the frequency in MHz |
| `{field:NAME}` | any field of the event |

Every substituted value is made safe for a topic level: `/ + #` and control characters become `_`, spaces become `_`, an empty value becomes `_`. A template with wildcards, a leading `/` or an unknown placeholder is refused and shown in red.

### Payload

One JSON object per event:

```json
{"source":"OnAir","type":"adsb.aircraft","mode":"ADS-B","freq_hz":1090000000,"time":1792232100,"ident":"4840D6","fields":{"callsign":"KLM1023","alt_ft":30000}}
```

### Home Assistant

Tick "Home Assistant discovery". On each (re)connect OnAir publishes, retained, `<state base>/status = online` (the last will sets it to `offline`) and the config of five sensors under `homeassistant/sensor/onair_<key>/config`: last aircraft, vessel, APRS station, pager message and radiosonde. The state topics are `<state base>/ha/<key>` (default `onair/ha/adsb` ...) with the event JSON as payload and as attributes. The prefix and the state base are editable.

## Webhook

One POST per event (the JSON above, `Content-Type: application/json`) to the http(s) address you give, with an optional `Authorization: Bearer` token. Different from the watchlist webhook, which posts only matches of your lists in the watchlist's own shape.

## JSON-lines file

The same JSON, one object per line, appended. When the file passes the size you set (default 100 MB) it is renamed to `<file>.1` (the previous `.1` is replaced) and a new one starts. 0 = never rotate.

## What goes out

The "What to send" tab ticks the families. The default is the decoded-message families (aircraft, ACARS, VDL2, HFDL, pagers, AIS, DSC, APRS, sondes, GNSS, LoRa and mesh, Bluetooth, Remote ID, signals). Not ticked by default: digital voice call records (who, which talkgroup, never audio), plug-in events, finished sessions, satellite passes, time signals and receiver status. A limit of events per second (default 100; 0 = none) protects the broker; what goes over it is dropped and counted on the Status tab. Encrypted traffic is never decoded, so nothing of it is published.

## Where it lives in the code

`core/src/integrations/mqtt.cpp` (packet encoder/decoder, the client), `core/src/integrations/integrations.cpp` (topic templates, event JSON, Home Assistant, settings file, the Hub with its worker thread), `app/integrations/integrations_ui.cpp` (the window). Events arrive through a fifth hook of the automation engine (`Engine::setPublisher`), beside the tap (message database), observer (plug-ins), watcher (watchlists) and streamer (remote API). Tests: `tests/integrations/test_integrations.cpp` (packet bytes, topics, JSON, settings, an in-process fake broker for login, QoS 0 and 1, retain, reconnect, Home Assistant, the sinks, the rate limit and "nothing sent unless switched on").

## MQTT commands

Tick "Accept commands over MQTT" (off by default). OnAir subscribes to `<state topic base>/cmd/+` (default `onair/cmd/+`) and runs the receiver controls; the value is the payload. The answer goes to `<base>/cmdresult` as `{"command":"frequency","ok":true}` or with `"ok":false,"error":"..."`.

| Topic | Payload |
|---|---|
| `cmd/start` | empty, or a device number from the radio list |
| `cmd/stop` | empty |
| `cmd/frequency` | `145.5MHz`, `7100 kHz`, `1.09GHz`; a plain number is Hz |
| `cmd/samplerate` | the same units, or `auto` |
| `cmd/gain` | dB, a number |
| `cmd/autogain` | `on` / `off` |
| `cmd/mode` | the family number from `/api/v1/modes`, optionally `family/sub-id` |
| `cmd/volume` | `0.5` or `50%` |
| `cmd/mute` | `on` / `off` |
| `cmd/record` | `iq`, `audio` or `stop` |

Receive controls only: there is no transmit command and a payload cannot add one. Anyone who can publish to your broker can retune the receiver, so use a broker login (and TLS beyond your own network). In Home Assistant, an MQTT `number` or `button` entity with `command_topic: onair/cmd/frequency` is enough.

## Headless server

`onair-server` reads the same `integrations.json` (copy it from the desktop app's data folder, or set `integrations_file` in `server.conf`; by default it looks next to `server.conf`). MQTT, JSON lines, saved messages and MQTT commands work there. The webhook sink does not (it needs the desktop app's web client) and shows "no web client". The server's own message stream for `/api/v1/events` is not part of this.

## Not covered yet

Mesh, SARSAT and other decoders that do not raise an automation event yet are not published (they appear as soon as they emit one).
