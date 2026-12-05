# OnAir SDR on a Raspberry Pi: the ready image

A memory-card image with OnAir already installed. You flash it, plug an SDR into the Pi, start it, and the OnAir web page is on your home network. Nothing to install and no command line.

> Status: the image is built and the OnAir server in it is started and checked on a build machine (the real arm64 programs under emulation). **Not yet tried on a real Raspberry Pi with a real radio.** Please tell us how it goes.

## Which Pi

| Pi | Works for |
|---|---|
| Pi 5, Pi 4 (2 GB or more) | everything the Pi's CPU can carry: FM, DAB, airband, ADS-B, ham and data modes, one TV channel at a time at a reduced rate |
| Pi 3 | light modes only (FM, ADS-B, narrow data modes) |
| Zero 2 W | light modes only; one core is busy with the USB radio and Wi-Fi, so keep to FM, ADS-B and narrow modes. Needs a USB OTG adapter |
| Pi Zero (first model), Pi 1, Pi 2 | not supported (32-bit) |

DVB-T2 and the other heavy modes need far more CPU than a Pi has; use a computer for those. A radio on the Pi can also be shared to a stronger computer (`--share-rtltcp`, docs/headless-server.md). Use a good power supply: a USB radio draws up to 500 mA and a weak supply makes both misbehave.

## Flash it

1. Download `OnAir-<version>-raspberrypi-arm64.img.xz` (and its `.sha256` if you want to check it).
2. Open **Raspberry Pi Imager**, choose **Use custom** under the operating systems, pick the `.img.xz`, pick the card. (balenaEtcher works too: select the file and the card.)
3. In Imager press **Next** and **Edit settings** to set Wi-Fi, a user name and password and SSH if you want them. This is optional: OnAir has its own settings file, below. With balenaEtcher, skip this step.
4. Write, put the card in the Pi, plug in the radio, then power.

## First start

The first start takes a minute or two (the card is expanded to its full size). Then, on a computer or phone on the same network, open

    http://onair.local:8073/

The web page asks for a password. It is made at the first start and written, in plain text, to the file **onair-password.txt** on the card's drive (called `bootfs`: take the card out and open it on any computer, or read the file over SSH from `/boot/firmware/`). To choose your own, see below. Delete the file once you have saved the password.

The radio is found by itself; the receiver starts at once and comes back after a restart or when the radio is plugged in again. Radios ready out of the box: RTL-SDR (including the V3 and V4), HackRF, Airspy, bladeRF, LimeSDR, PlutoSDR, SDRplay RSPs need SDRplay's own API, which OnAir cannot ship; install it on the Pi as for any Linux, and a Pi with an SDRplay radio is then used as normal. The kernel's TV driver is kept off RTL-SDR dongles.

## Settings: onair-config.txt

On the card's `bootfs` drive there is a text file **onair-config.txt**. Edit it on any computer, put the card back, start the Pi. It is read at every start.

| Line | Meaning |
|---|---|
| `hostname=onair` | the name on the network: `http://<hostname>.local:<port>/` |
| `port=8073` | the port of the web page (1024 to 65535) |
| `password=` | your password for the web page, 8 characters or more. Empty: the made one is used. A password you change inside the web page is kept; a different value here replaces it at the next start |
| `wifi_ssid=`, `wifi_password=`, `wifi_country=` | Wi-Fi (empty: network cable). The country is the two-letter code, for example `GB`, `US`, `AE` |

If `onair.local` does not open: wait two minutes, check the Pi's lights, try the Pi's address from your router's device list (`http://192.168.x.y:8073/`), and on Windows without Bonjour use the address too.

## Security

* The web page is open to **your home network only**. Without HTTPS OnAir refuses everything that is not a private address, so the page cannot be reached from the internet even if a router forwards the port; do not forward it.
* The password protects the owner's page. Anybody on your Wi-Fi who can read the card or the file can read it too: change the password inside the page (Settings) and delete `onair-password.txt`.
* SSH is off unless you turn it on in Imager. If you turn it on, use a strong password or a key.
* The system is Raspberry Pi OS Lite. Update it as usual (`sudo apt update && sudo apt full-upgrade`) now and then. To update OnAir itself, install the new arm64 `.deb` of a release with `sudo apt install ./onair_<version>_arm64.deb`; your settings are kept.

## What is inside

Raspberry Pi OS Lite (64-bit), unchanged, with the OnAir `.deb` of the same release plus: the `onair-server` service (runs as the user `onair`, web page on `--web --web-lan`, receiver started by itself), avahi (`onair.local` and a `_http._tcp` announcement), the udev rules of the radios, and the small start-up script `/usr/local/sbin/onair-firstboot` that reads onair-config.txt. Raspberry Pi OS and its packages keep their own licences (see `/usr/share/doc/*/copyright` on the Pi); OnAir is GPL-3.0-or-later, its third-party parts are listed in THIRD_PARTY.md. The image is built by `.github/workflows/pi-image.yml` and `tools/package/build_pi_image.sh`.
