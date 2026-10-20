// usbswitch.c - host CLI for the CH32 USB switcher.
//
//   usbswitch list                 list every switcher plugged in, with its serial
//   usbswitch on                   power the downstream port
//   usbswitch off                  cut it
//   usbswitch toggle               read, then invert
//   usbswitch status               print "on" or "off"
//   usbswitch is-on                print nothing; exit 0 if on, 2 if off
//   usbswitch bootloader           reboot into the ROM USB bootloader for reflashing
//
//   -s / --serial <prefix>         pick one board when several are plugged in
//   -q / --quiet                   suppress the confirmation line
//
// Speaks the device's HID FEATURE reports. hidapi puts the report ID in byte 0 of the
// buffer and transfers it as part of the control payload, so the switch exchange is two
// bytes ({ id, state }) and the bootloader one is nine ({ id, 8-byte magic }).
//
// Each board reports its chip's 96-bit factory unique ID as the USB serial (24 hex
// characters), so several switchers on one host are distinguishable. Matching is on a
// PREFIX, case-insensitive: the first few characters are enough in practice and nobody
// has to type all 24. If the selection is ambiguous the tool refuses and lists the
// candidates rather than picking one - silently switching the wrong port is worse than
// doing nothing.
#include <hidapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

// Must match usb_config.h.
#define VENDOR_ID         0x1209
#define PRODUCT_ID        0x0001
#define SWITCH_REPORT_ID      0x01
#define REPORT_LEN            2
#define BOOTLOADER_REPORT_ID  0x02
#define BOOTLOADER_REPORT_LEN 9
// Must match BOOTLOADER_MAGIC in usb_switcher.c.
#define BOOTLOADER_MAGIC { 0x5B, 0xA7, 0x1E, 0xC0, 0xDE, 0x42, 0x91, 0x3F }

static void usage(FILE *out, const char *argv0)
{
	fprintf(out,
		"usage: %s <list|on|off|toggle|status|is-on|bootloader> [-s <serial-prefix>] [-q]\n"
		"\n"
		"  list     list every switcher plugged in, with its serial\n"
		"  on       power the downstream port\n"
		"  off      cut power to the downstream port\n"
		"  toggle   read the current state, then invert it\n"
		"  status   print \"on\" or \"off\"\n"
		"  is-on    print nothing; exit 0 if on, 2 if off (for shell tests)\n"
		"\n"
		"  bootloader   reboot into the CH32X035 ROM USB bootloader so the board can be\n"
		"               reflashed over USB (the dongle has no BOOT button). The switcher\n"
		"               disappears from the bus and a WCH bootloader device appears in its\n"
		"               place; the downstream port stays powered throughout. Recover with\n"
		"               `make userflash`, or over RVSWD if anything goes wrong.\n"
		"\n"
		"  -s, --serial <prefix>  select one board by a prefix of its serial\n"
		"  -q, --quiet            suppress the confirmation line\n",
		argv0);
}

// Case-insensitive prefix match of a device serial against what the user typed.
static int serial_matches(const wchar_t *serial, const char *prefix)
{
	if (!prefix || !*prefix) return 1;      // no filter: everything matches
	if (!serial) return 0;

	for (size_t i = 0; prefix[i]; i++) {
		if (!serial[i]) return 0;           // prefix longer than the serial
		if (towlower(serial[i]) != towlower((wchar_t)(unsigned char)prefix[i])) return 0;
	}
	return 1;
}

static int cmd_list(const char *prefix)
{
	struct hid_device_info *devs = hid_enumerate(VENDOR_ID, PRODUCT_ID);
	int n = 0;

	for (struct hid_device_info *d = devs; d; d = d->next) {
		if (!serial_matches(d->serial_number, prefix)) continue;
		printf("%ls  %ls\n",
		       d->serial_number ? d->serial_number : L"(no serial)",
		       d->product_string ? d->product_string : L"");
		n++;
	}
	hid_free_enumeration(devs);

	if (n == 0) {
		fprintf(stderr, "no switcher found (%04x:%04x)%s%s\n",
		        VENDOR_ID, PRODUCT_ID,
		        prefix ? " matching serial prefix " : "",
		        prefix ? prefix : "");
		return 1;
	}
	return 0;
}

