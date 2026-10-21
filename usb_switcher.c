// usb_switcher.c - USB pass-through power switcher.
//
// The CH32X035 drives the enable input of a load switch that gates VBUS to the
// downstream port, and exposes it as a driverless HID device: one FEATURE report,
// one byte, 0 = OFF / 1 = ON. SET_REPORT commands the state, GET_REPORT reads back
// the state actually being driven on the pin.
//
// See usb_config.h for the descriptors and why the interface is a vendor-defined
// HID rather than a keyboard/mouse or a CDC port.

#include "ch32fun.h"
#include "fsusb.h"     // resolves to sdk/ch32fun/extralibs/, and #includes fsusb.c itself

// Load switch enable (MT9700 EN). R4 pulls it up to VBUS, so a dead MCU - or one whose
// pin is still high-Z out of reset - leaves the downstream port POWERED. The firmware's
// job is therefore never to "keep the load alive", only to avoid pulling the line low
// unintentionally.
#define SWITCH_PIN        PA4
#define SWITCH_LEVEL_ON   FUN_HIGH
#define SWITCH_LEVEL_OFF  FUN_LOW

// The MCU runs straight from VBUS, and ch32fun does not implement the 5 V USB path for
// the x035: in extralibs/fsusb.c the CH32X03x branch has its FUSB_VDD_5V case commented
// out and unconditionally applies the 3.3 V configuration:
//
//     AFIO->CTLR = (AFIO->CTLR & ~(UDP_PUE_MASK | UDM_PUE_MASK))
//                | USB_PHY_V33 | UDP_PUE_1K5 | USB_IOEN;
//
// Two things have to change at 5 V:
//
//   - USB_PHY_V33 must be CLEARED. AFIO_CTLR bit 6 is the "USB transceiver PHY output
//     and pull-up limiter configuration"; left set on a 5 V rail it drives D+/D- out of
//     spec.
//   - The D+ pull-up goes from 1.5 kR to 10 kR, because it terminates to VDD.
//
// Applied right after USBFSSetup(), which is the only place it can go: setup writes
// AFIO->CTLR itself, so anything done earlier is overwritten. The few microseconds with
// 1.5 kR in place are far below the host's attach debounce. Without this the board does
// not enumerate at all. See patches/ for the upstream fix.
static void usb_apply_5v_phy(void)
{
	AFIO->CTLR = (AFIO->CTLR & ~(UDP_PUE_MASK | UDM_PUE_MASK | USB_PHY_V33))
	           | UDP_PUE_10K | USB_IOEN;
}

// EP0 payload landing zone. fsusb copies the control data stage into this buffer
// verbatim, report ID included, so byte 0 is the ID and byte 1 the state.
static uint8_t g_report[MAX_REPORT_LEN];

// 64-bit magic for the bootloader report. Arbitrary, but fixed: see usb_config.h.
static const uint8_t BOOTLOADER_MAGIC[BOOTLOADER_MAGIC_LEN] = {
	0x5B, 0xA7, 0x1E, 0xC0, 0xDE, 0x42, 0x91, 0x3F
};
static volatile uint8_t g_enterBootloader = 0;

// Report ID accepted by the SET_REPORT setup stage, checked again at completion, then
// cleared. 0 is not a valid report ID, so it doubles as "no SET_REPORT armed".
static volatile uint8_t g_setReportId = 0;

// wValue of a GET/SET_REPORT carries the report type in its high byte.
#define HID_REPORT_TYPE_FEATURE 3

// Class/interface request in the expected direction, carrying a feature report on
// our only interface. fsusb also dispatches vendor requests to these HID hooks.
static int report_request_ok(const tusb_control_request_t *req, uint8_t request_type)
{
	return req->bmRequestType == request_type &&
	       (req->wValue >> 8) == HID_REPORT_TYPE_FEATURE && req->wIndex == 0;
}

// g_requested is written from the USB interrupt, g_applied only from main().
// Single-byte accesses are atomic on RV32, so no masking is needed either side.
static volatile uint8_t g_requested = 1;   // what the host last asked for
static volatile uint8_t g_applied   = 1;   // what the pin is actually driving

// ---- HID hooks called by fsusb ---------------------------------------------

