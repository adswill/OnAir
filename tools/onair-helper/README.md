# OnAir helper

A small program that runs on your computer and lets the OnAir web page
(https://online.on-air.dev) reach network radios and other network services.
A web page cannot open raw TCP or UDP connections by itself, so the page talks
to this helper over a WebSocket, and the helper makes the connection for it.

## What it allows

- It listens on **127.0.0.1 only**. Other computers on your network cannot reach it.
- It accepts a connection only from these pages:
  - `https://online.on-air.dev`
  - `https://test.on-air.dev`
  - `http://localhost` and `http://localhost:<port>` (your own development copy)
- Any other page, or a request without a page origin, gets `403 Forbidden`.
- It opens the network connections that the page asks for. Nothing else.

## Download and run

1. Download the file for your system from the build artifacts (`onair-helper-linux`,
   `onair-helper-macos` or `onair-helper-windows`).
2. Run it from a terminal:

       ./onair-helper            # listens on port 8765
       ./onair-helper 9000       # or pick another port

   On Windows run `onair-helper.exe` the same way.
3. Leave the window open while you use the web page. Press Ctrl+C to stop it.

The helper prints each connection it opens and each one it refuses.

## Build it yourself

    cmake -S tools/onair-helper -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build

## Licence

The helper is built from Emscripten's `websocket_to_posix_proxy` (MIT or NCSA,
see `LICENSE.emscripten`), changed for OnAir. OnAir is GPL-3.0-or-later.
