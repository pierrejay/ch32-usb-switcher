// Exercise the real firmware callbacks, not a copy of their implementation.
// The USB/register stubs make this a host test; no device is opened or switched.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define main firmware_main
#include "../usb_switcher.c"
#undef main

static unsigned checks;
#define CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); \
		exit(1); \
	} \
} while (0)

static struct _USBState ctx;

static void reset_state(void)
{
	memset(&ctx, 0, sizeof ctx);
	memset(g_report, 0, sizeof g_report);
	g_setReportId = 0;
	g_enterBootloader = 0;
	g_requested = g_applied = 1;
}

static tusb_control_request_t request(int get, uint8_t id, uint16_t len)
{
	return (tusb_control_request_t) {
		.bmRequestType = get ? 0xA1 : 0x21,
		.bRequest = get ? HID_GET_REPORT : HID_SET_REPORT,
		.wValue = 0x0300 | id,
		.wIndex = 0,
		.wLength = len,
	};
}

static void reject_set(tusb_control_request_t req)
{
	reset_state();
	// A zero return is NOT rejection in fsusb; only a negative value stalls EP0.
	CHECK(HandleHidUserSetReportSetup(&ctx, &req) < 0);
	HandleHidUserReportOutComplete(&ctx);
	CHECK(g_requested == 1 && !g_enterBootloader);
}

static void reject_get(tusb_control_request_t req)
{
	reset_state();
	CHECK(HandleHidUserGetReportSetup(&ctx, &req) < 0);
	CHECK(g_requested == 1 && !g_enterBootloader);
}

static void send_report(uint8_t id, const uint8_t *data, unsigned len)
{
	tusb_control_request_t req = request(0, id, len);
	CHECK(HandleHidUserSetReportSetup(&ctx, &req) == (int)len);
	CHECK(ctx.pCtrlPayloadPtr != NULL);
	// Supply a complete data stage through the pointer handed to fsusb.
	memcpy(ctx.pCtrlPayloadPtr, data, len);
	HandleHidUserReportOutComplete(&ctx);
}

static void check_requests(void)
{
	// Cover all combinations of direction, class/vendor/standard and recipient.
	for (unsigned type = 0; type <= 255; type++) {
		tusb_control_request_t set = request(0, 1, 2);
		tusb_control_request_t get = request(1, 1, 2);
		set.bmRequestType = get.bmRequestType = type;
		if (type != 0x21) reject_set(set);
		if (type != 0xA1) reject_get(get);
		// The same filtering must protect the reboot report, even with a valid ID.
		set.wValue = 0x0302;
		set.wLength = 9;
		if (type != 0x21) reject_set(set);
	}

	for (unsigned id = 0; id <= 255; id++) {
		if (id != 1 && id != 2) reject_set(request(0, id, 2));
		if (id != 1) reject_get(request(1, id, 2));
	}
	for (unsigned type = 0; type <= 255; type++) {
		if (type == 3) continue;
		tusb_control_request_t set = request(0, 1, 2);
		tusb_control_request_t get = request(1, 1, 2);
		set.wValue = get.wValue = (type << 8) | 1;
		reject_set(set);
		reject_get(get);
	}
	const uint16_t interfaces[] = { 1, 255, 256, 65535 };
	for (unsigned i = 0; i < sizeof interfaces / sizeof *interfaces; i++) {
		tusb_control_request_t set = request(0, 1, 2);
		tusb_control_request_t get = request(1, 1, 2);
		set.wIndex = get.wIndex = interfaces[i];
		reject_set(set);
		reject_get(get);
	}
	for (unsigned len = 0; len <= 65; len++) {
		if (len != 2) reject_set(request(0, 1, len));
		if (len != 9) reject_set(request(0, 2, len));
	}
	reject_set(request(0, 1, 65535));
	reject_set(request(0, 2, 65535));
	reject_get(request(1, 1, 0));
	reject_get(request(1, 1, 1));
}

static void check_switch(void)
{
	reset_state();
	const uint8_t off[] = { 1, 0 }, on[] = { 1, 1 };
	send_report(1, off, sizeof off);
	CHECK(g_requested == 0 && g_applied == 1 && !g_enterBootloader);
	send_report(1, on, sizeof on);
	CHECK(g_requested == 1 && !g_enterBootloader);

	// GET must report the applied state, even while another state is requested.
	const uint16_t lengths[] = { 2, 9, 64, 65535 };
	for (unsigned state = 0; state <= 1; state++) {
		g_applied = state;
		g_requested = !state;
		for (unsigned i = 0; i < sizeof lengths / sizeof *lengths; i++) {
			tusb_control_request_t get = request(1, 1, lengths[i]);
			CHECK(HandleHidUserGetReportSetup(&ctx, &get) == 2);
			CHECK(ctx.pCtrlPayloadPtr[0] == 1 && ctx.pCtrlPayloadPtr[1] == state);
		}
	}

	reset_state();
	const uint8_t wrong_id[] = { 2, 0 };
	send_report(1, wrong_id, sizeof wrong_id);
	CHECK(g_requested == 1 && !g_enterBootloader);

	// Neither a second completion nor a rejected replacement setup may replay OFF.
	send_report(1, off, sizeof off);
	g_requested = 1;
	HandleHidUserReportOutComplete(&ctx);
	CHECK(g_requested == 1);
	tusb_control_request_t set = request(0, 1, 2);
	CHECK(HandleHidUserSetReportSetup(&ctx, &set) == 2);
	set.bmRequestType = 0x41;
	CHECK(HandleHidUserSetReportSetup(&ctx, &set) < 0);
	HandleHidUserReportOutComplete(&ctx);
	CHECK(g_requested == 1 && !g_enterBootloader);
}

static void check_bootloader(void)
{
	// Protocol fixture kept independent of the firmware's BOOTLOADER_MAGIC constant.
	const uint8_t valid[] = { 2, 0x5B, 0xA7, 0x1E, 0xC0, 0xDE, 0x42, 0x91, 0x3F };
	for (unsigned i = 0; i < sizeof valid; i++) {
		uint8_t invalid[sizeof valid];
		memcpy(invalid, valid, sizeof valid);
		invalid[i] ^= 1;
		reset_state();
		send_report(2, invalid, sizeof invalid);
		CHECK(!g_enterBootloader && g_requested == 1);
	}
	reset_state();
	send_report(2, valid, sizeof valid);
	CHECK(g_enterBootloader == 1 && g_requested == 1);
	g_enterBootloader = 0;
	HandleHidUserReportOutComplete(&ctx);
	CHECK(!g_enterBootloader);
}

int main(void)
{
	check_requests();
	check_switch();
	check_bootloader();
	printf("all %u HID callback checks passed\n", checks);
	return 0;
}