// SET_REPORT setup stage: accept our report and point fsusb at the landing zone.
// A NEGATIVE return makes fsusb stall the request. Returning 0 does not: fsusb then
// accepts the data stage anyway and still calls HandleHidUserReportOutComplete(), on
// whatever g_report last held - which at boot is all zeros, i.e. "switch OFF".
int HandleHidUserSetReportSetup(struct _USBState *ctx, tusb_control_request_t *req)
{
	g_setReportId = 0;
	if (!report_request_ok(req, 0x21)) return -1;  // host-to-device, class, interface

	// Each report has one legal length. Checking it here rather than in the completion
	// hook means a short or over-long request is refused before any bytes are accepted.
	unsigned want;
	switch (req->wValue & 0xff) {
	case SWITCH_REPORT_ID:     want = SWITCH_REPORT_LEN;     break;
	case BOOTLOADER_REPORT_ID: want = BOOTLOADER_REPORT_LEN; break;
	default:                   return -1;
	}
	if (req->wLength != want) return -1;

	g_setReportId = req->wValue & 0xff;
	ctx->pCtrlPayloadPtr = g_report;
	return (int)want;
}

// SET_REPORT data stage complete. This runs inside the USB interrupt, in the middle
// of the very control transfer that commanded the change, so it only LATCHES the
// request: main() does the switching. Driving VBUS from here would put the load
// transient inside the window where this transfer still has to be acknowledged.
void HandleHidUserReportOutComplete(struct _USBState *ctx)
{
	(void)ctx;

	// Act only on a transfer whose setup stage was accepted, and only once. Dispatch on
	// the ID validated there, not on the payload's first byte: the two must agree, and a
	// payload claiming another report than the one announced is dropped.
	uint8_t id = g_setReportId;
	g_setReportId = 0;
	if (id == 0 || g_report[0] != id) return;

	if (id == BOOTLOADER_REPORT_ID) {
		// Compare the whole magic before latching anything - see the comment in
		// usb_config.h for why this command is gated far harder than the other one.
		for (int i = 0; i < BOOTLOADER_MAGIC_LEN; i++)
			if (g_report[1 + i] != BOOTLOADER_MAGIC[i]) return;
		g_enterBootloader = 1;
		return;
	}

	g_requested = (g_report[1] != 0);
}

// GET_REPORT: answer with the state actually applied, not the requested one - the
// two differ for the microseconds between the command and the main loop acting on
// it, and reporting the truth is what makes a read-back worth having.
// Only the switch report is readable. The bootloader report is write-only. Anything
// else is stalled (negative return): returning 0 would make fsusb NAK it, leaving the
// host to wait for its timeout instead of failing at once.
int HandleHidUserGetReportSetup(struct _USBState *ctx, tusb_control_request_t *req)
{
	if (!report_request_ok(req, 0xA1)) return -1;  // device-to-host, class, interface
	if ((req->wValue & 0xff) != SWITCH_REPORT_ID) return -1;
	if (req->wLength < SWITCH_REPORT_LEN) return -1;
	g_report[0] = SWITCH_REPORT_ID;
	g_report[1] = g_applied;
	ctx->pCtrlPayloadPtr = g_report;
	return SWITCH_REPORT_LEN;
}

// Unused, but fsusb references them unconditionally when FUSB_HID_USER_REPORTS is on.
void HandleHidUserReportDataOut(struct _USBState *ctx, uint8_t *data, int len)
{
	(void)ctx; (void)data; (void)len;
}

int HandleHidUserReportDataIn(struct _USBState *ctx, uint8_t *data, int len)
{
	(void)ctx; (void)data;
	return len;
}

// Build the USB serial string from the chip's factory unique ID, so that two switchers
// on the same host are told apart. ESIG->UID0..2 is 96 read-only bits at 0x1FFFF7E8; we
// print them as 24 hex characters into the RAM descriptor declared in usb_config.h.
// Must run BEFORE USBFSSetup(): after that the host may ask for the string at any moment.
//
// Word order is UID0, UID1, UID2 - deliberately NOT the natural big-endian UID2..UID0.
// On the part measured here UID2 reads 0xFFFFFFFF, i.e. that word is simply not
// programmed, so leading with it would make every board's serial start with the same
// eight characters and destroy the CLI's prefix matching: `-s FFFF` would match every
// switcher on the host. Putting the populated words first means the first few characters
// discriminate, which is what anyone actually types.
//
// All 96 bits are still emitted rather than truncating to the 64 that carry entropy
// here: that is a single-chip observation, and another lot may well populate UID2. The
// dead word costs eight characters at the tail, where it bothers nobody.
static void usb_serial_init(void)
{
	static const char hex[] = "0123456789ABCDEF";
	const uint32_t uid[3] = { ESIG->UID0, ESIG->UID1, ESIG->UID2 };

	int n = 0;
	for (int w = 0; w < 3; w++)
		for (int nibble = 7; nibble >= 0; nibble--)
			serial_descriptor.wString[n++] = (uint16_t)hex[(uid[w] >> (nibble * 4)) & 0xF];
}

