// usbswitch.c - host CLI for the CH32 USB switcher.
//
//   usbswitch on        power the downstream port
//   usbswitch off       cut it
//   usbswitch status    print the state the device reports (on|off)
//   usbswitch toggle    read, then invert
//
// Speaks the device's single HID FEATURE report. hidapi puts the report ID in byte 0
// of the buffer and transfers it as part of the control payload, so every exchange is
// two bytes: { report id, state }.
//
// Exit status is 0 on success, 1 on failure; `status` also exits 0 for on and 0 for
// off (the state is on stdout) - use `--quiet` with `is-on` if you want the state in
// the exit code for shell scripting.
#include <hidapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

// Must match usb_config.h.
#define VENDOR_ID         0x1209
#define PRODUCT_ID        0x0001
#define SWITCH_REPORT_ID  0x01
#define REPORT_LEN        2

static void usage(FILE *out, const char *argv0)
{
	fprintf(out,
		"usage: %s <on|off|toggle|status|is-on> [--serial <serial>] [--quiet]\n"
		"\n"
		"  on       power the downstream port\n"
		"  off      cut power to the downstream port\n"
		"  toggle   read the current state, then invert it\n"
		"  status   print \"on\" or \"off\"\n"
		"  is-on    print nothing; exit 0 if on, 2 if off (for shell tests)\n"
		"\n"
		"  --serial <s>  select a specific device when several are plugged in\n"
		"  --quiet       suppress the confirmation line\n",
		argv0);
}

static hid_device *open_device(const char *serial)
{
	if (!serial) {
		hid_device *h = hid_open(VENDOR_ID, PRODUCT_ID, NULL);
		if (!h)
			fprintf(stderr,
				"no switcher found (%04x:%04x).\n"
				"On Linux, hidraw needs the udev rule from udev/ for non-root access.\n",
				VENDOR_ID, PRODUCT_ID);
		return h;
	}

	wchar_t wide[128];
	size_t n = mbstowcs(wide, serial, sizeof(wide) / sizeof(*wide) - 1);
	if (n == (size_t)-1) {
		fprintf(stderr, "invalid serial string\n");
		return NULL;
	}
	wide[n] = L'\0';

	hid_device *h = hid_open(VENDOR_ID, PRODUCT_ID, wide);
	if (!h) fprintf(stderr, "no switcher with serial '%s'\n", serial);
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
		if (!strcmp(argv[i], "--serial")) {
			if (++i >= argc) { usage(stderr, argv[0]); return 1; }
			serial = argv[i];
		} else if (!strcmp(argv[i], "--quiet")) {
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
		} else if (!quiet) {
			// Read back rather than announce what we asked for: the device reports
			// the state actually driven on the pin, which is the useful answer.
			int state = read_state(h);
			if (state < 0) rc = 1;
			else {
				printf("%s\n", state ? "on" : "off");
				if (state != want) {
					fprintf(stderr, "warning: device reports '%s' after being told '%s'\n",
						state ? "on" : "off", want ? "on" : "off");
					rc = 1;
				}
			}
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
