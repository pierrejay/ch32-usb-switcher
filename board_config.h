// board_config.h - per-board wiring. Selected with `make BOARD=...`, which passes the
// overrides below as -D flags; the defaults here describe the reference board.
//
//   BOARD=reference  the switcher PCB    - 5 V supply, load switch enable on PA4
//   BOARD=weact      WeAct CH32X035 dev  - 3.3 V, PB12 (the on-board LED stands in
//                                          for the load switch)
//
// The supply voltage is NOT cosmetic: it selects the USB transceiver configuration
// (FUNCONF_USE_5V_VDD, see funconfig.h and usb_apply_5v_phy() in usb_switcher.c).
// Flashing a 3.3 V build onto a 5 V board drives D+/D- out of spec. That is why every
// artefact carries its board name - see the Makefile.
#pragma once

// Pin driving the load switch's enable input.
#ifndef SWITCH_PIN
#define SWITCH_PIN PA4
#endif

// Level that turns the downstream port ON.
//
// This must match the direction of the external pull-up on the enable line, because the
// two together are what make the board fail safe: out of reset the pin is high-Z, the
// pull-up wins, and the port is powered. With an active-LOW switch you would need a
// pull-DOWN to keep that property - otherwise a dead MCU leaves the port dark, and the
// power-on ordering in main() has to be inverted to match.
#ifndef SWITCH_ACTIVE_HIGH
#define SWITCH_ACTIVE_HIGH 1
#endif

#if SWITCH_ACTIVE_HIGH
#define SWITCH_LEVEL_ON  FUN_HIGH
#define SWITCH_LEVEL_OFF FUN_LOW
#else
#define SWITCH_LEVEL_ON  FUN_LOW
#define SWITCH_LEVEL_OFF FUN_HIGH
#endif
