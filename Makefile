# ch32-usb-switcher - HID-controlled USB power pass-through switch (CH32X035).
#
# Run `make help` for the menu.
#
# This does NOT use ch32fun.mk's build rules; the ch32fun submodule is the source of the
# SDK, only the recipes below are ours.

PROJECT := usb-switcher
FLASHER ?= wchisp
# Serial prefix of the board userflash should reboot, when several are plugged in.
SERIAL  ?=

CH32FUN        := sdk/ch32fun/ch32fun
MINICHLINK_DIR := sdk/ch32fun/minichlink
MINICHLINK     := $(MINICHLINK_DIR)/minichlink
LINKER_SCRIPT  := ldscript/Link_CH32X035.ld
BUILD_DIR      := build
TARGET         := $(BUILD_DIR)/$(PROJECT)

# ---- flashing back end ------------------------------------------------------
# Two independent routes to the chip, which is the point: when one is unavailable the
# other still works.
#   wchisp     - the CH32X035's own ROM USB bootloader. A blank chip boots straight
#                into it; a programmed one gets there via `usbswitch bootloader`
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
	$(EXTRA_CPPFLAGS)
LDFLAGS := $(CODEGEN_FLAGS) -static-libgcc -nostdlib \
	-T$(LINKER_SCRIPT) -Wl,--gc-sections -Wl,--print-memory-usage \
	-Wl,-Map=$(TARGET).map
LDLIBS := -lgcc

# usb_switcher.c pulls in fsusb.h, which #includes fsusb.c - so the USB stack is compiled
# as part of this translation unit and must not be listed separately.
OBJECTS := $(BUILD_DIR)/usb_switcher.o $(BUILD_DIR)/ch32fun.o
DEPS    := $(OBJECTS:.o=.d)

# Rebuild when the flags change, not only the sources: make cannot see that EXTRA_CPPFLAGS
# or PREFIX differ from the last run, and would otherwise keep a stale object.
FLAGS_STAMP := $(BUILD_DIR)/flags.stamp
FLAGS_NOW   := $(CC) $(CFLAGS) $(LDFLAGS)
$(shell mkdir -p $(BUILD_DIR); \
	[ "$$(cat $(FLAGS_STAMP) 2>/dev/null)" = '$(FLAGS_NOW)' ] || printf '%s' '$(FLAGS_NOW)' > $(FLAGS_STAMP))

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
	'  make test                 descriptors, HID and flash workflow; no hardware' \
	'  make minichlink           build the RVSWD host tool from the submodule' \
	'  make clean                remove everything make built' \
	'' \
	'FLASH' \
	'  make flash                first flash: a new chip boots straight into its ROM' \
	'                            USB bootloader, so just plug it in' \
	'  make userflash            every flash after that: the running firmware reboots' \
	'                            itself into the bootloader, then wchisp flashes it' \
	'' \
	'OPTIONS' \
	'  SERIAL=<prefix>           which board userflash reboots, if several are plugged in' \
	'  FLASHER=minichlink        flash through a WCH-Link on the SWD pads instead' \
	'  BOOTLOADER_TIMEOUT=$(BOOTLOADER_TIMEOUT)      seconds userflash waits for the bootloader' \
	'  PREFIX=<prefix>           override RISC-V toolchain auto-detection' \
	'  EXTRA_CPPFLAGS=<flags>    extra compiler defines' \
	'' \
	'CURRENT' \
	'  FLASHER  = $(FLASHER)' \
	'  PREFIX   = $(if $(PREFIX),$(PREFIX),<none found - pass PREFIX=>)' \
	'  firmware = $(TARGET).bin' \
	'  cli      = cli/usbswitch'

# ---- firmware ---------------------------------------------------------------
fw firmware: $(TARGET).bin

$(OBJECTS): | check-tools check-submodules

$(BUILD_DIR)/usb_switcher.o: usb_switcher.c $(FLAGS_STAMP)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/ch32fun.o: $(CH32FUN)/ch32fun.c $(FLAGS_STAMP)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Wno-unused-parameter -c $< -o $@

