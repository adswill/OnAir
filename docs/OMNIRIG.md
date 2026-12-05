# OmniRig and other CAT programs (TS-2000 on a serial port)

Programs that read the radio's frequency through OmniRig (CSVUserlist for HF, RRUK Scanner Linker for VHF/UHF, loggers) talk to a "rig" on a COM port. OnAir SDR can be that rig: it answers as a Kenwood TS-2000.

1. Install a virtual COM port pair (com0com or VSPE). Say it gives COM8 and COM9, joined to each other.
2. In OnAir, open Data feeds (the remote API section) and tick "CAT on a serial port (Kenwood TS-2000, for OmniRig)". Type COM8 as the port (on Linux or macOS a pty or /dev/ttyUSB0) and pick the baud rate (57600 by default; 9600, 19200, 38400 and 115200 also work). It is off by default.
3. In OmniRig, set Rig 1 to "TS-2000", port COM9, the same baud rate, 8 data bits, no parity, 1 stop bit.

OnAir follows the other program (a new frequency or mode retunes the General receiver) and the program follows OnAir.

Commands answered: FA, FB (VFO B is only remembered), IF, MD (1 LSB, 2 USB, 3 CW, 4 FM, 5 AM, 7 CW-R; FSK is refused), ID (ID019), AI, PS, FR, FT (VFO A only). Everything else gets "?;". OnAir never transmits over this port.
