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
#include "board_config.h"
#include "fsusb.h"     // resolves to sdk/ch32fun/extralibs/, and #includes fsusb.c itself

// SWITCH_PIN / SWITCH_LEVEL_ON / SWITCH_LEVEL_OFF come from board_config.h, which the
// Makefile parameterises per BOARD. The enable input has an external pull-up, so a dead
// MCU - or one whose pin is still high-Z out of reset - leaves the downstream port
// POWERED. The firmware's job is therefore never to "keep the load alive", only to
// avoid pulling the line to the off level unintentionally.

#if FUNCONF_USE_5V_VDD
// ch32fun does not implement the 5 V USB path for the x035. In extralibs/fsusb.c the
// CH32X03x branch has its FUSB_VDD_5V case commented out - it has been that way since
// the file was first added - and unconditionally applies the 3.3 V configuration:
//
//     AFIO->CTLR = (AFIO->CTLR & ~(UDP_PUE_MASK | UDM_PUE_MASK))
//                | USB_PHY_V33 | UDP_PUE_1K5 | USB_IOEN;
//
// Two things have to change when VDD is 5 V rather than 3.3 V:
//
//   - USB_PHY_V33 must be CLEARED. AFIO_CTLR bit 6 is documented as the "USB
//     transceiver PHY output and pull-up limiter configuration". Setting it says the
//     supply is already at USB signalling level so the transceiver can drive straight
//     through; leaving it set on a 5 V rail would drive D+/D- out of spec.
//   - The D+ pull-up drops from 1.5 kR to 10 kR, because it terminates to VDD. 1.5 kR
//     to 5 V would park D+ well above the idle window the host expects.
//
// Applied right after USBFSSetup(), which is the only place it can go: setup writes
// AFIO->CTLR itself, so anything done earlier is overwritten. That leaves a few
// microseconds where D+ is pulled up through 1.5 kR, far below the host's attach
// debounce, so it is not observable - but it is why this is a fix-up rather than a
// configuration option.
//
// NOT VERIFIED ON HARDWARE. Inert unless FUNCONF_USE_5V_VDD is 1.
static void usb_apply_5v_phy(void)
{
	AFIO->CTLR = (AFIO->CTLR & ~(UDP_PUE_MASK | UDM_PUE_MASK | USB_PHY_V33))
	           | UDP_PUE_10K | USB_IOEN;
}
#endif

// EP0 payload landing zone. fsusb copies the control data stage into this buffer
// verbatim, report ID included, so byte 0 is the ID and byte 1 the state.
static uint8_t g_report[SWITCH_REPORT_LEN];

// g_requested is written from the USB interrupt, g_applied only from main().
// Single-byte accesses are atomic on RV32, so no masking is needed either side.
static volatile uint8_t g_requested = 1;   // what the host last asked for
static volatile uint8_t g_applied   = 1;   // what the pin is actually driving

// ---- HID hooks called by fsusb ---------------------------------------------

// SET_REPORT setup stage: accept our report and point fsusb at the landing zone.
// Returning 0 makes fsusb reject the request, so an unknown report ID can never
// reach the switch.
int HandleHidUserSetReportSetup(struct _USBState *ctx, tusb_control_request_t *req)
{
	if ((req->wValue & 0xff) != SWITCH_REPORT_ID) return 0;
	if (req->wLength > sizeof(g_report))          return 0;
	ctx->pCtrlPayloadPtr = g_report;
	return req->wLength;
}

// SET_REPORT data stage complete. This runs inside the USB interrupt, in the middle
// of the very control transfer that commanded the change, so it only LATCHES the
// request: main() does the switching. Driving VBUS from here would put the load
// transient inside the window where this transfer still has to be acknowledged.
void HandleHidUserReportOutComplete(struct _USBState *ctx)
{
	(void)ctx;
	g_requested = (g_report[1] != 0);
}

// GET_REPORT: answer with the state actually applied, not the requested one - the
// two differ for the microseconds between the command and the main loop acting on
// it, and reporting the truth is what makes a read-back worth having.
int HandleHidUserGetReportSetup(struct _USBState *ctx, tusb_control_request_t *req)
{
	if ((req->wValue & 0xff) != SWITCH_REPORT_ID) return 0;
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
// on the same host are told apart. ESIG->UID0..2 is 96 read-only bits programmed at
// manufacture; we print them MSB-first as 24 hex characters into the RAM descriptor
// declared in usb_config.h. Must run BEFORE USBFSSetup(): after that the host may ask
// for the string at any moment.
static void usb_serial_init(void)
{
	static const char hex[] = "0123456789ABCDEF";
	const uint32_t uid[3] = { ESIG->UID2, ESIG->UID1, ESIG->UID0 };

	int n = 0;
	for (int w = 0; w < 3; w++)
		for (int nibble = 7; nibble >= 0; nibble--)
			serial_descriptor.wString[n++] = (uint16_t)hex[(uid[w] >> (nibble * 4)) & 0xF];
}

// ---- main ------------------------------------------------------------------

int main(void)
{
	SystemInit();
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
#if FUNCONF_USE_5V_VDD
	usb_apply_5v_phy();
#endif

	while (1)
	{
		uint8_t want = g_requested;
		if (want != g_applied)
		{
			funDigitalWrite(SWITCH_PIN, want ? SWITCH_LEVEL_ON : SWITCH_LEVEL_OFF);
			g_applied = want;
		}
	}
}
