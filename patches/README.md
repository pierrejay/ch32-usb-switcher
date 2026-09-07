# patches/

Upstream fixes for [ch32fun](https://github.com/cnlohr/ch32fun), kept here as patch files
rather than applied to the submodule.

**They are deliberately NOT applied.** `sdk/ch32fun` stays byte-identical to its pinned
upstream commit, so a fresh `git submodule update --init` always produces the same build.
If the 5 V fix lived in the submodule instead, a clone that skipped the patch would
silently produce a 3.3 V binary for a 5 V board — which drives D+/D- out of spec. The
firmware therefore carries its own equivalent (`usb_apply_5v_phy()` in `usb_switcher.c`),
which cannot be lost that way.

These exist to be turned into a pull request, and to document precisely what upstream
gets wrong.

## `0001-fsusb-implement-the-5V-VDD-path-on-CH32X03x.patch`

Two things, both in `extralibs/`:

**`fsusb.c` — the 5 V branch for the x035 is commented out.** It has been since the file
was added, so `FUSB_VDD_5V` does nothing on this part: the 3.3 V transceiver
configuration is applied unconditionally (`USB_PHY_V33` set, D+ pulled up through 1.5 kΩ).
On a 5 V rail that drives D+/D- out of spec and parks D+ above the host's idle window.

The patch restores the branch and fixes its guard. The original was `#ifdef FUSB_VDD_5V`,
which is true whenever the macro is *defined* — including `#define FUSB_VDD_5V 0`, the
value every project that does not want 5 V sets. That is very likely why it was disabled:
as written it would have broken every 3.3 V build that declared the macro. `#if
defined(X) && X` is the correct form.

**`fsusb.h` — the `endpoint_mode` comment is wrong.** It reads `// IN -1, OUT 1, OFF 0`,
but the enum four lines up is `USBFS_EP_RX = -1, USBFS_EP_TX = 1, USBFS_EP_RTX = 2`, and
the code keys on TX/RX. TX is the IN direction, so the comment has IN and OUT inverted.

## Applying one by hand

```sh
git -C sdk/ch32fun apply ../../patches/0001-....patch
```

Remember that `git submodule update` will discard it. Nothing in the build depends on it.
