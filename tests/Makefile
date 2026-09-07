# Host-side descriptor consistency checks. No hardware, no cross toolchain.
HOST_CC ?= cc
# -Wno-missing-braces: ch32fun's own idiom for the string descriptors initialises a
# flexible array member from a u"" literal, which clang flags but the cross gcc does not.
CFLAGS  ?= -std=gnu11 -Wall -Wextra -O1 -Wno-missing-braces

# stub/ shadows ch32fun.h; .. brings in usb_config.h and funconfig.h; extralibs
# brings in the real usb_defines.h with the HID item macros.
INCLUDES := -Istub -I.. -I../sdk/ch32fun/extralibs

.PHONY: all clean
all: run

descriptor_check: descriptor_check.c ../usb_config.h ../funconfig.h
	$(HOST_CC) $(CFLAGS) $(INCLUDES) $< -o $@

run: descriptor_check
	./descriptor_check

clean:
	rm -f descriptor_check
