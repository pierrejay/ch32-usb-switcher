// Host-side stub. usb_config.h pulls in ch32fun.h only for the fixed-width integer
// types, so the descriptor tables can be compiled and checked on a PC.
#pragma once
#include <stdint.h>

// usb_config.h places the string descriptors with __attribute__((section(".rodata"))),
// which a mach-o target rejects (it wants "segment,section"). The placement is
// irrelevant when the tables are only being inspected, so drop every attribute for
// the host build. Defined AFTER <stdint.h> so system headers are untouched.
#define __attribute__(x)
