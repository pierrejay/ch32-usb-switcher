# ch32-usb-switcher - HID-controlled USB power pass-through switch (CH32X035).
#
# Run `make help` for the menu.
#
# This does NOT use ch32fun.mk's build rules. That file is written for single-file
# examples: TARGET is both the output name and the source basename, so it cannot produce
# one artefact per board. Getting that wrong here is not cosmetic - flashing the 3.3 V
# build onto the 5 V board drives D+/D- out of spec - so every artefact carries its board
# name and lives in its own directory. The ch32fun submodule is still the source of the
# SDK; only the recipes below are ours.

PROJECT := usb-switcher
BOARD   ?= reference
FLASHER ?= wchisp

# ---- board selection --------------------------------------------------------
ifeq ($(BOARD),reference)
BOARD_CPPFLAGS := -DSWITCH_PIN=PA4 -DFUNCONF_USE_5V_VDD=1
BOARD_DESC     := switcher PCB, 5 V, load switch on PA4
else ifeq ($(BOARD),weact)
BOARD_CPPFLAGS := -DSWITCH_PIN=PB12 -DFUNCONF_USE_5V_VDD=0
BOARD_DESC     := WeAct dev board, 3.3 V, PB12
else
$(error Unknown BOARD '$(BOARD)'; expected one of: reference weact)
endif

CH32FUN        := sdk/ch32fun/ch32fun
MINICHLINK_DIR := sdk/ch32fun/minichlink
MINICHLINK     := $(MINICHLINK_DIR)/minichlink
LINKER_SCRIPT  := ldscript/Link_CH32X035.ld
BUILD_DIR      := build/$(BOARD)
TARGET         := $(BUILD_DIR)/$(PROJECT)-$(BOARD)

# ---- flashing back end ------------------------------------------------------
# Two independent routes to the chip, which is the point: when one is unavailable the
# other still works.
#   wchisp     - the CH32X035's own ROM USB bootloader. Needs the board in ISP mode,
#                either by holding BOOT at power-up or via `usbswitch bootloader`
#                (see the userflash target). No probe, no wiring.
#   minichlink - through a WCH-Link / tapioca probe on the RVSWD pads. It talks to the
#                debug module, which does not care what the chip is currently running,
#                so this is the route that still works when USB does not.
WCHISP ?= wchisp
BOOTLOADER_TIMEOUT ?= 15

ifeq ($(FLASHER),wchisp)
FLASH_CMD  = $(WCHISP) flash $(TARGET).bin
FLASH_DEPS =
else ifeq ($(FLASHER),minichlink)
FLASH_CMD  = $(MINICHLINK) -w $(TARGET).bin flash -b
FLASH_DEPS = $(MINICHLINK)
else
$(error Unknown FLASHER '$(FLASHER)'; expected one of: wchisp minichlink)
endif

# ---- toolchain --------------------------------------------------------------
# rv32imac rather than the probe's rv32imacxw: xw is a WCH-specific extension that only
# their toolchain accepts, and this firmware is nowhere near the flash budget. Keeping
# the base ISA means any RISC-V toolchain can build it.
ARCH_FLAGS := -march=rv32imac -mabi=ilp32

DETECTED_PREFIX := $(shell \
	for p in riscv-wch-elf riscv-none-embed riscv-none-elf riscv64-unknown-elf \
		riscv64-elf riscv32-unknown-elf; do \
		command -v $$p-gcc >/dev/null 2>&1 || continue; \
		$$p-gcc $(ARCH_FLAGS) -x c -c /dev/null -o /dev/null >/dev/null 2>&1 || continue; \
		printf '%s' $$p; break; \
	done)
PREFIX ?= $(DETECTED_PREFIX)

CC      := $(PREFIX)-gcc
OBJCOPY := $(PREFIX)-objcopy
SIZE    := $(PREFIX)-size

CODEGEN_FLAGS := $(ARCH_FLAGS) -Os -g -flto -ffunction-sections -fdata-sections \
	-fmessage-length=0 -msmall-data-limit=8 -msave-restore -fsigned-char -fno-common