// ---- ROM bootloader entry --------------------------------------------------
//
// The CH32X035 boots from either the user section or the boot section (the factory USB
// ISP ROM), selected by FLASH_STATR_BOOT_MODE - a bit that survives reset. So there is
// nothing to write: the "magic word plus boot-reason check" is already in silicon, and
// the ROM is already the bootloader. This is the same sequence minichlink applies to a
// target over the debug interface (minichlink.c, HALT_MODE_GO_TO_BOOTLOADER); the only
// difference is that here the CPU does it to itself.
//
// Both key registers must be unlocked: KEYR for FLASH in general, BOOT_MODEKEYR for the
// section switch specifically.
static void enter_rom_bootloader(void)
{
	FLASH->KEYR          = FLASH_KEY1;
	FLASH->KEYR          = FLASH_KEY2;
	FLASH->BOOT_MODEKEYR = FLASH_KEY1;
	FLASH->BOOT_MODEKEYR = FLASH_KEY2;
	FLASH->STATR         = FLASH_STATR_BOOT_MODE;
	FLASH->CTLR          = CR_LOCK_Set;

	NVIC_SystemReset();
	while (1) { }
}

// Leave the section switch disarmed whenever the application runs.
//
// This does NOT protect against the ROM failing to clear the bit after a flash: in that
// case we would boot straight back into the ROM and this code would never run - the loop
// closes before the application gets a say. Recovery from that is the exposed RVSWD port,
// nothing else.
//
// What it does cover is an arming that never completed its round trip: if the bit is set
// and the reset does not follow (a power cut in the wrong microsecond), it would sit
// armed and the next entirely innocent reset would drop into the bootloader unasked.
// Clearing it here makes arming strictly one-shot.
//
// Read first, and only unlock if it is actually set - no reason to touch the FLASH key
// registers on every boot for nothing.
static void boot_mode_disarm(void)
{
	if (!(FLASH->STATR & FLASH_STATR_BOOT_MODE)) return;

	FLASH->KEYR          = FLASH_KEY1;
	FLASH->KEYR          = FLASH_KEY2;
	FLASH->BOOT_MODEKEYR = FLASH_KEY1;
	FLASH->BOOT_MODEKEYR = FLASH_KEY2;
	FLASH->STATR         = 0;
	FLASH->CTLR          = CR_LOCK_Set;
}

// ---- main ------------------------------------------------------------------

int main(void)
{
	SystemInit();
	boot_mode_disarm();
	funGpioInitAll();   // enables the GPIO port clocks; does not touch pin config

	// ORDER MATTERS. Park the output data register HIGH *before* the pin becomes an
	// output. The reset value of the data register is 0, so configuring the pin first
	// and writing second would drive the enable line low for a few cycles and blink
	// the downstream port off on every single MCU reset. Between reset and this point
	// the pin is high-Z and the external pull-up holds the switch on, so the line is
	// never released long enough to matter.
	funDigitalWrite(SWITCH_PIN, SWITCH_LEVEL_ON);
	funPinMode(SWITCH_PIN, GPIO_CFGLR_OUT_10Mhz_PP);

	usb_serial_init();   // must precede USBFSSetup(): the host can ask for the string at once
	USBFSSetup();        // note: the older local copy in examples_x035 calls this FSUSBSetup()
	usb_apply_5v_phy();

	while (1)
	{
		if (g_enterBootloader)
		{
			// Same discipline as the switch command, for a stronger reason: this runs
			// outside the interrupt, so the control transfer that asked for it has
			// already been acknowledged. The delay lets the host see that acknowledgement
			// and close the transaction before the bus drops from under it - otherwise
			// the tool that sent the command reports a failure for a request that in fact
			// succeeded.
			Delay_Ms(50);
			enter_rom_bootloader();
		}

		uint8_t want = g_requested;
		if (want != g_applied)
		{
			funDigitalWrite(SWITCH_PIN, want ? SWITCH_LEVEL_ON : SWITCH_LEVEL_OFF);
			g_applied = want;
		}
	}
}
