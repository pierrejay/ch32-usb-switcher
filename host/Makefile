# Host CLI for the switcher. Needs hidapi:
#   macOS   brew install hidapi
#   Debian  apt install libhidapi-dev
#   Fedora  dnf install hidapi-devel
HOST_CC ?= cc
CFLAGS  ?= -std=gnu11 -Wall -Wextra -O2

# hidapi ships under a few pkg-config names depending on the platform and backend.
HIDAPI_PKG := $(firstword $(foreach p,hidapi hidapi-hidraw hidapi-libusb,\
	$(shell pkg-config --exists $(p) && echo $(p))))
ifeq ($(HIDAPI_PKG),)
$(error hidapi not found by pkg-config - install it, or pass HIDAPI_CFLAGS/HIDAPI_LIBS)
endif
HIDAPI_CFLAGS ?= $(shell pkg-config --cflags $(HIDAPI_PKG))
HIDAPI_LIBS   ?= $(shell pkg-config --libs $(HIDAPI_PKG))

.PHONY: all clean
all: usbswitch

usbswitch: usbswitch.c
	$(HOST_CC) $(CFLAGS) $(HIDAPI_CFLAGS) $< -o $@ $(HIDAPI_LIBS)

clean:
	rm -f usbswitch
