// funconfig.h - ch32fun build configuration.
#ifndef _FUNCONFIG_H
#define _FUNCONFIG_H

#define FUNCONF_USE_HSI            1
#define FUNCONF_USE_HSE            0
#define FUNCONF_SYSTEM_CORE_CLOCK  48000000
#define FUNCONF_ENABLE_HPE         1   // hardware interrupt prologue/epilogue: good on x035

// Set to 1 if the CH32X035 runs directly from 5 V rather than 3.3 V. This changes the
// USB transceiver configuration (see usb_apply_5v_phy() in usb_switcher.c) and MUST
// match the board: at 5 V with the 3.3 V settings, D+/D- are driven out of spec.
// Guarded so it can also be set from the command line:
//     make EXTRA_CFLAGS=-DFUNCONF_USE_5V_VDD=1
#ifndef FUNCONF_USE_5V_VDD
#define FUNCONF_USE_5V_VDD         0
#endif

// No debug output: this firmware has no console, and SDI printf would cost code space
// and stall the main loop if no debugger is attached.
#define FUNCONF_USE_DEBUGPRINTF    0
#define FUNCONF_USE_UARTPRINTF     0
#define FUNCONF_USE_USBPRINTF      0
#define FUNCONF_NULL_PRINTF        1
#define FUNCONF_DEBUG_HARDFAULT    0

#endif
