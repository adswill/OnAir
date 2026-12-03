// LilyGO T-Embed CC1101 (Plus) pins. Source: LilyGO public repository Xinyuan-LilyGO/T-Embed-CC1101, README "Pins" section (pin numbers are facts).
// Licence: GPL-3.0-or-later. GDO0 / GDO2 are inferred from the repository's BOARD_LORA_IO0 / BOARD_LORA_IO2 names. Untested on hardware.
#pragma once
#define ONAIR_BOARD_NAME "T-Embed CC1101"
#define ONAIR_HAS_CC1101 1
#define ONAIR_BOARD_PWR_EN 15   // BOARD_PWR_EN: high powers the radio modules
// the one SPI bus shared by the CC1101, the nRF24 module and the board's other SPI parts
#define PIN_SCK 11
#define PIN_MISO 10
#define PIN_MOSI 9
// nRF24L01 expansion module
#define PIN_CSN 44
#define PIN_CE 43
// CC1101
#define PIN_CC_CS 12
#define PIN_CC_GDO0 3
#define PIN_CC_GDO2 38
// antenna band switches (SW1, SW0): 315 MHz = 1,0 ; 434 MHz = 1,1 ; 868 / 915 MHz = 0,1
#define PIN_CC_SW1 47
#define PIN_CC_SW0 48
