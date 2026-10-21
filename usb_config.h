// usb_config.h - USB identity and descriptors for the switcher.
//
// ONE HID interface, vendor usage page only. There is deliberately no keyboard or
// mouse collection: a device that declares one gets claimed by the OS as an input
// device, which on macOS means an Input Monitoring permission prompt and on Windows
// means the reports are interpreted as keystrokes. A vendor-defined usage page is
// ignored by every OS input stack while still being driverless everywhere.
//
// The command travels as a FEATURE report over EP0, so no OUT endpoint is needed.
// The interrupt IN endpoint below exists only because the HID class specification
// requires every HID interface to declare one; this firmware never sends on it.
#ifndef _USB_CONFIG_H
#define _USB_CONFIG_H

#include "funconfig.h"
#include "ch32fun.h"

#define FUSB_CONFIG_EPS       2  // EP0 + the mandatory interrupt IN endpoint
// EP1 must ALSO be declared here, not just in the config descriptor below. fsusb only
// runs `USBFS->UEP4_1_MOD |= USBFS_UEP1_TX_EN` under `#if FUSB_EP1_MODE`, which defaults
// to 0 - so without this line the endpoint exists on paper and not in hardware, and the
// host's periodic IN polls get no handshake at all (not even a NAK). macOS starts
// polling as soon as a client opens the device, and drops it after a few timeouts:
// the device silently re-enumerates mid-session. 1 = USBFS_EP_TX = IN.
// (fsusb.h:419's "IN -1, OUT 1" comment is wrong; the enum at fsusb.h:375 is authoritative.)
#define FUSB_EP1_MODE         1  // TX (IN)
#define FUSB_SUPPORTS_SLEEP   0
#define FUSB_HID_INTERFACES   1
#define FUSB_CURSED_TURBO_DMA 0
#define FUSB_HID_USER_REPORTS 1
#define FUSB_IO_PROFILE       1
#define FUSB_USE_HPE          FUNCONF_ENABLE_HPE
// The name fsusb.c actually reads is FUSB_VDD_5V. (The examples_x035 copy instead
// defines FUSB_5V_OPERATION from FUNCONF_5V_OPERATION - two macros that exist nowhere
// else in the SDK, so that pair is pure decoration. Don't copy it.)
//
// Careful: on the x035 this still does nothing. See usb_switcher.c - fsusb.c's
// CH32X03x branch has its 5 V case commented out and always applies the 3.3 V PHY
// configuration, so the firmware re-applies the 5 V variant itself.
#define FUSB_VDD_5V           FUNCONF_USE_5V_VDD

#include "usb_defines.h"

// ---- report layout ---------------------------------------------------------
// hidapi always puts the report ID in byte 0 of the buffer and sends it as part of
// the control payload, so the wire payload is 1 + SWITCH_REPORT_DATA_LEN bytes.
#define SWITCH_REPORT_ID        0x01
#define SWITCH_REPORT_DATA_LEN  1                             // one byte: 0 = OFF, 1 = ON
#define SWITCH_REPORT_LEN       (1 + SWITCH_REPORT_DATA_LEN)  // what the host transfers

// A second, write-only report reboots the board into the CH32X035's ROM USB bootloader,
// so it can be reflashed over USB alone - the production dongle exposes RVSWD but has no
// BOOT button. It carries a 64-bit magic value rather than a flag: this one is not
// idempotent and not undoable from the host side, so a malformed report must never be
// able to stumble into it.
#define BOOTLOADER_REPORT_ID    0x02
#define BOOTLOADER_MAGIC_LEN    8
#define BOOTLOADER_REPORT_LEN   (1 + BOOTLOADER_MAGIC_LEN)

// One buffer serves both reports.
#define MAX_REPORT_LEN          BOOTLOADER_REPORT_LEN

// ---- device descriptor -----------------------------------------------------
static const uint8_t device_descriptor[] = {
	18,           // bLength
	1,            // bDescriptorType (Device)
	0x00, 0x02,   // bcdUSB 2.00
	0x00,         // bDeviceClass (per-interface)
	0x00,         // bDeviceSubClass
	0x00,         // bDeviceProtocol
	64,           // bMaxPacketSize0
	// Prototype identity. 0x1209 is the pid.codes community VID; register your own
	// product ID there before distributing hardware rather than shipping this one.
	0x09, 0x12,   // idVendor  0x1209
	0x01, 0x00,   // idProduct 0x0001
	0x01, 0x00,   // bcdDevice 0.01
	1,            // iManufacturer
	2,            // iProduct
	3,            // iSerialNumber
	1,            // bNumConfigurations
};

// ---- HID report descriptor -------------------------------------------------
// A single feature report. SET_REPORT carries the requested state, GET_REPORT
// returns the state actually applied to the pin - so the host can read back
// rather than assume, which matters after the device has been re-plugged.
static const uint8_t SwitchRepDesc[] =
{
	// Vendor-defined pages are 0xFF00-0xFFFF: a two-byte item. (A one-byte 0xff would be
	// page 0x00FF, which is reserved, not vendor-defined.)
	HID_USAGE_PAGE_N( 0xFF00, 2 ),
	HID_USAGE       ( 0x01 ),
	HID_REPORT_SIZE ( 8 ),
	// Top-level collections must be Application: that is what the host's HID stack
	// (Windows' in particular) exposes as a device.
	HID_COLLECTION  ( HID_COLLECTION_APPLICATION ),
		HID_REPORT_ID    ( SWITCH_REPORT_ID )  // (this macro supplies its own comma)
		HID_REPORT_COUNT ( SWITCH_REPORT_DATA_LEN ),
		HID_USAGE        ( 0x01 ),
		HID_FEATURE      ( HID_DATA | HID_VARIABLE | HID_ABSOLUTE ),

		HID_REPORT_ID    ( BOOTLOADER_REPORT_ID )
		HID_REPORT_COUNT ( BOOTLOADER_MAGIC_LEN ),
		HID_USAGE        ( 0x02 ),
		HID_FEATURE      ( HID_DATA | HID_VARIABLE | HID_ABSOLUTE ),
	HID_COLLECTION_END,
};