$(TARGET).elf: $(OBJECTS) $(LINKER_SCRIPT) $(FLAGS_STAMP)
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
# Number of WCH chips currently sitting in their ROM bootloader. wchisp flashes the first
# one it finds and has no notion of which board that is, so every wchisp flash below
# insists on exactly one. `wchisp probe` exits 0 whatever it finds, hence the parse; an
# output it does not recognise yields an empty count, which every check treats as a
# failure rather than as zero.
BOOTLOADER_COUNT = $(WCHISP) probe 2>&1 | sed -n 's/.*Found \([0-9][0-9]*\) USB device.*/\1/p' | head -1

flash: $(TARGET).bin $(FLASH_DEPS)
ifeq ($(FLASHER),wchisp)
	@n=$$($(BOOTLOADER_COUNT)); \
	if [ "$$n" = 1 ]; then exit 0; fi; \
	if [ -z "$$n" ]; then \
		echo "Could not read the output of '$(WCHISP) probe'." >&2; \
	elif [ "$$n" = 0 ]; then \
		echo "No board in its bootloader." >&2; \
		echo "  - a blank board enters it by itself: check the cable and hub" >&2; \
		echo "  - if it is running this firmware:  make userflash" >&2; \
		echo "  - if USB is dead:                  make FLASHER=minichlink flash" >&2; \
	else \
		echo "Expected exactly one board in its bootloader, found '$$n'." >&2; \
		echo "Unplug the others: wchisp cannot tell which one it would flash." >&2; \
	fi; \
	exit 1
endif
	$(FLASH_CMD)

# Reflash a board that is running and reachable over USB (it has no BOOT button): the
# firmware reboots itself into the ROM bootloader on command. Always wchisp, whatever
# FLASHER says - the whole point of this route is that it needs no probe.
#
# The board flashed must be the one that was asked to reboot, so:
#   - nothing may already be in a bootloader beforehand, or wchisp could pick that one;
#   - the reboot request must succeed (a wrong or ambiguous SERIAL stops here);
#   - exactly one bootloader must then appear.
# A board left in its bootloader by an interrupted flash is not reachable this way:
# with it as the only one plugged in, use `make flash`.
userflash: $(TARGET).bin cli
	@n=$$($(BOOTLOADER_COUNT)); \
	if [ -z "$$n" ]; then echo "Could not read the output of '$(WCHISP) probe'." >&2; exit 1; fi; \
	[ "$$n" = 0 ] || { \
		echo "A board is already in its bootloader ($$n found); userflash cannot tell it" >&2; \
		echo "apart from the one it reboots. Flash it with make flash, or unplug it." >&2; \
		exit 1; }
	@./cli/usbswitch bootloader $(if $(SERIAL),-s $(SERIAL))
	@$(MAKE) --no-print-directory wait-bootloader
	$(WCHISP) flash $(TARGET).bin

# Poll for the ROM bootloader instead of sleeping a fixed amount and hoping. Bounded:
# if it never appears, say so rather than hanging. Split out so it can be run on its own
# (and tested) without sending a reboot command.
wait-bootloader:
	@printf 'waiting for the ROM bootloader (up to %ss)' '$(BOOTLOADER_TIMEOUT)'
	@i=0; while [ $$i -lt $(BOOTLOADER_TIMEOUT) ]; do \
		n=$$($(BOOTLOADER_COUNT)); \
		if [ "$$n" = 1 ]; then echo " - found"; exit 0; fi; \
		if [ -n "$$n" ] && [ "$$n" -gt 1 ]; then \
			echo " - $$n found" >&2; \
			echo "Several boards in their bootloader; refusing to guess which to flash." >&2; \
			exit 1; fi; \
		printf '.'; sleep 1; i=$$((i+1)); \
	done; \
	echo " - timed out"; \
	echo "The board never entered its bootloader." >&2; \
	echo "  - go through the SWD pads: make FLASHER=minichlink flash" >&2; \
	exit 1

minichlink: $(MINICHLINK)

$(MINICHLINK): | check-submodules
	+$(MAKE) -C $(MINICHLINK_DIR) minichlink

# ---- host side --------------------------------------------------------------
cli:
	+$(MAKE) -C cli

# Host regression checks: descriptors, the firmware's actual HID callbacks, and the
# flash recipes with fake devices. No hardware or cross toolchain needed; Python 3
# runs the flash scenarios in a temporary directory.
test:
	+$(MAKE) -C tests

clean-cli:
	+$(MAKE) -C cli clean

clean-tests:
	+$(MAKE) -C tests clean

clean: clean-cli clean-tests
	rm -rf build

-include $(DEPS)