// Resolve exactly one device, or explain why not. Returns NULL on failure.
static hid_device *open_device(const char *prefix)
{
	struct hid_device_info *devs = hid_enumerate(VENDOR_ID, PRODUCT_ID);
	struct hid_device_info *hit = NULL;
	int n = 0;

	for (struct hid_device_info *d = devs; d; d = d->next) {
		if (!serial_matches(d->serial_number, prefix)) continue;
		if (!hit) hit = d;
		n++;
	}

	if (n == 0) {
		fprintf(stderr, "no switcher found (%04x:%04x)", VENDOR_ID, PRODUCT_ID);
		if (prefix) fprintf(stderr, " matching serial prefix '%s'", prefix);
		fprintf(stderr, ".\nOn Linux, hidraw needs the udev rule from udev/ for "
		                "non-root access.\n");
		hid_free_enumeration(devs);
		return NULL;
	}

	if (n > 1) {
		// Refuse rather than guess: these switch power to real hardware.
		fprintf(stderr, "%d switchers match%s%s; select one with -s <serial-prefix>:\n",
		        n, prefix ? " serial prefix " : "", prefix ? prefix : "");
		for (struct hid_device_info *d = devs; d; d = d->next)
			if (serial_matches(d->serial_number, prefix))
				fprintf(stderr, "  %ls\n",
				        d->serial_number ? d->serial_number : L"(no serial)");
		hid_free_enumeration(devs);
		return NULL;
	}

	hid_device *h = hid_open_path(hit->path);
	if (!h) fprintf(stderr, "cannot open %ls: %ls\n",
	                hit->serial_number ? hit->serial_number : L"(no serial)", hid_error(NULL));
	hid_free_enumeration(devs);
	return h;
}

// Returns 0/1, or -1 on error.
static int read_state(hid_device *h)
{
	unsigned char buf[REPORT_LEN];
	memset(buf, 0, sizeof buf);
	buf[0] = SWITCH_REPORT_ID;   // hidapi requires the ID in byte 0 on the way in too

	int r = hid_get_feature_report(h, buf, sizeof buf);
	if (r < 0) {
		fprintf(stderr, "read failed: %ls\n", hid_error(h));
		return -1;
	}
	if (r < REPORT_LEN) {
		fprintf(stderr, "short feature report (%d bytes, expected %d)\n", r, REPORT_LEN);
		return -1;
	}
	return buf[1] ? 1 : 0;
}

static int write_state(hid_device *h, int on)
{
	unsigned char buf[REPORT_LEN] = { SWITCH_REPORT_ID, (unsigned char)(on ? 1 : 0) };

	int r = hid_send_feature_report(h, buf, sizeof buf);
	if (r < 0) {
		fprintf(stderr, "write failed: %ls\n", hid_error(h));
		return -1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *cmd = NULL, *serial = NULL;
	int quiet = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "--serial")) {
			if (++i >= argc) { usage(stderr, argv[0]); return 1; }
			serial = argv[i];
		} else if (!strcmp(argv[i], "-q") || !strcmp(argv[i], "--quiet")) {
			quiet = 1;
		} else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
			usage(stdout, argv[0]);
			return 0;
		} else if (!cmd) {
			cmd = argv[i];
		} else {
			usage(stderr, argv[0]);
			return 1;
		}
	}
	if (!cmd) { usage(stderr, argv[0]); return 1; }

	if (hid_init()) { fprintf(stderr, "hid_init failed\n"); return 1; }

	if (!strcmp(cmd, "list")) {
		int rc = cmd_list(serial);
		hid_exit();
		return rc;
	}

	hid_device *h = open_device(serial);
	if (!h) { hid_exit(); return 1; }

	int rc = 0;

	if (!strcmp(cmd, "status") || !strcmp(cmd, "is-on")) {
		int state = read_state(h);
		if (state < 0) rc = 1;
		else if (!strcmp(cmd, "status")) printf("%s\n", state ? "on" : "off");
		else rc = state ? 0 : 2;
	} else if (!strcmp(cmd, "on") || !strcmp(cmd, "off") || !strcmp(cmd, "toggle")) {
		int want;
		if (!strcmp(cmd, "toggle")) {
			int state = read_state(h);
			if (state < 0) { rc = 1; goto done; }
			want = !state;
		} else {
			want = !strcmp(cmd, "on");
		}

		if (write_state(h, want) < 0) {
			rc = 1;
		} else {
			// Read back rather than announce what we asked for: the device reports
			// the state actually driven on the pin, which is the useful answer.
			// -q only silences the confirmation line; the check still runs, since
			// scripts are exactly where a silent mismatch would go unnoticed.
			int state = read_state(h);
			if (state < 0) rc = 1;
			else {
				if (!quiet) printf("%s\n", state ? "on" : "off");
				if (state != want) {
					fprintf(stderr, "warning: device reports '%s' after being told '%s'\n",
						state ? "on" : "off", want ? "on" : "off");
					rc = 1;
				}
			}
		}
	} else if (!strcmp(cmd, "bootloader")) {
		unsigned char buf[BOOTLOADER_REPORT_LEN] = { BOOTLOADER_REPORT_ID };
		const unsigned char magic[] = BOOTLOADER_MAGIC;
		memcpy(buf + 1, magic, sizeof magic);

		if (hid_send_feature_report(h, buf, sizeof buf) < 0) {
			fprintf(stderr, "reboot request failed: %ls\n", hid_error(h));
			rc = 1;
		} else if (!quiet) {
			// The device acknowledges, waits, then resets - so a success here means the
			// request was accepted, not that the bootloader is up yet. Give it time to
			// re-enumerate before anything tries to flash it.
			printf("rebooting into bootloader\n");
		}
	} else {
		usage(stderr, argv[0]);
		rc = 1;
	}

done:
	hid_close(h);
	hid_exit();
	return rc;
}
