"""Run the real Makefile against fake tools in an isolated temporary checkout.

No USB tool is executed, and neither the real CLI nor firmware is rebuilt here.
"""

import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--make", default="make")
    args = parser.parse_args()
    project = Path(__file__).resolve().parent.parent

    with tempfile.TemporaryDirectory(prefix="usbswitch-flash-test-") as temp:
        root = Path(temp)
        shutil.copyfile(project / "Makefile", root / "Makefile")
        (root / "cli").mkdir()
        (root / "cli/usbswitch").write_text(
            '#!/bin/sh\n'
            'printf "usbswitch %s\\n" "$*" >> calls\n'
            'exit "$MOCK_REBOOT_RC"\n'
        )
        (root / "wchisp-mock").write_text(r'''#!/bin/sh
printf 'wchisp %s\n' "$*" >> calls
case "$1" in
probe)
    i=$(cat probe-count 2>/dev/null || echo 0)
    echo $((i+1)) > probe-count
    if [ "$i" = 0 ]; then n="$MOCK_BEFORE"; else n="$MOCK_AFTER"; fi
    if [ "$n" = bad ]; then
        echo 'unrecognized probe output' >&2
        exit 1
    fi
    if [ "$n" = 1 ]; then suffix=; else suffix=s; fi
    echo "00:00:00 [INFO] Found $n USB device$suffix" >&2
    ;;
flash) exit 0;;
*) echo "unexpected fake wchisp invocation: $*" >&2; exit 99;;
esac
''')
        for name in ("cli/usbswitch", "wchisp-mock"):
            (root / name).chmod(0o755)

        probe = "wchisp probe"
        reboot = "usbswitch bootloader -s test"
        flash = "wchisp flash build/usb-switcher.bin"
        # name, target, initial count, subsequent count, reboot exit, success, calls
        cases = [
            ("bootloader already present", "userflash", 1, 1, 0, False, [probe]),
            ("wrong or ambiguous serial", "userflash", 0, 1, 1, False, [probe, reboot]),
            ("multiple bootloaders appear", "userflash", 0, 2, 0, False,
             [probe, reboot, probe]),
            ("unrecognized initial probe", "userflash", "bad", 1, 0, False, [probe]),
            ("bootloader never appears", "userflash", 0, 0, 0, False,
             [probe, reboot, probe]),
            ("unrecognized probe after reboot", "userflash", 0, "bad", 0, False,
             [probe, reboot, probe]),
            ("normal reboot and flash", "userflash", 0, 1, 0, True,
             [probe, reboot, probe, flash]),
            ("first flash without device", "flash", 0, 0, 0, False, [probe]),
            ("first flash with one device", "flash", 1, 1, 0, True, [probe, flash]),
            ("first flash with multiple devices", "flash", 2, 2, 0, False, [probe]),
            ("first flash with unknown output", "flash", "bad", 1, 0, False, [probe]),
        ]
        for name, target, before, after, reboot_rc, success, expected in cases:
            for filename in ("calls", "probe-count"):
                path = root / filename
                if path.exists():
                    path.unlink()
            env = os.environ.copy()
            # Do not inherit the parent make's targets, overrides or jobserver.
            for key in ("MAKEFLAGS", "MFLAGS", "MAKEOVERRIDES", "MAKEFILES"):
                env.pop(key, None)
            env.update(MOCK_BEFORE=str(before), MOCK_AFTER=str(after),
                       MOCK_REBOOT_RC=str(reboot_rc))
            result = subprocess.run(
                [args.make, "--no-print-directory", "-s",
                 "-o", "build/usb-switcher.bin", "-o", "cli", target,
                 "SERIAL=test", "FLASHER=wchisp", "BOOTLOADER_TIMEOUT=1",
                 "DETECTED_PREFIX=", f"WCHISP={shlex.quote(str(root / 'wchisp-mock'))}"],
                cwd=root, env=env, capture_output=True, text=True, timeout=10,
            )
            log = root / "calls"
            calls = log.read_text().splitlines() if log.exists() else []
            if calls != expected or (result.returncode == 0) != success:
                raise SystemExit(
                    f"FAIL: {name}\nexpected: {expected}\nactual: {calls}\n"
                    f"exit: {result.returncode}\n{result.stdout}{result.stderr}"
                )
        print(f"all {len(cases)} simulated flashing scenarios passed")


if __name__ == "__main__":
    main()
