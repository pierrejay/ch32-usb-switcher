// funconfig.h - ch32fun build configuration.
#ifndef _FUNCONFIG_H
#define _FUNCONFIG_H

#define FUNCONF_USE_HSI            1
#define FUNCONF_USE_HSE            0
#define FUNCONF_SYSTEM_CORE_CLOCK  48000000
#define FUNCONF_ENABLE_HPE         1   // hardware interrupt prologue/epilogue: good on x035

// Set to 1 if the CH32X035 is run directly from 5 V. It changes the USB and PD front-end
// configuration, so it must match the board or the device will not enumerate reliably.
#define FUNCONF_USE_5V_VDD         0

// No debug output: this firmware has no console, and SDI printf would cost code space
// and stall the main loop if no debugger is attached.
#define FUNCONF_USE_DEBUGPRINTF    0
#define FUNCONF_USE_UARTPRINTF     0
#define FUNCONF_USE_USBPRINTF      0
#define FUNCONF_NULL_PRINTF        1
#define FUNCONF_DEBUG_HARDFAULT    0

#endif