// ---- configuration descriptor ----------------------------------------------
// wTotalLength = 9 (config) + 9 (interface) + 9 (HID) + 7 (endpoint) = 34 = 0x22.
// Keep this in sync by hand: a wrong total length is the classic reason a device
// refuses to enumerate, and nothing here will warn you.
static const uint8_t config_descriptor[] =
{
	/* Configuration Descriptor */
	0x09,             // bLength
	0x02,             // bDescriptorType
	0x22, 0x00,       // wTotalLength (34)
	0x01,             // bNumInterfaces
	0x01,             // bConfigurationValue
	0x00,             // iConfiguration
	0x80,             // bmAttributes: bus powered, no remote wakeup
	0x32,             // bMaxPower: 100 mA (the switched load is NOT drawn through us)

	/* Interface Descriptor */
	0x09,             // bLength
	0x04,             // bDescriptorType
	0x00,             // bInterfaceNumber
	0x00,             // bAlternateSetting
	0x01,             // bNumEndpoints
	0x03,             // bInterfaceClass: HID
	0x00,             // bInterfaceSubClass: none (no boot protocol)
	0x00,             // bInterfaceProtocol: none
	0x00,             // iInterface

	/* HID Descriptor */
	0x09,             // bLength
	0x21,             // bDescriptorType (HID)
	0x10, 0x01,       // bcdHID 1.10
	0x00,             // bCountryCode
	0x01,             // bNumDescriptors
	0x22,             // bDescriptorType (Report)
	sizeof(SwitchRepDesc), 0x00,   // wDescriptorLength

	/* Endpoint Descriptor - required by the HID class, never used here */
	0x07,             // bLength
	0x05,             // bDescriptorType
	0x81,             // bEndpointAddress: IN, endpoint 1
	0x03,             // bmAttributes: interrupt
	0x08, 0x00,       // wMaxPacketSize
	0x20,             // bInterval: 32 ms (nothing is sent, so poll slowly)
};

// ---- strings ---------------------------------------------------------------
#define STR_MANUFACTURER u"pierrejay"
#define STR_PRODUCT      u"CH32 USB Switcher"

// The serial number is NOT a compile-time constant. Several switchers can be plugged
// into the same host, and hidapi selects a device by serial - identical serials would
// make them indistinguishable and `hid_open(vid, pid, NULL)` would pick an arbitrary
// one. So it is built at run time from the chip's 96-bit factory unique ID
// (ESIG->UID0..2, at 0x1FFFF7E8) by usb_serial_init() in usb_switcher.c, which must run
// before USBFSSetup().
//
// 24 hex characters. The word order is chosen so that the first characters discriminate -
// see usb_serial_init(), where it matters more than it looks. The full ID is used rather
// than a fold of it: dies from the same wafer share large parts of the value, so
// truncating invites collisions between exactly the boards most likely to sit on one
// desk. The host CLI matches on a prefix, so nobody has to type all 24.
#define SERIAL_HEX_CHARS 24

struct usb_string_descriptor_struct {
	uint8_t bLength;
	uint8_t bDescriptorType;
	uint16_t wString[];
};
static const struct usb_string_descriptor_struct string0 __attribute__((section(".rodata"))) = {
	4, 3, {0x0409}
};
static const struct usb_string_descriptor_struct string1 __attribute__((section(".rodata"))) = {
	sizeof(STR_MANUFACTURER), 3, STR_MANUFACTURER
};
static const struct usb_string_descriptor_struct string2 __attribute__((section(".rodata"))) = {
	sizeof(STR_PRODUCT), 3, STR_PRODUCT
};
// Fixed-size twin of the struct above: a flexible array member cannot be given storage,
// and this one lives in RAM so it can be filled at boot. descriptor_list stays const -
// only the bytes it points at are writable.
struct usb_serial_descriptor {
	uint8_t  bLength;
	uint8_t  bDescriptorType;
	uint16_t wString[SERIAL_HEX_CHARS];
};
static struct usb_serial_descriptor serial_descriptor = {
	sizeof(struct usb_serial_descriptor), 3, { 0 }
};

// Which descriptor to return for a given (wValue, wIndex) GET_DESCRIPTOR.
static const struct descriptor_list_struct {
	uint32_t	lIndexValue;
	const uint8_t	*addr;
	uint8_t		length;
} descriptor_list[] = {
	{0x00000100, device_descriptor, sizeof(device_descriptor)},
	{0x00000200, config_descriptor, sizeof(config_descriptor)},
	{0x00002200, SwitchRepDesc,     sizeof(SwitchRepDesc)},   // report desc, interface 0
	{0x00002100, config_descriptor + 18, 9},                  // HID desc alone (Windows/Android ask)

	{0x00000300, (const uint8_t *)&string0, 4},
	{0x04090301, (const uint8_t *)&string1, sizeof(STR_MANUFACTURER)},
	{0x04090302, (const uint8_t *)&string2, sizeof(STR_PRODUCT)},
	{0x04090303, (const uint8_t *)&serial_descriptor, sizeof(serial_descriptor)},
};
#define DESCRIPTOR_LIST_ENTRIES ((sizeof(descriptor_list))/(sizeof(struct descriptor_list_struct)))

#endif
