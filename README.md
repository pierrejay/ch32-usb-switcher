# ch32-usb-switcher

<img src="hardware/pcb_3d_top.png" alt="The switcher PCB, top view" width="400">

A small dongle that plugs into a USB-A port and switches the power of whatever is plugged
into its USB-C port, from the command line.

```sh
usbswitch off       # cut power to the USB-C port
usbswitch on
usbswitch toggle
usbswitch status    # -> on | off
```

It is meant for light loads (current limit around 1.5 A) and two jobs:

- **Scripted power cycling** while developing a USB device: test what a flash write does
  when the power drops in the middle of it, run a reboot loop overnight, etc.
- **Turning a device on and off on demand**, without hunting for a hub with real per-port
  power switching. Those are rare, often badly documented, and `uhubctl` support is
  hit-and-miss.

The board costs a few euros to make (under €10 each).

## Hardware

```
USB-A ── CH334P hub ──┬── CH32X035 (the controller, an HID device)
                      └── MT9700 load switch ── USB-C (your device)
```

The data lines pass straight through a cheap WCH hub. Both the MCU and your device are
ordinary devices behind that hub, so there is nothing special to the pass-through: your
device enumerates as if it were plugged in directly. The MCU drives the load switch's
enable pin (`PA4`).

- **The port is on by default.** The enable pin is pulled up to VBUS, so the port is
  powered when the MCU is dead, held in reset or not flashed yet.
- **Current:** the MT9700's limit is set by R3 (4.7 kΩ, about 1.5 A), and the USB-C port
  advertises 1.5 A to the device through its CC resistors.
- An LED shows the port state. Both USB ports have ESD protection (USBLC6).

The MCU runs straight from 5 V.

The board fits the cheapest fabrication options: 4 layers with the standard 7628
stackup. [`hardware/`](hardware/) has the EasyEDA Pro project, the schematic (PDF), 3D
renders and an [interactive BOM](hardware/interactive_bom.html) (download it and open it
in a browser; GitHub only shows the source).

## Usage

With several dongles plugged in, pick one by a prefix of its serial number (the chip's
unique ID). The CLI refuses to guess:

```sh
usbswitch list
usbswitch -s 7a3c off
```

`-q` silences the output; the exit code still says whether the port ended up in the
requested state. `usbswitch is-on` exits 0 if the port is on and 2 if it is off.

The device is a vendor-defined HID, so it needs no driver on any OS. On Linux, install
the udev rule in [`udev/`](udev/) to use it without root.

## Build and flash

The firmware is built on [ch32fun](https://github.com/cnlohr/ch32fun), included as a
submodule. You need a RISC-V GCC (detected automatically) for the firmware,
[hidapi](https://github.com/libusb/hidapi) for the CLI, and
[wchisp](https://github.com/ch32-rs/wchisp) for flashing.

```sh
git submodule update --init
make            # firmware + CLI
make test       # USB descriptor checks, no hardware needed
```

**No probe is ever needed.** A blank CH32X035 boots straight into its ROM USB bootloader,
so the first flash is just:

```sh
make flash
```

After that, the firmware can reboot itself into the bootloader on command:

```sh
make userflash               # or: make userflash SERIAL=7a3c
```

The board exposes SWD pads (`make FLASHER=minichlink flash`), but you should never
need them.

## Notes

- **USB IDs:** `1209:0001` is a placeholder on the pid.codes community VID. Get your own
  PID before distributing hardware, and change it in `usb_config.h`, `cli/usbswitch.c`
  and the udev rule.
- **Protocol:** a single HID feature report, ID 1, one byte: `0` = off, `1` = on.
  Reading it back returns the state actually driven on the pin. Report ID 2 carries an
  8-byte magic value and reboots the board into its bootloader.
- **5 V USB:** ch32fun applies the 3.3 V USB transceiver settings on the CH32X035 even at
  5 V, and the board then fails to enumerate. The firmware corrects this itself
  (`usb_apply_5v_phy()`). The upstream fix is in [`patches/`](patches/).
- Tested on macOS. Not tested yet: Windows, and two dongles plugged in at the same time.

## License

MIT, see [`LICENSE`](LICENSE). This covers the firmware, the CLI and the hardware files.
