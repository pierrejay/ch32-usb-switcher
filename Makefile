# ch32-usb-switcher - HID-controlled USB power pass-through switch (CH32X035).
#
# Most of the work is done by ch32fun's own build system: it derives its location
# from MAKEFILE_LIST, generates the startup glue and provides the flash targets.
# We only override the linker script and the toolchain prefix.
#
#   make            build usb_switcher.bin (ch32fun builds in place)
#   make flash      flash over the USB bootloader (hold BOOT while plugging in)
#   make cv_flash   flash with minichlink through a WCH-Link / tapioca probe
#   make host       build the host CLI in host/
#   make test       run the host-side descriptor checks (no hardware)
#   make clean      remove every build artefact

TARGET     := usb_switcher
TARGET_MCU := CH32X035

# ch32fun defaults to a riscv64-elf- prefix. Pick the first toolchain on PATH that
# can actually target this part, so the build works with whatever the machine has
# (a PlatformIO riscv-wch-elf, a distro riscv64-unknown-elf, ...). Override with
# `make PREFIX=...` if the guess is wrong.
DETECTED_PREFIX := $(shell \
	for p in riscv-wch-elf riscv-none-embed riscv-none-elf riscv64-unknown-elf \
		riscv64-elf riscv32-unknown-elf; do \
		command -v $$p-gcc >/dev/null 2>&1 || continue; \
		$$p-gcc -march=rv32imac -mabi=ilp32 -x c -c /dev/null -o /dev/null >/dev/null 2>&1 || continue; \
		printf '%s' $$p; break; \
	done)
ifneq ($(DETECTED_PREFIX),)
PREFIX ?= $(DETECTED_PREFIX)
endif

# Keep the SDK checkout clean: ch32fun.mk would otherwise generate its linker
# script inside sdk/ch32fun/ and leave the pinned submodule permanently dirty.
LINKER_SCRIPT := ldscript/Link_CH32X035.ld

WCHISP ?= wchisp

include sdk/ch32fun/ch32fun/ch32fun.mk

.PHONY: all flash host test clean-host clean-tests check-submodules

all: check-submodules build

check-submodules:
	@test -f sdk/ch32fun/ch32fun/ch32fun.c || { \
		echo "Missing sdk/ch32fun; run: git submodule update --init" >&2; exit 1; }
	@test -n "$(PREFIX)" || { \
		echo "No RISC-V toolchain found; set PREFIX=<prefix> (expects <prefix>-gcc)" >&2; exit 1; }

# The board has no debug header by default, so the USB bootloader is the normal
# path: plug it in while holding BOOT, then run this.
flash: $(TARGET).bin
	$(WCHISP) flash $(TARGET).bin

host:
	+$(MAKE) -C host

# Descriptor consistency checks. USB descriptors fail silently - a wrong length just
# means the device never enumerates - so this runs the numbers that have to be kept
# in sync by hand. No hardware and no cross toolchain needed.
test:
	+$(MAKE) -C tests

clean-host:
	+$(MAKE) -C host clean

clean-tests:
	+$(MAKE) -C tests clean

clean: cv_clean clean-host clean-tests
