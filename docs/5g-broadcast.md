# 5G Broadcast (LTE-based FeMBMS), receive

What decodes now: the cell acquisition subframe (CAS) of a 5G Broadcast carrier, in the cell search library (`core/src/cell`, `LteSearchOpts::mbms`).

- The carrier is found by its PSS and SSS (15 kHz subcarriers, the central 6 resource blocks), which gives the physical cell id, the frame timing and the carrier offset.
- The PBCH is decoded with the LTE coding (tail-biting convolutional code, rate matching, 16-bit CRC with the antenna-port mask) and read as a MasterInformationBlock-MBMS: the carrier bandwidth code (3, 5, 6, 15, 25, 50, 75 or 100 resource blocks) and the system frame number.
- The test signal generator (`LteGenCfg::mbmsBwIdx`) builds such a subframe; `tests/cell/test_cell_mbms.cpp` checks cell id, bandwidth and frame number at several noise levels and carrier offsets. Simulated signals only: no recording of a real transmitter has been run through it.

What does not decode: the PMCH (the broadcast data with 1.25 kHz or 0.37 kHz subcarriers), the system information of the carrier, and there is no mode row yet (the numbers are not allocated).

The MIB-MBMS bit layout (3 bits bandwidth, 8 bits frame number, 13 spare) is taken from TS 36.331 as remembered and has not been checked against a real transmission.
