# Cast to a TV or speaker

Outputs tab > Cast to a TV or speaker. Press "Find devices": OnAir SDR sends one UPnP search (SSDP, 239.255.255.250:1900) on your private network and lists the
DLNA / UPnP media renderers that answer (many smart TVs and speakers). Nothing is sent on the network before you press it.

Pick a device and press "Cast the playing service". OnAir starts the network tuner for the network (with a key) if it is not already on, then tells the device
(SOAP SetAVTransportURI, Play) to fetch `/stream/<service>?key=...`, the programme as a transport stream. "stop casting" sends Stop.

Rules: only private IPv4 addresses are contacted; a device's control address must be on the device itself. Code: `core/src/net/cast.cpp`, test `tests/net/test_cast.cpp`
(parsing, SOAP messages, a loopback fake renderer). Untested on real TVs: some renderers want a different media type or only HLS.

Format choice: the renderer is asked for its ConnectionManager Sink list; a transport stream is sent when it lists video/mpeg, mp2t or DLNA MPEG-TS, otherwise HLS when it lists mpegurl. An audio-only list is refused with a plain message (OnAir has no plain audio stream yet).

Chromecast (needs the TLS library in the build): mDNS `_googlecast._tcp` (one query when Find devices is pressed), Cast v2 over TLS port 8009 with hand-written CastMessage protobufs, CONNECT, LAUNCH of the Default Media Receiver CC1AD845, LOAD of the HLS address (LIVE), heartbeat PING/PONG, STOP. The device certificate is not checked (Chromecasts use a per-device certificate from Google's device CA). Untested on a real Chromecast.

The Cast button is in the TV player row (all TV modes). Radio modes (FM, AM, DAB) have no button yet: they need an audio stream from the network tuner.
It needs TLS in the core, and the TLS library is optional in OnAir (DECT2_WITH_TLS), so it is next once TLS is always built.
