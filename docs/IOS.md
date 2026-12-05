# OnAir SDR for iPhone (4.8, unpublished)

A native SwiftUI app on the same receiver core as the desktop and Android apps. It is not on the App Store: you build it yourself and install it with Xcode.

## Build

1. `brew install xcodegen pkg-config ninja ffmpeg libusb hackrf` (FFmpeg, libusb and HackRF only provide headers; the app links stand-ins).
2. `ios/scripts/build_core.sh device` (or `simulator`) builds the core libraries into `ios/build/`.
3. `cd ios && xcodegen` creates `OnAir.xcodeproj`. Open it in Xcode.

## Install on your iPhone with a free Apple ID

1. Xcode > Settings > Accounts: add your Apple ID.
2. Select the OnAir target > Signing & Capabilities: tick "Automatically manage signing", pick your Personal Team. If the bundle id `io.github.adswill.onair` is taken, change it.
3. Connect the iPhone, enable Developer Mode (Settings > Privacy & Security), pick it as the run destination, press Run.
4. On the phone: Settings > General > VPN & Device Management > trust your developer certificate.

A free Apple ID signs the app for 7 days. After that it will not open until you press Run in Xcode again. At most 3 apps can be installed this way.

## What it does

Connect screen: test signal, rtl_tcp or SpyServer (host and port), FM or AM. Receiver screen: spectrum, waterfall, drag to tune, sound through the phone speaker or headphones (it keeps playing with the screen locked).

## Limits

- Network radios only: iOS has no USB host access for SDR dongles.
- No FFmpeg: TV and other video/audio-codec modes are not available. Only FM and AM so far.
- Tests: `xcodebuild test -project ios/OnAir.xcodeproj -scheme OnAir -destination 'platform=iOS Simulator,name=<an iPhone>'` starts the test signal and checks that a spectrum frame and FM audio arrive. CI runs it (`.github/workflows/ios.yml`).
