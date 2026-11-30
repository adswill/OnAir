#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

# Checks the layout of the interface for overlapping, cut-off and squashed controls: runs the developer build of the app (configured with
# -DDECT2_UI_LAYOUT_CHECK=ON, see app/ui/layout_check.cpp) hidden and muted for every mode and tab at the window sizes and display scales of
# common Windows laptops and monitors, and sums up the reports. It never captures the screen and never plays sound. The app runs as a renamed
# copy, so its settings are its own (macOS: the defaults domain of the copy, deleted after each run) and the real ones are not touched.
#
#   tools/ui_layout_check.sh [build dir] [output dir]
#   environment: JOBS=4 (runs at the same time), QUICK=1 (the three smallest sizes, fewer tabs), SIZES="1366x660@1.25 ..." (WxH@scale),
#                MODES="dvb fm adsb ..." (only these), VARIANT=n (layout of the new interface, 0-7), CLASSIC=1 (the classic interface),
#                SHOTS=1 (also a screenshot of each run), RADIO=1 (a fake radio, tests/source/native_fakes.cpp, selected and stopped instead of the
#                running test signal: the radio's gain, bias-tee and settings controls show), UILEVEL=simple (the Simple view of every mode;
#                the default is advanced, the tabs), SIMPLEMENUS=1 (the simple menu bar: Listen, Decode, Record, Settings, Help, More)
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${1:-$ROOT/build-ui}"
OUT="${2:-${TMPDIR:-/tmp}/onair-layout-$(date +%Y%m%d-%H%M%S)}"
JOBS="${JOBS:-4}"
APP="$BUILD/dect2"
[ -x "$APP" ] || APP="$BUILD/dect2.exe"
if [ ! -x "$APP" ]; then echo "no app in $BUILD: cmake -S . -B build-ui -DCMAKE_BUILD_TYPE=Release -DDECT2_BUILD_APP=ON -DDECT2_UI_LAYOUT_CHECK=ON && cmake --build build-ui --target dect2" >&2; exit 1; fi
mkdir -p "$OUT/reports" "$OUT/shots" "$OUT/bin"
START=--autostart
if [ "${RADIO:-0}" = 1 ]; then   # the fake vendor libraries of the driver tests, under every name the drivers look for
    ext=.so; [ "$(uname)" = Darwin ] && ext=.dylib
    mkdir -p "$OUT/fakes"
    c++ -std=c++20 -O1 -shared -fPIC -fvisibility=hidden "$ROOT/tests/source/native_fakes.cpp" -o "$OUT/fakes/fake$ext" || exit 1
    for stem in rtlsdr airspy bladeRF LimeSuite iio uhd airspyhf; do cp "$OUT/fakes/fake$ext" "$OUT/fakes/lib$stem$ext"; done
    cp "$OUT/fakes/fake$ext" "$OUT/fakes/libsdrplay_api.so"
    export DECT2_NATIVE_LIBDIR="$OUT/fakes"
    START=""
fi

# a maximised window (or the default window, 1500 x 900 points at most) on: 1366x768 at 100/125/150 %, 1920x1080 at 100/125/150 %, 1280x720, 1024x600
SIZES="${SIZES:-1366x680@1.0 1366x660@1.25 1366x642@1.5 1500x900@1.0 1875x973@1.25 1904x954@1.5 1264x633@1.0 1008x513@1.0}"
[ "${QUICK:-0}" = 1 ] && SIZES="${QUICK_SIZES:-1366x660@1.25 1366x642@1.5 1008x513@1.0}"