# -Wno-expansion-to-defined: extralibs/fsusb.c:84 uses `defined` inside a macro expansion.
# It is upstream code and fsusb.c is compiled as part of usb_switcher.c, so it cannot be
# given its own flags. Everything else is built at -Wall -Wextra with no warnings.
CFLAGS := $(CODEGEN_FLAGS) -std=gnu11 -Wall -Wextra -MMD -MP \
	-DCH32X035F8 -DCH32X03X -DCH32X03x -DCH32X035 \
	-I. -I$(CH32FUN) -I$(CH32FUN)/../extralibs \
	-Wno-expansion-to-defined \
	$(BOARD_CPPFLAGS) $(EXTRA_CPPFLAGS)
LDFLAGS := $(CODEGEN_FLAGS) -static-libgcc -nostdlib \
	-T$(LINKER_SCRIPT) -Wl,--gc-sections -Wl,--print-memory-usage \
	-Wl,-Map=$(TARGET).map
LDLIBS := -lgcc

# usb_switcher.c pulls in fsusb.h, which #includes fsusb.c - so the USB stack is compiled
# as part of this translation unit and must not be listed separately.
OBJECTS := $(BUILD_DIR)/usb_switcher.o $(BUILD_DIR)/ch32fun.o
DEPS    := $(OBJECTS:.o=.d)

.PHONY: all help fw firmware cli flash userflash minichlink test \
	clean clean-cli clean-tests check-tools check-submodules wait-bootloader

# `make` builds the whole deliverable - firmware AND the tool you drive it with.
# Anything less means `make clean && make` leaves you with a broken checkout.
all: fw cli

# ---- help -------------------------------------------------------------------
help:
	@printf '%s\n' \
	'ch32-usb-switcher - HID-controlled USB power switch (CH32X035)' \
	'' \
	'BUILD' \
	'  make                      firmware + CLI (everything)' \
	'  make fw                   firmware only    -> $(TARGET).bin' \
	'  make cli                  host tool only   -> cli/usbswitch' \
	'  make test                 descriptor checks, no hardware needed' \
	'  make minichlink           build the RVSWD host tool from the submodule' \
	'  make clean                remove everything make built' \
	'' \
	'FLASH' \
	'  make userflash            ask a RUNNING board to reboot into its bootloader,' \
	'                            then flash it. No button, no probe - the normal' \
	'                            route for the production dongle.' \
	'  make flash                flash a board already in ISP mode (BOOT held at' \
	'                            power-up), or via a probe if FLASHER=minichlink' \
	'' \
	'OPTIONS' \
	'  BOARD=reference           switcher PCB: 5 V, load switch on PA4   [default]' \
	'  BOARD=weact               WeAct dev board: 3.3 V, PB12 (on-board LED)' \
	'  FLASHER=wchisp            ROM USB bootloader over the USB cable    [default]' \
	'  FLASHER=minichlink        WCH-Link / tapioca probe on the RVSWD pads. Talks to' \
	'                            the debug module, so it works regardless of what the' \
	'                            chip is running or whether USB is alive at all.' \
	'  BOOTLOADER_TIMEOUT=$(BOOTLOADER_TIMEOUT)      seconds userflash waits for the bootloader' \
	'  PREFIX=<prefix>           override RISC-V toolchain auto-detection' \
	'  EXTRA_CPPFLAGS=<flags>    extra defines for a one-off board' \
	'' \
	'EXAMPLES' \
	'  make userflash                    production dongle: no button, no probe' \
	'  make BOARD=weact flash            dev board (hold BOOT while plugging in)' \
	'  make FLASHER=minichlink flash     recovery: straight through the RVSWD pads' \
	'' \
	'CURRENT' \
	'  BOARD    = $(BOARD)  ($(BOARD_DESC))' \
	'  FLASHER  = $(FLASHER)' \
	'  PREFIX   = $(if $(PREFIX),$(PREFIX),<none found - pass PREFIX=>)' \
	'  firmware = $(TARGET).bin' \
	'  cli      = cli/usbswitch'

