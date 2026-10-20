// funconfig.h - ch32fun build configuration.
#ifndef _FUNCONFIG_H
#define _FUNCONFIG_H

#define FUNCONF_USE_HSI            1
#define FUNCONF_USE_HSE            0
#define FUNCONF_SYSTEM_CORE_CLOCK  48000000
#define FUNCONF_ENABLE_HPE         1   // hardware interrupt prologue/epilogue: good on x035

// The MCU runs straight from VBUS (5 V). fsusb reads this through FUSB_VDD_5V, but on
// the x035 it has no effect: see usb_apply_5v_phy() in usb_switcher.c.
#define FUNCONF_USE_5V_VDD         1

// No debug output: this firmware has no console, and SDI printf would cost code space
// and stall the main loop if no debugger is attached.
#define FUNCONF_USE_DEBUGPRINTF    0
#define FUNCONF_USE_UARTPRINTF     0
#define FUNCONF_USE_USBPRINTF      0
#define FUNCONF_NULL_PRINTF        1
#define FUNCONF_DEBUG_HARDFAULT    0

#endif
