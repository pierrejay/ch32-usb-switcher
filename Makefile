# ch32-usb-switcher - HID-controlled USB power pass-through switch (CH32X035).
#
#   make                       build the reference board firmware
#   make BOARD=weact           build for a WeAct CH32X035 dev board
#   make flash                 flash over the USB bootloader (hold BOOT while plugging in)
#   make BOARD=weact flash
#   make host                  build the host CLI in host/
#   make test                  run the host-side descriptor checks (no hardware)
#   make clean                 remove every build artefact
#
# Board options:
#   BOARD=reference  (default)  the switcher PCB: 5 V supply, load switch on PA4
#   BOARD=weact                 WeAct CH32X035 dev board: 3.3 V, PB12 (on-board LED)
#   PREFIX=<prefix>             override RISC-V toolchain auto-detection
#   EXTRA_CPPFLAGS=<flags>      extra defines for a one-off board
#
# This does NOT use ch32fun.mk's build rules. That file is written for single-file
# examples: TARGET is both the output name and the source basename, so it cannot produce
# one artefact per board. Getting that wrong here is not cosmetic - flashing the 3.3 V
# build onto the 5 V board drives D+/D- out of spec - so every artefact carries its board
# name and lives in its own directory. The ch32fun submodule is still the source of the
# SDK; only the recipes below are ours.

PROJECT := usb-switcher
BOARD   ?= reference

ifeq ($(BOARD),reference)
BOARD_CPPFLAGS := -DSWITCH_PIN=PA4 -DFUNCONF_USE_5V_VDD=1
else ifeq ($(BOARD),weact)
BOARD_CPPFLAGS := -DSWITCH_PIN=PB12 -DFUNCONF_USE_5V_VDD=0
else
$(error Unknown BOARD '$(BOARD)'; expected one of: reference weact)
endif

CH32FUN       := sdk/ch32fun/ch32fun
LINKER_SCRIPT := ldscript/Link_CH32X035.ld
BUILD_DIR     := build/$(BOARD)
TARGET        := $(BUILD_DIR)/$(PROJECT)-$(BOARD)

# rv32imac rather than the probe's rv32imacxw: xw is a WCH-specific extension that only
# their toolchain accepts, and this firmware is nowhere near the flash budget. Keeping the
# base ISA means any RISC-V toolchain can build it.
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
WCHISP  ?= wchisp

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

.PHONY: all firmware flash host test clean clean-host clean-tests check-tools check-submodules

all: firmware

firmware: $(TARGET).bin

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

# Plug the board in while holding BOOT, then run this.
flash: $(TARGET).bin
	$(WCHISP) flash $(TARGET).bin

host:
	+$(MAKE) -C host

# Descriptor consistency checks. USB descriptors fail silently - a wrong length just
# means the device never enumerates - so this runs the numbers that have to be kept in
# sync by hand. No hardware and no cross toolchain needed.
test:
	+$(MAKE) -C tests

clean-host:
	+$(MAKE) -C host clean

clean-tests:
	+$(MAKE) -C tests clean

clean: clean-host clean-tests
	rm -rf build

-include $(DEPS)
