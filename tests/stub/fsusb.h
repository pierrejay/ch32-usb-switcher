// Host substitute for the USB driver and MCU registers. This lets hid_check compile
// the actual firmware translation unit; it never runs firmware_main or accesses USB.
// Only the HID callback contract is tested here, not the USB interrupt/DMA engine.
#pragma once
#include "usb_config.h"

struct _USBState {
	uint8_t *pCtrlPayloadPtr;
};

static struct { volatile uint32_t CTLR; } test_afio;
static struct { volatile uint32_t KEYR, BOOT_MODEKEYR, STATR, CTLR; } test_flash;
static struct { volatile uint32_t UID0, UID1, UID2; } test_esig;
#define AFIO  (&test_afio)
#define FLASH (&test_flash)
#define ESIG  (&test_esig)

// Values are placeholders: the hardware paths are compiled but never executed.
#define UDP_PUE_MASK          (3u << 0)
#define UDM_PUE_MASK          (3u << 2)
#define USB_PHY_V33           (1u << 4)
#define UDP_PUE_10K           (1u << 0)
#define USB_IOEN              (1u << 5)
#define FLASH_STATR_BOOT_MODE (1u << 0)
#define FLASH_KEY1            1u
#define FLASH_KEY2            2u
#define CR_LOCK_Set           1u
#define PA4                   4
#define FUN_HIGH              1
#define FUN_LOW               0
#define GPIO_CFGLR_OUT_10Mhz_PP 1

static inline void SystemInit(void) {}
static inline void funGpioInitAll(void) {}
static inline void USBFSSetup(void) {}
static inline void NVIC_SystemReset(void) {}
static inline void Delay_Ms(unsigned ms) { (void)ms; }
static inline void funDigitalWrite(unsigned pin, unsigned level)
{
	(void)pin; (void)level;
}
static inline void funPinMode(unsigned pin, unsigned mode)
{
	(void)pin; (void)mode;
}
