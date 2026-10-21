// descriptor_check.c - compile the real usb_config.h on the host and check that the
// hand-laid descriptor bytes are internally consistent.
//
// This exists because USB descriptors fail silently: a wrong wTotalLength or a stale
// bNumInterfaces does not break the build, it just makes the device refuse to
// enumerate, with no diagnostic anywhere. Every field checked here is one that has to
// be updated by hand whenever the descriptor set changes.
//
// Run with `make -C tests` (or `make test` from the project root). No hardware needed.
#include "usb_config.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void ok(int cond, const char *what, const char *detail)
{
	if (cond) return;
	printf("  FAIL  %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
	failures++;
}

static void okf(int cond, const char *what, int got, int want)
{
	char buf[128];
	snprintf(buf, sizeof buf, "got %d (0x%02x), expected %d (0x%02x)", got, got, want, want);
	ok(cond, what, cond ? NULL : buf);
}

// ---- USB descriptor set ----------------------------------------------------

#define DT_CONFIG    0x02
#define DT_INTERFACE 0x04
#define DT_ENDPOINT  0x05
#define DT_HID       0x21

// fsusb only enables an endpoint in hardware under `#if FUSB_EPn_MODE`, and every one of
// them defaults to 0. Declaring an endpoint in the config descriptor without also setting
// its FUSB_EPn_MODE gives an endpoint that exists on paper and not in silicon: the host
// polls it and gets no handshake at all, not even a NAK, and drops the device after a few
// timeouts. That is invisible until a client opens the device, so it does not show up as
// "fails to enumerate" - it shows up as a device that vanishes mid-session.
// (fsusb.h:375: USBFS_EP_RX = -1, USBFS_EP_TX = 1, USBFS_EP_RTX = 2. The "IN -1, OUT 1"
// comment at fsusb.h:419 is wrong - TX is the IN direction.)
#ifndef FUSB_EP1_MODE
#define FUSB_EP1_MODE 0
#endif
#ifndef FUSB_EP2_MODE
#define FUSB_EP2_MODE 0
#endif
#ifndef FUSB_EP3_MODE
#define FUSB_EP3_MODE 0
#endif
#ifndef FUSB_EP4_MODE
#define FUSB_EP4_MODE 0
#endif
#ifndef FUSB_EP5_MODE
#define FUSB_EP5_MODE 0
#endif
#ifndef FUSB_EP6_MODE
#define FUSB_EP6_MODE 0
#endif
#ifndef FUSB_EP7_MODE
#define FUSB_EP7_MODE 0
#endif
static const int ep_mode[8] = {
	0, FUSB_EP1_MODE, FUSB_EP2_MODE, FUSB_EP3_MODE,
	FUSB_EP4_MODE, FUSB_EP5_MODE, FUSB_EP6_MODE, FUSB_EP7_MODE,
};

static void check_endpoint_enabled(uint8_t addr)
{
	const int  n     = addr & 0x0f;
	const int  is_in = (addr & 0x80) != 0;
	char       what[96];

	snprintf(what, sizeof what, "endpoint %d (%s) has a FUSB_EP%d_MODE",
	         n, is_in ? "IN" : "OUT", n);

	if (n < 1 || n > 7) { ok(0, what, "endpoint number out of range"); return; }

	const int mode = ep_mode[n];
	if (mode == 0) {
		ok(0, what, "FUSB_EPn_MODE is 0 - the endpoint is declared but never enabled "
		            "in hardware; the host will time out on it and drop the device");
		return;
	}
	// 1 = TX (IN), -1 = RX (OUT), 2 = both.
	const int want = is_in ? 1 : -1;
	if (mode != want && mode != 2) {
		char detail[96];
		snprintf(detail, sizeof detail, "mode is %d, expected %d (or 2 for bidirectional)",
		         mode, want);
		ok(0, what, detail);
		return;
	}
	ok(1, what, NULL);
}

static void check_config_descriptor(void)
{
	const uint8_t *d = config_descriptor;
	const int total = (int)sizeof(config_descriptor);

	printf("config descriptor (%d bytes)\n", total);

	okf(d[0] == 9, "config bLength", d[0], 9);
	okf(d[1] == DT_CONFIG, "config bDescriptorType", d[1], DT_CONFIG);

	const int wTotalLength = d[2] | (d[3] << 8);
	okf(wTotalLength == total, "wTotalLength matches the actual array size",
	    wTotalLength, total);

	// Walk the chain by bLength: every descriptor must be non-empty and the walk
	// must land exactly on the end of the array.
	int off = 0, interfaces = 0, endpoints = 0, hids = 0, hid_off = -1;
	uint8_t ep_addr[16];
	while (off < total) {
		const int len = d[off];
		if (len == 0) { ok(0, "zero-length descriptor in the chain", NULL); return; }
		if (off + len > total) { ok(0, "descriptor runs past the end of the array", NULL); return; }
		switch (d[off + 1]) {
		case DT_INTERFACE: interfaces++; break;
		case DT_ENDPOINT:
			if (endpoints < (int)(sizeof ep_addr)) ep_addr[endpoints] = d[off + 2];
			endpoints++;
			break;
		case DT_HID:       hids++; if (hid_off < 0) hid_off = off; break;
		default: break;
		}
		off += len;
	}

	// Every endpoint we advertise must also be enabled in fsusb, or it is a black hole.
	for (int i = 0; i < endpoints && i < (int)(sizeof ep_addr); i++)
		check_endpoint_enabled(ep_addr[i]);
	okf(off == total, "bLength chain lands exactly on the end of the array", off, total);

	okf(interfaces == d[4], "bNumInterfaces matches the interface descriptors present",
	    d[4], interfaces);
	okf(interfaces == FUSB_HID_INTERFACES,
	    "interface count matches FUSB_HID_INTERFACES", interfaces, FUSB_HID_INTERFACES);
	okf(hids == interfaces, "one HID descriptor per interface", hids, interfaces);

	// FUSB_CONFIG_EPS counts EP0 as well, so it must be endpoints + 1. Undersizing it
	// means fsusb allocates too few endpoint buffers.
	okf(endpoints + 1 == FUSB_CONFIG_EPS,
	    "FUSB_CONFIG_EPS covers every declared endpoint plus EP0",
	    FUSB_CONFIG_EPS, endpoints + 1);

	// The interface's own bNumEndpoints must agree with what follows it.
	okf(d[9 + 4] == endpoints, "interface bNumEndpoints", d[9 + 4], endpoints);

	// The HID descriptor's wDescriptorLength must match the report descriptor we ship,
	// or the host reads a truncated / over-long report descriptor and gives up.
	ok(hid_off > 0, "a HID descriptor is present", NULL);
	if (hid_off > 0) {
		const int wDescriptorLength = d[hid_off + 7] | (d[hid_off + 8] << 8);
		okf(wDescriptorLength == (int)sizeof(SwitchRepDesc),
		    "HID wDescriptorLength matches sizeof(SwitchRepDesc)",
		    wDescriptorLength, (int)sizeof(SwitchRepDesc));
		okf(d[hid_off] == 9, "HID descriptor bLength", d[hid_off], 9);

		// descriptor_list serves the bare HID descriptor at a hardcoded offset for
		// hosts that ask for 0x2100. If the layout above it ever changes, that
		// constant silently starts pointing at the wrong bytes.
		for (unsigned i = 0; i < DESCRIPTOR_LIST_ENTRIES; i++) {
			if (descriptor_list[i].lIndexValue != 0x00002100) continue;
			ok(descriptor_list[i].addr == config_descriptor + hid_off,
			   "the 0x2100 descriptor_list entry points at the HID descriptor", NULL);
			okf(descriptor_list[i].length == 9, "0x2100 entry length",
			    descriptor_list[i].length, 9);
		}
	}
}

// The serial is the only descriptor built at run time (from the chip unique ID), so its
// header is written by hand rather than derived from a string literal like the others.
static void check_serial_descriptor(void)
{
	printf("serial descriptor (%d bytes, %d hex chars)\n",
	       (int)sizeof(serial_descriptor), SERIAL_HEX_CHARS);

	okf(serial_descriptor.bLength == sizeof(serial_descriptor),
	    "serial bLength matches the struct size",
	    serial_descriptor.bLength, (int)sizeof(serial_descriptor));
	okf(serial_descriptor.bDescriptorType == 0x03, "serial bDescriptorType is STRING",
	    serial_descriptor.bDescriptorType, 0x03);
	okf((int)sizeof(serial_descriptor) == 2 + 2 * SERIAL_HEX_CHARS,
	    "serial size is a 2-byte header plus UTF-16 characters",
	    (int)sizeof(serial_descriptor), 2 + 2 * SERIAL_HEX_CHARS);

	// descriptor_list stores lengths in a uint8_t, so an over-long serial would be
	// truncated silently and the host would read a malformed string descriptor.
	ok((int)sizeof(serial_descriptor) <= 255,
	   "serial descriptor fits the uint8_t length field of descriptor_list", NULL);

	int found = 0;
	for (unsigned i = 0; i < DESCRIPTOR_LIST_ENTRIES; i++) {
		if (descriptor_list[i].lIndexValue != 0x04090303) continue;
		found = 1;
		ok(descriptor_list[i].addr == (const uint8_t *)&serial_descriptor,
		   "the serial descriptor_list entry points at the run-time buffer", NULL);
		okf(descriptor_list[i].length == sizeof(serial_descriptor),
		    "serial descriptor_list length",
		    descriptor_list[i].length, (int)sizeof(serial_descriptor));
	}
	ok(found, "descriptor_list has a serial-string entry (0x04090303)", NULL);
}

static void check_device_descriptor(void)
{
	printf("device descriptor (%d bytes)\n", (int)sizeof(device_descriptor));
	okf(device_descriptor[0] == 18, "device bLength", device_descriptor[0], 18);
	okf((int)sizeof(device_descriptor) == 18, "device descriptor array size",
	    (int)sizeof(device_descriptor), 18);
	okf(device_descriptor[1] == 0x01, "device bDescriptorType", device_descriptor[1], 0x01);
}

// ---- HID report descriptor -------------------------------------------------
// Short-item format: bits 1:0 = size, 3:2 = type, 7:4 = tag.

static void check_report_descriptor(void)
{
	const uint8_t *d = SwitchRepDesc;
	const int total = (int)sizeof(SwitchRepDesc);
	int off = 0, depth = 0, features = 0;
	int report_size = -1, report_count = -1, usage_page = -1, top_collection = -1;

	// Collected per declared report so the checks below do not depend on declaration
	// order, and so a report added without a matching buffer size is caught.
	int ids[8], counts[8], nids = 0;

	printf("HID report descriptor (%d bytes)\n", total);

	while (off < total) {
		const uint8_t item = d[off];
		int size = item & 0x03;
		if (size == 3) size = 4;
		const int type = (item >> 2) & 0x03;
		const int tag  = (item >> 4) & 0x0f;

		if (off + 1 + size > total) { ok(0, "report item runs past the end", NULL); return; }
		int value = 0;
		for (int i = 0; i < size; i++) value |= d[off + 1 + i] << (8 * i);

		if (type == 1) {              // global
			if (tag == 0) usage_page = value;
			if (tag == 7) report_size = value;
			if (tag == 9) report_count = value;
			if (tag == 8) {           // report ID
				if (nids < (int)(sizeof ids / sizeof *ids)) {
					ids[nids] = value;
					counts[nids] = -1;   // filled in when its FEATURE item is seen
					nids++;
				}
			}
		} else if (type == 0) {       // main
			if (tag == 10) {                        // collection
				if (depth == 0 && top_collection < 0) top_collection = value;
				depth++;
			}
			if (tag == 12) depth--;                 // end collection
			if (tag == 11) {                        // feature
				features++;
				if (nids > 0) counts[nids - 1] = report_count;
			}
		}
		off += 1 + size;
	}

	okf(off == total, "report items land exactly on the end of the array", off, total);
	okf(depth == 0, "collections are balanced", depth, 0);
	// Vendor-defined is 0xFF00-0xFFFF (HID Usage Tables). 0x00FF is reserved: a one-byte
	// Usage Page item cannot express a vendor page.
	okf(usage_page >= 0xFF00 && usage_page <= 0xFFFF,
	    "usage page is vendor-defined (0xFF00-0xFFFF)", usage_page, 0xFF00);
	// HID 1.11 §8.4: top-level collections are Application collections (type 1).
	okf(top_collection == 0x01, "top-level collection is Application", top_collection, 0x01);
	okf(report_size == 8, "report size is 8 bits", report_size, 8);
	okf(nids == 2, "two reports are declared", nids, 2);
	okf(features == nids, "every declared report has a FEATURE item", features, nids);

	// No keyboard/mouse collection: a generic desktop usage page here would let the OS
	// claim the device as an input device. See usb_config.h.
	ok(usage_page != 0x01, "not declared on the Generic Desktop page", NULL);

	// Each report ID must be the one the firmware switches on, with the payload size the
	// firmware expects - the two are validated against each other in
	// HandleHidUserSetReportSetup, so a drift here means a report the host can send and
	// the device refuses.
	struct { int id; int count; const char *what; } want[] = {
		{ SWITCH_REPORT_ID,     SWITCH_REPORT_DATA_LEN, "switch report" },
		{ BOOTLOADER_REPORT_ID, BOOTLOADER_MAGIC_LEN,   "bootloader report" },
	};
	for (unsigned w = 0; w < sizeof want / sizeof *want; w++) {
		int found = -1;
		for (int i = 0; i < nids; i++) if (ids[i] == want[w].id) found = i;
		char buf[96];
		snprintf(buf, sizeof buf, "%s (id 0x%02x) is declared", want[w].what, want[w].id);
		ok(found >= 0, buf, NULL);
		if (found < 0) continue;
		snprintf(buf, sizeof buf, "%s payload size", want[w].what);
		okf(counts[found] == want[w].count, buf, counts[found], want[w].count);
	}

	// The firmware receives every report into one buffer. Undersizing it against the
	// largest declared report is a control-transfer buffer overflow.
	const int longest = 1 + (SWITCH_REPORT_DATA_LEN > BOOTLOADER_MAGIC_LEN
	                         ? SWITCH_REPORT_DATA_LEN : BOOTLOADER_MAGIC_LEN);
	okf(MAX_REPORT_LEN >= longest,
	    "MAX_REPORT_LEN covers the longest declared report", MAX_REPORT_LEN, longest);
	okf(SWITCH_REPORT_LEN == 1 + SWITCH_REPORT_DATA_LEN,
	    "switch wire length is report ID + data", SWITCH_REPORT_LEN, 1 + SWITCH_REPORT_DATA_LEN);
	okf(BOOTLOADER_REPORT_LEN == 1 + BOOTLOADER_MAGIC_LEN,
	    "bootloader wire length is report ID + magic",
	    BOOTLOADER_REPORT_LEN, 1 + BOOTLOADER_MAGIC_LEN);
}

int main(void)
{
	check_device_descriptor();
	check_config_descriptor();
	check_report_descriptor();
	check_serial_descriptor();

	if (failures) {
		printf("\n%d check(s) FAILED\n", failures);
		return 1;
	}
	printf("\nall descriptor checks passed\n");
	return 0;
}