# mode, its arguments and its tabs (the TV and receiver tabs also by their sub-views)
MODELIST="dvb	--dvb	Overview|TV|Guide|Teletext|Receiver|Signalling|FEC|Frame map|Channel|Stream|TS|Scan|Antenna|History
atsc	--atsc	Overview|TV|Receiver|Stream|TS|Scan|Antenna|History
atsc3	--atsc3	Overview|TV|Receiver|Stream|TS|Scan|Antenna|History
isdbt	--isdbt	Overview|TV|Receiver|Stream|TS|Scan|Antenna|History
dab	--dab	Overview|Radio|Ensemble|Map|Analyzer|FIC|Scan|Antenna|History
fm	--fm	Overview|Radio|Scan|History
dvbs	--mode dvbs	Overview|TV|Receiver|Stream|TS|History
dtmb	--mode dtmb	Overview|TV|Receiver|Stream|TS|Scan|History
dvbc	--mode dvbc	Overview|TV|Receiver|Stream|TS|History
atv	--mode atv	Overview|Video|Receiver|History
mac	--mode mac	Overview|Video|Receiver|History
dmr	--mode dmr	Overview|Calls|Receiver|History
drm	--mode drm	Overview|Radio|Receiver|History
adsb	--mode adsb	Overview|Aircraft|Receiver|History
gnss	--mode gnss	Overview|Sky|Receiver|History
sonde	--mode sonde	Overview|Sondes|Receiver|History
ais	--mode ais	Overview|Ships|Receiver|History
navtex	--mode navtex	Overview|Messages|Receiver|History
dsc	--mode dsc	Overview|Messages|Receiver|History
wefax	--mode wefax	Overview|Messages|Receiver|History
acars	--mode acars	Overview|Messages|Receiver|History
inmc	--mode inmc	Overview|Messages|Receiver|History
aero	--mode aero	Overview|Messages|Receiver|History
iridium	--mode iridium	Overview|Iridium|Receiver|History
orbcomm	--mode orbcomm	Overview|Orbcomm|Receiver|History
meshtastic	--mode meshtastic	Overview|Mesh|Receiver|History
meshcore	--mode meshcore	Overview|Mesh|Receiver|History
loraaprs	--mode loraaprs	Overview|Mesh|Receiver|History
meshcom	--mode meshcom	Overview|Mesh|Receiver|History
lorawan	--mode lorawan	Overview|Mesh|Receiver|History
hdr	--mode hdr	Overview|Radio|Receiver|History
cdr	--mode cdr	Overview|Radio|Receiver|History
pocsag	--mode pocsag	Overview|Messages|Receiver|History
flex	--mode flex	Overview|Messages|Receiver|History
packet	--mode packet	Overview|Packets|Receiver|History
rtty	--mode rtty	Overview|Decoders|Receiver|History
sstv	--mode sstv	Overview|Decoders|Receiver|History
freedv	--mode freedv	Overview|Decoders|Receiver|History
ft8	--mode ft8	Overview|Decoders|Receiver|History
ft4	--mode ft4	Overview|Decoders|Receiver|History
ft2	--mode ft2	Overview|Decoders|Receiver|History
wspr	--mode wspr	Overview|Decoders|Receiver|History
airband	--mode airband	Overview|Channels|Receiver|History
vdl2	--mode vdl2	Overview|Messages|Receiver|History
ism	--mode ism	Overview|Sensors|Receiver|History
vor	--mode vor	Overview|Navigation|Receiver|History
ils	--mode ils	Overview|Navigation|Receiver|History
m17	--mode m17	Overview|M17|Receiver|History
cell	--mode cell	Overview|Cells|Receiver|History
cw	--mode cw	Overview|CW|Receiver|History
dstar	--mode dstar	Overview|D-STAR|Receiver|History
hfdl	--mode hfdl	Overview|Messages|Receiver|History
nxdn	--mode nxdn	Overview|NXDN|Receiver|History
dpmr	--mode dpmr	Overview|dPMR|Receiver|History
p25	--mode p25	Overview|P25|Receiver|History
gsmr	--mode gsmr	Overview|Cells|Receiver|History
tetra	--mode tetra	Overview|TETRA|Receiver|History
psk	--mode psk	Overview|PSK31|Receiver|History
js8	--mode js8	Overview|JS8Call|Receiver|History
specx	--mode specx	Overview|Explorer
specan	--mode specan	Overview|Analyser|Receiver|History
uplink	--mode uplink	Overview|Uplink|Receiver|History
ale	--mode ale	Overview|ALE|Receiver|History
astro	--mode astro	Overview|Astronomy|Receiver|History
ble	--mode ble	Overview|Devices|Receiver|History
btc	--mode btc	Overview|Devices|Receiver|History
zigbee	--mode zigbee	Overview|Zigbee|Receiver|History
thread	--mode thread	Overview|Thread|Receiver|History
xlink	--mode wfbng	Overview|Links|Receiver|History
rclink	--mode reticulum	Overview|Links|Receiver|History
wisun	--mode wisun	Overview|Wi-SUN|Receiver|History
zwave	--mode zwave	Overview|Z-Wave|Receiver|History
eczas	--mode eczas	Overview|e-Czas|Receiver|History
fpv	--mode fpv	Overview|FPV|Receiver|History
wmbus	--mode wmbus	Overview|Meters|Receiver|History
tones	--mode tones	Overview|Tones|Receiver|History
sarsat	--mode sarsat	Overview|Beacons|Receiver|History
argos	--mode argos	Overview|Argos|Receiver|History
fy4lrit	--mode fy4lrit	Overview|Products|Receiver|History
fy4ahrit	--mode fy4ahrit	Overview|Products|Receiver|History
fy2svissr	--mode fy2svissr	Overview|Products|Receiver|History
pactor	--mode pactor	Overview|PACTOR-I|Receiver|History
pactor2	--mode pactor2	Overview|PACTOR-II|Receiver|History
pactor3	--mode pactor3	Overview|PACTOR-III|Receiver|History
pactor4	--mode pactor4	Overview|PACTOR-IV|Receiver|History
esubghz	--mode esubghz	Overview|Flipper chat|Receiver|History
roshf	--mode roshf	Overview|ROS|Receiver|History
ssdv	--mode ssdv	Overview|SSDV|Receiver|History
ebicab	--mode ebicab	Overview|Balise|Receiver|History
cmmb	--mode cmmb	Overview|CMMB
rpr	--mode rpr	Overview|Robust Packet|Receiver|History
cats	--mode cats	Overview|CATS|Receiver|History
mobitex	--mode mobitex	Overview|MOBITEX|Receiver|History
sidewalk	--mode sidewalk	Overview|Sidewalk|Receiver|History
dvbnip	--mode dvbnip	Overview|DVB-NIP|Receiver|History
auracast	--mode auracast	Overview|Auracast|Receiver|History
lrfhss	--mode lrfhss	Overview|LR-FHSS|Receiver|History
crossfire	--mode crossfire	Overview|Crossfire|Receiver|History
whart	--mode whart	Overview|WirelessHART|Receiver|History
inmsat	--mode inmsat	Overview|Inmarsat|Receiver|History
nrf24	--mode nrf24	Overview|nRF24|Receiver|History
atis	--mode atis	Overview|ATIS|Receiver|History
umts	--mode umts	Cells|Receiver|History
cdma2000	--mode cdma2000	Cells|Receiver|History
tdscdma	--mode tdscdma	Cells|Receiver|History
selcal	--mode selcal	Overview|SELCAL|Receiver|History
sensors	--mode sensors	Overview|Sensors|Receiver|History
sferics	--mode sferics	Overview|Sferics|Receiver|History
qrss	--mode qrss	Overview|Messages|Receiver|History
dfcw	--mode dfcw	Overview|Messages|Receiver|History
fsk441	--mode fsk441	Overview|Messages|Receiver|History
jt6m	--mode jt6m	Overview|Messages|Receiver|History
iscat	--mode iscat	Overview|Messages|Receiver|History
pi4	--mode pi4	Overview|Messages|Receiver|History
throb	--mode throb	Overview|Messages|Receiver|History
supersid	--mode supersid	Overview|Stations|Receiver|History
riometer	--mode riometer	Overview|Absorption|Receiver|History
pulsar	--mode pulsar	Overview|Pulsar|Receiver|History
gk2alrit	--mode gk2alrit	Overview|Products|Receiver|History
gk2ahrit	--mode gk2ahrit	Overview|Products|Receiver|History
noaaapt	--mode noaaapt	Overview|Picture|Receiver|History
noaahrpt	--mode noaahrpt	Overview|Picture|Receiver|History
noaagac	--mode noaagac	Overview|Picture|Receiver|History
noaadsb	--mode noaadsb	Overview|Picture|Receiver|History
meteorhrpt	--mode meteorhrpt	Overview|Picture|Receiver|History
elektrordas	--mode elektrordas	Overview|Picture|Receiver|History
arktikardas	--mode arktikardas	Overview|Picture|Receiver|History
arktikaggak	--mode arktikaggak	Overview|Picture|Receiver|History
awsl	--mode awsl	Overview|Picture|Receiver|History
goesgrb	--mode goesgrb	Overview|Frames|Receiver|History
goesgvar	--mode goesgvar	Overview|Frames|Receiver|History
goescda	--mode goescda	Overview|Frames|Receiver|History
goesmdl	--mode goesmdl	Overview|Frames|Receiver|History
gk2auhrit	--mode gk2auhrit	Overview|Frames|Receiver|History
gk2acdas	--mode gk2acdas	Overview|Frames|Receiver|History
sband	--mode sband	Overview|Frames|Receiver|History
geoscan	--mode geoscan	Overview|Frames|Receiver|History
lucky7	--mode lucky7	Overview|Frames|Receiver|History
spino	--mode spino	Overview|Frames|Receiver|History
erminaz	--mode erminaz	Overview|Frames|Receiver|History
fy3ahrpt	--mode fy3ahrpt	Overview|Picture|Receiver|History
fy3mpt	--mode fy3mpt	Overview|Picture|Receiver|History
pskd	--mode pskd	Overview|PSK|Receiver|History
sigfox	--mode sigfox	Overview|Sigfox|Receiver|History
mt63	--mode mt63	Overview|MT63|Receiver|History
fsq	--mode fsq	Overview|FSQ|Receiver|History
ifkp	--mode ifkp	Overview|IFKP|Receiver|History
cquam	--mode cquam	Overview|C-QUAM|Receiver|History
ardop	--mode ardop	Overview|ARDOP|Receiver|History
mscatter	--mode mscatter	Overview|Meteors|Receiver|History
goesdcs	--mode goesdcs	Overview|Platforms|Receiver|History
hrdcp	--mode hrdcp	Overview|Platforms|Receiver|History
modeac	--mode modeac	Overview|Replies|Receiver|History
sbas	--mode sbas	Overview|SBAS|Receiver|History
asterix	--mode asterix	Overview|Surveillance|Receiver|History
bletracker	--mode bletracker	Overview|Trackers|Receiver|History
satbeacon	--mode satbeacon	Overview|Beacon|Receiver|History
nbiot	--mode nbiot	Overview|NB-IoT|Receiver|History
codar	--mode codar	Overview|Radar|Receiver|History
wb	--mode wb	Overview|Workbench|Receiver|History
datawell	--mode datawell	Overview|Buoy|Receiver|History
same	--mode same	Overview|Alerts|Receiver|History
ant	--mode ant	Overview|Sensors|Receiver|History
dect	--mode dect	Overview|Bases|Receiver|History
multitone	--mode multitone	Overview|Multitone|Receiver|History
iono	--mode iono	Overview|Ionogram|Receiver|History
qo100	--mode qo100	Overview|QO-100|Receiver|History
wifi	--mode wifi	Overview|Networks|Receiver|History
general	--mode general	Overview|Listen|Receiver|History
time	--mode time	Overview|Time|Receiver|History
rid	--mode rid	Overview|Drones|Receiver|History
meteor	--mode meteor	Overview|Picture|Receiver|History
nr	--mode nr	Overview|NR cells|Receiver|History
cubesat	--mode cubesat	Overview|Frames|Receiver|History
globalstar	--mode globalstar	Overview|Activity|Receiver|History
vdes	--mode vdes	Overview|Messages|Receiver|History
flarm	--mode flarm	Overview|Aircraft|Receiver|History
p3i	--mode p3i	Overview|Aircraft|Receiver|History
adsl	--mode adsl	Overview|Aircraft|Receiver|History
hfbeacon	--mode hfbeacon	Overview|Beacons|Receiver|History
dji	--mode dji	Overview|Signals|Receiver|History
loraraw	--mode loraraw	Overview|LoRa|Receiver|History
goes	--mode goes	Overview|Products|Receiver|History
hrpt	--mode hrpt	Overview|Picture|Receiver|History"