# ---- firmware ---------------------------------------------------------------
fw firmware: $(TARGET).bin

$(OBJECTS): | check-tools check-submodules

$(BUILD_DIR)/usb_switcher.o: usb_switcher.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/ch32fun.o: $(CH32FUN)/ch32fun.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Wno-unused-parameter -c $< -o $@

$(TARGET).elf: $(OBJECTS) $(LINKER_SCRIPT)
	@mkdir -p $(@D)
	$(CC) $(OBJECTS) $(LDFLAGS) $(LDLIBS) -o $@
	$(SIZE) $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

check-tools:
	@test -n "$(PREFIX)" || { \
		echo "No RISC-V toolchain found; set PREFIX=<prefix> (expects <prefix>-gcc)" >&2; exit 1; }
	@command -v $(CC) >/dev/null 2>&1 || { echo "Missing $(CC)" >&2; exit 1; }

check-submodules:
	@test -f $(CH32FUN)/ch32fun.c || { \
		echo "Missing sdk/ch32fun; run: git submodule update --init" >&2; exit 1; }

# ---- flashing ---------------------------------------------------------------
flash: $(TARGET).bin $(FLASH_DEPS)
ifeq ($(FLASHER),wchisp)
	@$(WCHISP) info >/dev/null 2>&1 || { \
		echo "No board in ISP mode." >&2; \
		echo "  - plug it in while holding BOOT, or" >&2; \
		echo "  - if it is running this firmware:  make userflash" >&2; \
		echo "  - if USB is dead:                  make FLASHER=minichlink flash" >&2; \
		exit 1; }
endif
	$(FLASH_CMD)

# Reflash a board that is running and reachable over USB, with no BOOT button: the
# firmware reboots itself into the ROM bootloader on command. Always wchisp, whatever
# FLASHER says - the whole point of this route is that it needs no probe.
#
# The reboot request is allowed to fail: the board may already be sitting in its
# bootloader from an interrupted attempt, in which case the wait below finds it anyway.
userflash: $(TARGET).bin cli
	@-./cli/usbswitch bootloader
	@$(MAKE) --no-print-directory wait-bootloader
	$(WCHISP) flash $(TARGET).bin

# Poll for the ROM bootloader instead of sleeping a fixed amount and hoping. Bounded:
# if it never appears, say so and name the two ways out, rather than hanging.
# Split out so it can be run on its own (and tested) without sending a reboot command.
wait-bootloader:
	@printf 'waiting for the ROM bootloader (up to %ss)' '$(BOOTLOADER_TIMEOUT)'
	@i=0; while [ $$i -lt $(BOOTLOADER_TIMEOUT) ]; do \
		if $(WCHISP) info >/dev/null 2>&1; then echo " - found"; exit 0; fi; \
		printf '.'; sleep 1; i=$$((i+1)); \
	done; \
	echo " - timed out"; \
	echo "The board never entered its bootloader." >&2; \
	echo "  - plug it in while holding BOOT, then: make flash" >&2; \
	echo "  - or go through the probe:              make FLASHER=minichlink flash" >&2; \
	exit 1

minichlink: $(MINICHLINK)

$(MINICHLINK): | check-submodules
	+$(MAKE) -C $(MINICHLINK_DIR) minichlink

# ---- host side --------------------------------------------------------------
cli:
	+$(MAKE) -C cli

# Descriptor consistency checks. USB descriptors fail silently - a wrong length just
# means the device never enumerates - so this runs the numbers that have to be kept in
# sync by hand. No hardware and no cross toolchain needed.
test:
	+$(MAKE) -C tests

clean-cli:
	+$(MAKE) -C cli clean

clean-tests:
	+$(MAKE) -C tests clean

clean: clean-cli clean-tests
	rm -rf build

-include $(DEPS)
