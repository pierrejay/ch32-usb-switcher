# ch32-usb-switcher

A USB pass-through that can cut power to whatever is plugged into it, from the command
line. A CH32X035 drives the enable input of a load switch on the downstream VBUS rail
and exposes it as a **driverless HID device**.

```sh
./host/usbswitch off       # cut power to the downstream port
./host/usbswitch on
./host/usbswitch status    # -> on | off
./host/usbswitch toggle
```

No driver, no admin rights, nothing to install on Windows or macOS. On Linux you need
one udev rule for non-root access to `/dev/hidraw*` — see `udev/`.

## Why HID

HID is the only USB class that is genuinely driverless everywhere. CDC needs an `.inf`
on older Windows; a vendor class needs WinUSB installed or WCID descriptors. HID needs
nothing.

The interface is declared on a **vendor-defined usage page**, with no keyboard or mouse
collection. That is deliberate: a device that declares a Generic Desktop usage gets
claimed by the OS input stack, which on macOS means an Input Monitoring permission
prompt and on Windows means the reports are read as keystrokes.

The command is a single **FEATURE report over EP0** — one byte, `0` = off, `1` = on.
`SET_REPORT` commands the state, `GET_REPORT` returns the state actually being driven
on the pin, so the host can read back rather than assume. The interrupt IN endpoint in
the descriptors exists only because the HID class specification requires every HID
interface to declare one; this firmware never sends on it.

## Behaviour on the wire

| direction | transfer | payload |
|---|---|---|
| host → device | `SET_REPORT(feature, id 1)` | `{0x01, 0x00 or 0x01}` |
| device → host | `GET_REPORT(feature, id 1)` | `{0x01, current state}` |

hidapi puts the report ID in byte 0 of the buffer and transfers it as part of the
control payload, so every exchange is two bytes. An unknown report ID is rejected in
`HandleHidUserSetReportSetup`, so a stray control transfer can never reach the switch.

## Power-on behaviour

The load switch's enable input has an **external pull-up**, so the downstream port is
powered whenever the MCU is dead, held in reset, or has not configured the pin yet.
The firmware therefore never has to keep the load alive — it only has to avoid pulling
the line low by accident.

That constrains the bring-up order in `main()`:

```c
funDigitalWrite(SWITCH_PIN, SWITCH_ON);              // park the data register HIGH...
funPinMode(SWITCH_PIN, GPIO_CFGLR_OUT_10Mhz_PP);     // ...then let the pin drive
```

The reset value of the output data register is 0. Configuring the pin first and writing
second would drive the enable line low for a few cycles and blink the downstream port
off on **every** MCU reset. Between reset and this point the pin is high-Z and the
pull-up holds the switch on, so the line is never released long enough to matter.

## Switching happens outside the interrupt

`HandleHidUserReportOutComplete` runs inside the USB interrupt, in the middle of the
very control transfer that commanded the change. It only latches the request; `main()`
performs the GPIO write. Switching VBUS from the handler would put the load transient
inside the window where that transfer still has to be acknowledged — so a droop on the
rail could take down the link that was carrying the command.

(The reference board uses a load switch with slew-rate control, so the inrush is tame.
The split costs nothing and removes the failure mode regardless.)

## Layout

| path | what |
|---|---|
| `usb_switcher.c` | the whole firmware: four HID hooks and a main loop |
| `usb_config.h` | USB identity and the hand-laid descriptor bytes |
| `funconfig.h` | ch32fun build configuration (clock, 5 V mode, no printf) |
| `host/` | the hidapi CLI |
| `tests/` | host-side descriptor consistency checks |
| `ldscript/` | linker script; full 20 KiB SRAM (no PIOC here) |
| `udev/` | Linux rule for non-root hidraw access |
| `sdk/ch32fun` | pinned ch32fun submodule; the USB stack is its `extralibs/fsusb.h` |

## Build

```sh
git submodule update --init
make                # firmware -> usb_switcher.bin
make host           # host CLI  -> host/usbswitch
make test           # descriptor checks, no hardware needed
make flash          # via the USB bootloader: hold BOOT while plugging in (needs wchisp)
make cv_flash       # via minichlink and a WCH-Link / tapioca probe
```

The toolchain prefix is auto-detected (`riscv-wch-elf`, `riscv-none-embed`,
`riscv64-unknown-elf`, …); override with `make PREFIX=...`. hidapi is needed only for
the host CLI (`brew install hidapi` / `apt install libhidapi-dev`).

## Run the descriptor checks

USB descriptors fail **silently**: a wrong `wTotalLength` or a stale `bNumInterfaces`
does not break the build, it just means the device never enumerates, with no diagnostic
anywhere. `make test` compiles the real `usb_config.h` on the host and checks every
field that has to be kept in sync by hand — the length chain, the interface and
endpoint counts against `FUSB_CONFIG_EPS`, the HID `wDescriptorLength` against the
report descriptor, collection balance, and that the usage page is not Generic Desktop.

Run it after touching `usb_config.h`. It is much cheaper than bisecting a device that
does not show up.

## Gotchas

- **`FUNCONF_USE_5V_VDD` in `funconfig.h` must match the board.** It changes the x035's
  USB/PD front-end configuration; it is set to 0 (3.3 V) here. Note that the ch32fun
  example's `FUNCONF_5V_OPERATION` is a red herring — that macro does not exist in the
  SDK and `FUSB_5V_OPERATION` is read nowhere in `fsusb.c`.
- **`fsusb.h` includes `fsusb.c`.** Include it from exactly one translation unit; do not
  add it to the source list.
- **The entry point is `USBFSSetup()`.** The older standalone copy of the driver bundled
  in `examples_x035/usbdevice/` calls it `FSUSBSetup()`; the maintained one in
  `extralibs/` — which is what this project uses — does not.
- **The USB identity is a placeholder.** `1209:0001` uses the pid.codes community VID.
  Register your own product ID there before distributing hardware, and update
  `usb_config.h`, `host/usbswitch.c` and the udev rule together.
- **`SWITCH_PIN` is `PB12`** to match the WeAct board. Override at build time with
  `make EXTRA_CFLAGS=-DSWITCH_PIN=PAxx`.

## Status

The firmware builds clean (2.8 KB flash, 2.2 KB RAM) and the descriptor set is verified
host-side, but **none of this has been run against real hardware yet** — no board was
available. Enumeration and the actual switching still need a bench check.
