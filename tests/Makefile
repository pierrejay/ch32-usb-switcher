# Host-side descriptor, HID callback and flashing workflow checks. No hardware.
HOST_CC ?= cc
PYTHON  ?= python3
# -Wno-missing-braces: ch32fun's own idiom for the string descriptors initialises a
# flexible array member from a u"" literal, which clang flags but the cross gcc does not.
CFLAGS  ?= -std=gnu11 -Wall -Wextra -O1 -Wno-missing-braces

# stub/ shadows ch32fun.h; .. brings in usb_config.h and funconfig.h; extralibs
# brings in the real usb_defines.h with the HID item macros.
INCLUDES := -Istub -I.. -I../sdk/ch32fun/extralibs

.PHONY: all run clean
all: run

descriptor_check: descriptor_check.c ../usb_config.h ../funconfig.h
	$(HOST_CC) $(CFLAGS) $(INCLUDES) $< -o $@

hid_check: hid_check.c ../usb_switcher.c ../usb_config.h ../funconfig.h \
	stub/ch32fun.h stub/fsusb.h ../sdk/ch32fun/extralibs/usb_defines.h
	$(HOST_CC) $(CFLAGS) $(INCLUDES) $< -o $@

run: descriptor_check hid_check
	./descriptor_check
	./hid_check
	$(PYTHON) flash_check.py --make "$(MAKE)"

clean:
	rm -f descriptor_check hid_check