JOBLIST="$OUT/jobs.txt"
: > "$JOBLIST"
for size in $SIZES; do
    while IFS=$'\t' read -r id args tabs; do
        [ -n "${MODES:-}" ] && ! echo " $MODES " | grep -q " $id " && continue
        IFS='|' read -r -a tl <<< "$tabs"
        [ "${UILEVEL:-advanced}" = simple ] && tl=("${tl[0]}")   # the Simple view has no tabs: one run per mode
        [ "${QUICK:-0}" = 1 ] && tl=("${tl[@]:0:3}")   # quick: the overview, the main tab and the next one
        for t in "${tl[@]}"; do printf '%s\t%s\t%s\t%s\n' "$size" "$id" "$args" "$t" >> "$JOBLIST"; done
    done <<< "$MODELIST"
done
TOTAL=$(wc -l < "$JOBLIST" | tr -d ' ')
echo "layout check: $TOTAL runs, $JOBS at a time, reports in $OUT"

worker() {   # worker n: every JOBS-th line of the job list, with its own copy of the app (its own settings)
    local n="$1" name="onair_layout_$1" i=0
    cp "$APP" "$OUT/bin/$name"
    while IFS=$'\t' read -r size id args tab; do
        i=$((i + 1))
        [ $(((i - 1) % JOBS)) -eq "$n" ] || continue
        local wh="${size%@*}" sc="${size#*@}"
        local tag="${wh}@${sc}_${id}_${tab// /-}"
        local rep="$OUT/reports/$tag.txt"
        [ -s "$rep" ] && continue
        [ "$(uname)" = Darwin ] && defaults delete "$name" >/dev/null 2>&1
        rm -rf "$OUT/home$n"; mkdir -p "$OUT/home$n"
        local extra=(DECT2_LAYOUT_EXIT=1)
        [ "${SHOTS:-0}" = 1 ] && extra=(DECT2_LAYOUT_AT=1000)   # the report at frame 390, the screenshot at 400
        # shellcheck disable=SC2086
        env HOME="$( [ "$(uname)" = Darwin ] && echo "$HOME" || echo "$OUT/home$n")" XDG_CONFIG_HOME="$OUT/home$n" \
            DECT2_SIMPLEMENUS="${SIMPLEMENUS:-0}" DECT2_UILEVEL="${UILEVEL:-advanced}" DECT2_WINSIZE="$wh" DECT2_UISCALE="$sc" DECT2_LAYOUT_REPORT="$rep" DECT2_LAYOUT_TAG="$tag" "${extra[@]}" \
            perl -e 'alarm shift; exec @ARGV' 90 "$OUT/bin/$name" --hidden --mute $args --tab "$tab" ${VARIANT:+--variant $VARIANT} ${CLASSIC:+--classic} $START --shot "$OUT/shots/$tag.png" \
            > "$OUT/reports/$tag.log" 2>&1
        [ -s "$rep" ] || echo "no report: $tag (see $OUT/reports/$tag.log)" >&2
    done < "$JOBLIST"
    [ "$(uname)" = Darwin ] && defaults delete "$name" >/dev/null 2>&1
    rm -f "$OUT/bin/$name"; rm -rf "$OUT/home$n"
}
for ((n = 0; n < JOBS; n++)); do worker "$n" & done
wait

