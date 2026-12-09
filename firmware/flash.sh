#!/bin/bash
# Flash the Knobbi over USB without the BOOT button: the running firmware hands USB to the chip's
# USB-Serial/JTAG (knobctl bootloader), then esptool resets it into the ROM and writes the whole build. Run `idf.py build` first,
# in a shell with ESP-IDF exported (. ~/esp/esp-idf/export.sh). macOS only (uses ioreg).
set -euo pipefail
cd "$(dirname "$0")/build"
KNOBCTL="${KNOBCTL:-$(command -v knobctl || echo "$HOME/.local/bin/knobctl")}"

usj() { ioreg -p IOUSB -w0 | grep -q "USB JTAG/serial debug unit@"; }

if ! usj; then
  if ioreg -p IOUSB -w0 | grep -q "Knobbi@"; then
    "$KNOBCTL" bootloader   # the firmware hands USB to the chip's USB-Serial/JTAG
  else
    echo "Kein Knobbi am USB. Stecker am Board drehen oder BOOT halten und einschalten." >&2
    exit 1
  fi
fi
for _ in $(seq 1 30); do usj && break; sleep 1; done
usj || { echo "Der Knobbi ist nicht als USB-JTAG aufgetaucht." >&2; exit 1; }
sleep 1
PORT="$(ls /dev/cu.usbmodem* | head -1)"
# As on a fresh board: esptool resets into the ROM download mode over DTR/RTS and back into the
# firmware afterwards. flash_args includes otadata, so the board boots this build even if an OTA
# update had switched it to the other slot.
python -m esptool --chip esp32s3 -p "$PORT" -b 460800 --before default_reset --after hard_reset write_flash "@flash_args"
