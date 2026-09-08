# ch32-usb-switcher

A USB pass-through that can cut power to whatever is plugged into it, from the command
line. A CH32X035 drives the enable input of a load switch on the downstream VBUS rail
and exposes it as a **driverless HID device**.

```sh
usbswitch list             # every switcher plugged in, with its serial
usbswitch off              # cut power to the downstream port
usbswitch on
usbswitch status           # -> on | off
usbswitch toggle
usbswitch -s A1B2 off      # pick one board by a prefix of its serial
```

No driver, no admin rights, nothing to install on Windows or macOS. On Linux you need
one udev rule for non-root access to `/dev/hidraw*` — see `udev/`.

## Boards

| `BOARD=` | supply | switch pin | what it is |
|---|---|---|---|
| `reference` *(default)* | **5 V** | `PA4` | the switcher PCB |
| `weact` | 3.3 V | `PB12` | WeAct CH32X035 dev board; the on-board LED stands in for the load switch |

The supply voltage is not a label — it selects the USB transceiver configuration (see
[5 V operation](#5-v-operation)). **Flashing the 3.3 V build onto the 5 V board drives
D+/D- out of spec.** That is why each variant builds into its own directory and carries
its board name in the filename:

```
build/reference/usb-switcher-reference.bin
build/weact/usb-switcher-weact.bin
```

## Telling several switchers apart

Each board reports its chip's 96-bit factory unique ID (`ESIG->UID0..2`) as the USB
serial, 24 hex characters, built at boot by `usb_serial_init()`. A compile-time constant
would make every board identical, and `hid_open(vid, pid, NULL)` would then pick an
arbitrary one — which, on a tool that cuts power to real hardware, is the wrong kind of
surprise.

The full ID is used rather than a fold of it: dies from the same wafer share large parts
of the value, so truncating invites collisions between exactly the boards most likely to
end up on one desk. The CLI matches on a **prefix**, case-insensitive, so nobody types 24
characters:

```sh
$ usbswitch list
7A3C91E0F45B2D8814009E22  CH32 USB Switcher
5B1204FFA9330C7712008D41  CH32 USB Switcher

$ usbswitch -s 7a3c off
```

With several boards attached and no `-s`, the CLI **refuses and lists the candidates**
rather than guessing.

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
| `usb_switcher.c` | the whole firmware: four HID hooks, the serial builder and a main loop |
| `board_config.h` | per-board wiring (pin, active level); the Makefile parameterises it |
| `usb_config.h` | USB identity and the hand-laid descriptor bytes |
| `funconfig.h` | ch32fun build configuration (clock, 5 V mode, no printf) |
| `cli/` | the hidapi CLI |
| `tests/` | host-side descriptor consistency checks |
| `ldscript/` | linker script; full 20 KiB SRAM (no PIOC here) |
| `udev/` | Linux rule for non-root hidraw access |
| `patches/` | upstream ch32fun fixes, **not applied** — see that README for why |
| `sdk/ch32fun` | pinned ch32fun submodule; the USB stack is its `extralibs/fsusb.h` |

## Build

```sh
git submodule update --init
make help                # the full menu, with the options currently in effect
make                     # firmware + CLI (everything)
make BOARD=weact         # the same, for the dev board
make cli                 # host tool       -> cli/usbswitch
make test                # descriptor checks, no hardware needed
```

### Flashing

Three routes, deliberately independent of one another:

| command | how it reaches the chip | when |
|---|---|---|
| `make userflash` | the running firmware reboots itself into the ROM bootloader on a HID command, then `wchisp` flashes | **the normal route for the dongle** — no button, no probe |

| `make flash` | `wchisp` over the ROM bootloader | board already in ISP mode (BOOT held at power-up) |
| `make FLASHER=minichlink flash` | a WCH-Link / tapioca probe on the RVSWD pads | recovery: works regardless of what the chip is running, or whether USB works at all |

`make minichlink` builds that tool from the submodule (it needs libusb). Building it does
not dirty `sdk/ch32fun` — upstream's own `.gitignore` covers the binary.

`userflash` polls for the bootloader rather than sleeping and hoping, and gives up after
`BOOTLOADER_TIMEOUT` seconds (15 by default) naming the two ways out. Note that
`wchisp probe` exits 0 even when it finds nothing, so the presence test is `wchisp info`,
which actually opens the chip.

The toolchain prefix is auto-detected (`riscv-wch-elf`, `riscv-none-embed`,
`riscv64-unknown-elf`, …); override with `make PREFIX=...`. hidapi is needed only for
the host CLI (`brew install hidapi` / `apt install libhidapi-dev`).

This project does **not** use `ch32fun.mk`'s build rules. That file is written for
single-file examples, where `TARGET` is both the output name and the source basename, so
it cannot produce one artefact per board. The submodule is still the source of the SDK;
only the recipes are ours.

## Run the descriptor checks

USB descriptors fail **silently**: a wrong `wTotalLength` or a stale `bNumInterfaces`
does not break the build, it just means the device never enumerates, with no diagnostic
anywhere. `make test` compiles the real `usb_config.h` on the host and checks every
field that has to be kept in sync by hand — the length chain, the interface and
endpoint counts against `FUSB_CONFIG_EPS`, the HID `wDescriptorLength` against the
report descriptor, collection balance, that the usage page is not Generic Desktop, and
that every declared endpoint has a matching `FUSB_EPn_MODE` of the right direction.

Run it after touching `usb_config.h`. It is much cheaper than bisecting a device that
does not show up.

## Gotchas

- **`FUNCONF_USE_5V_VDD` must match the board**, and ch32fun will *not* do it for you.
  See [5 V operation](#5-v-operation) below — this is the one setting that can push
  D+/D- out of spec if it is wrong.
- **Declaring an endpoint in the descriptors is not enough — set `FUSB_EPn_MODE` too.**
  fsusb only enables the endpoint in hardware under `#if FUSB_EPn_MODE`, and it defaults
  to 0. Without it the endpoint exists on paper and not in silicon: the host gets no
  handshake at all on its polls, not even a NAK, and drops the device after a few
  timeouts. It does *not* show up as "fails to enumerate" — the device works, then
  vanishes mid-session, because macOS only starts polling an interrupt endpoint once a
  client opens the device. `make test` now checks this. Note `1` = `USBFS_EP_TX` = the IN
  direction; the "IN -1, OUT 1" comment at `fsusb.h:419` is wrong, the enum at
  `fsusb.h:375` is authoritative.
- **`fsusb.h` includes `fsusb.c`.** Include it from exactly one translation unit; do not
  add it to the source list.
- **The entry point is `USBFSSetup()`.** The older standalone copy of the driver bundled
  in `examples_x035/usbdevice/` calls it `FSUSBSetup()`; the maintained one in
  `extralibs/` — which is what this project uses — does not.
- **Don't copy `FUSB_5V_OPERATION` from the `examples_x035` config.** That macro and the
  `FUNCONF_5V_OPERATION` it reads exist nowhere else in the SDK; the name `fsusb.c`
  actually looks at is `FUSB_VDD_5V`.
- **The USB identity is a placeholder.** `1209:0001` uses the pid.codes community VID.
  Register your own product ID there before distributing hardware, and update
  `usb_config.h`, `cli/usbswitch.c` and the udev rule together.
- **The pin and supply come from `BOARD=`**, not from editing sources. `board_config.h`
  holds the defaults and documents the coupling between the active level and the external
  pull-up: they are what make the board fail safe (dead MCU ⇒ port powered), so inverting
  one without the other quietly removes that property.

## 5 V operation

The CH32X035 runs from 2 V to 5.5 V, and USB signalling has to stay at 3.3 V levels
either way. Two `AFIO_CTLR` fields change with the supply:

| field | 3.3 V | 5 V |
|---|---|---|
| `USB_PHY_V33` (bit 6) — "USB transceiver PHY output and pull-up limiter configuration" | set | **cleared** |
| `UDP_PUE` (bits 3:2) — D+ pull-up | `1K5` | **`10K`** |

Setting `USB_PHY_V33` tells the transceiver its supply is already at signalling level, so
it drives straight through; leaving it set on a 5 V rail drives D+/D- out of spec. And
the pull-up terminates to VDD, so 1.5 kΩ to 5 V would park D+ well above the idle window
the host expects — hence 10 kΩ instead.

**ch32fun does not implement this for the x035.** In `extralibs/fsusb.c` the `CH32X03x`
branch has its `FUSB_VDD_5V` case commented out — it has been that way since the file was
added — and unconditionally applies the 3.3 V configuration. Defining
`FUNCONF_USE_5V_VDD 1` on its own therefore changes nothing. `patches/` carries the
upstream fix, deliberately unapplied; see that README.

So this firmware re-applies the 5 V variant itself, in `usb_apply_5v_phy()`, immediately
after `USBFSSetup()` — the only place it can go, since setup writes `AFIO->CTLR` itself
and would overwrite anything done earlier. That leaves a few microseconds where D+ is
pulled up through 1.5 kΩ, orders of magnitude below the host's attach debounce.

`BOARD=reference` sets it; `BOARD=weact` clears it. For a one-off board:

```sh
make EXTRA_CPPFLAGS=-DFUNCONF_USE_5V_VDD=1
```

The generated code has been checked in the disassembly (`andi -208` / `ori 136` on
`AFIO->CTLR`, i.e. clear `UDM_PUE`/`UDP_PUE`/`USB_PHY_V33`, then set `UDP_PUE_10K` and
`USB_IOEN`) but, like the rest of this repo, **has not been run on hardware**.

Unrelated but adjacent: `USBPD_PHY_V33` and `USBPD_IN_HVT` (bits 8 and 9) do the same job
for the USB-PD transceiver on PC14/PC15. This firmware does not use PD, so it leaves them
alone.

## Status

Verified on the production dongle (5 V, PA4, behind its WCH hub) and on a WeAct dev
board, on macOS:

- enumerates as `1209:0001`, `PrimaryUsagePage = 255` (not claimed by the OS input
  stack, so no Input Monitoring prompt); the report descriptor read back by the host is
  byte-identical to `SwitchRepDesc`
- the **5 V transceiver path** works — `usb_apply_5v_phy()` is what makes the dongle
  enumerate at all
- the serial is the chip's own unique ID, and two boards on hand differ only in the
  middle of the value: they share `ABCD` and `BDF0` at the end of their UID words. Leading
  with the populated words is what keeps a short prefix discriminating
- `SET_REPORT` / `GET_REPORT` both work, ~2500 transactions with zero failures, zero
  wrong states and a stable IOKit `sessionID`
- **switching a real load** on PA4, with the switcher surviving its own VBUS transient
  without a USB reset

### Recovery, tested by pulling the plug

The bootloader round trip holds up under abuse:

- yank the dongle right after it reboots into the bootloader → it comes back running the
  application
- yank it *while `wchisp` is erasing the flash* → it restarts in bootloader mode (there is
  no application left to run) and `make userflash` recovers it. The reboot request fails,
  since there is no HID device to send it to; make is told to ignore that, and the wait
  finds the board already sitting in its bootloader

So the worst realistic case — empty flash, no application — is self-recovering over USB
alone. `FLASHER=minichlink` through the RVSWD pads remains the backstop for anything that
leaves USB dead.

Not exercised: two switchers plugged in at once. The per-chip serial and the CLI's
ambiguity refusal have only been run against one board at a time.