python3 - "$OUT" <<'EOF'
import sys, os, re, collections
out = sys.argv[1]
runs = collections.defaultdict(int); kinds = collections.defaultdict(collections.Counter); uniq = collections.defaultdict(dict); missing = 0
allf = collections.OrderedDict()
for fn in sorted(os.listdir(os.path.join(out, "reports"))):
    if not fn.endswith(".txt"): continue
    lines = open(os.path.join(out, "reports", fn), errors="replace").read().splitlines()
    if any("; missing tab " in l for l in lines if l.startswith("# tabs")): missing += 1; continue
    size = fn.split("_")[0]
    runs[size] += 1
    for l in lines:
        if l.startswith("#") or not l.strip(): continue
        f = l.split("\t")
        if len(f) < 5: continue
        key = "\t".join([f[0], f[1], re.sub(r"\d", "#", f[2]), re.sub(r"\d", "#", f[3])])
        if key not in uniq[size]: uniq[size][key] = fn; kinds[size][f[0]] += 1
        e = allf.setdefault(key, {"line": l, "sizes": set(), "runs": 0, "first": fn})
        e["sizes"].add(size); e["runs"] += 1
with open(os.path.join(out, "summary.txt"), "w") as s:
    s.write("size@scale        runs  unique  OVERLAP  CUT  SQUASH\n")
    tot = collections.Counter()
    for size in sorted(runs, key=lambda x: (float(x.split("@")[1]), x)):
        k = kinds[size]
        s.write("%-16s %5d  %6d  %7d  %3d  %6d\n" % (size, runs[size], len(uniq[size]), k["OVERLAP"], k["CUT"], k["SQUASH"]))
    s.write("(%d runs skipped: the mode has no such tab)\n\n" % missing)
    s.write("all unique findings (runs, sizes, first report):\n")
    for key, e in sorted(allf.items(), key=lambda kv: (-len(kv[1]["sizes"]), kv[0])):
        s.write("%4d  %-40s  %s\n      %s\n" % (e["runs"], ",".join(sorted(e["sizes"])), e["first"], e["line"]))
print(open(os.path.join(out, "summary.txt")).read().split("all unique")[0])
print("full list:", os.path.join(out, "summary.txt"))
EOF
