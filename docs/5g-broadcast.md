# 5G Broadcast (LTE-based FeMBMS), receive

What decodes now: the cell acquisition subframe (CAS) of a 5G Broadcast carrier, in the cell search library (`core/src/cell`, `LteSearchOpts::mbms`).

- The carrier is found by its PSS and SSS (15 kHz subcarriers, the central 6 resource blocks), which gives the physical cell id, the frame timing and the carrier offset.
- The PBCH is decoded with the LTE coding (tail-biting convolutional code, rate matching, 16-bit CRC with the antenna-port mask) and read as a MasterInformationBlock-MBMS: the carrier bandwidth code (3, 5, 6, 15, 25, 50, 75 or 100 resource blocks) and the system frame number.
- The test signal generator (`LteGenCfg::mbmsBwIdx`) builds such a subframe; `tests/cell/test_cell_mbms.cpp` checks cell id, bandwidth and frame number at several noise levels and carrier offsets. Simulated signals only: no recording of a real transmitter has been run through it.

What does not decode: the PMCH (the broadcast data with 1.25 kHz or 0.37 kHz subcarriers), the system information of the carrier.

## How to use it

It is part of the Cell towers mode (no mode of its own): open Cell towers, tick **Also look for 5G Broadcast (FeMBMS)** in the band bar (off by default; ordinary LTE results are unchanged), and scan or tune to the carrier as for LTE. Each block is then searched a second time for a CAS. Carriers found are listed in the same table with the operator column "5G Broadcast": cell ID (PCI column), frequency, bandwidth in MHz (from the resource block code: 6 = 1.4, 15 = 3, 25 = 5, 50 = 10, 75 = 15, 100 = 20), RSRP and SNR; the detail line below adds the SFN. The export saves them with mode "5G Broadcast". They have no EARFCN band guess beyond the LTE raster and no system information.

The MIB-MBMS bit layout (3 bits bandwidth, 8 bits frame number, 13 spare) is taken from TS 36.331 as remembered and has not been checked against a real transmission.
