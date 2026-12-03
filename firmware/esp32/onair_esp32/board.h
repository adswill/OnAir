// Board selection for the OnAir ESP32 firmware. Pick one with a build flag (platformio.ini: -DONAIR_BOARD_T_EMBED_CC1101); the default is a bare
// ESP32 dev board with an nRF24L01 module wired as below. Licence: GPL-3.0-or-later.
#pragma once

#if defined(ONAIR_BOARD_T_EMBED_CC1101)
// LilyGO T-Embed CC1101 (Plus): ESP32-S3, CC1101 sub-GHz transceiver, nRF24L01 expansion module, one shared SPI bus.
// Pin numbers are facts from LilyGO's public T-Embed-CC1101 repository (README "Pins" section); no code is copied from it.
// The GDO0 / GDO2 numbers are the repository's BOARD_LORA_IO0 / BOARD_LORA_IO2 and the SW0 / SW1 antenna-band switches are as listed there.
// NOT TESTED ON HARDWARE: check them against LilyGO's schematic before trusting the CC1101 radio.
#include "board_t_embed_cc1101.h"
#else
// generic board: nRF24L01+ wiring (change to suit). Put 10 uF across the module's supply.
#define ONAIR_BOARD_NAME "OnAir ESP32 radio"
#define PIN_SCK 18
#define PIN_MISO 19
#define PIN_MOSI 23
#define PIN_CSN 5
#define PIN_CE 4
#endif
