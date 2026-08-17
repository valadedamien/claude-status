#!/usr/bin/env bash
# Flashes the pre-built Claude Status firmware onto a Waveshare
# ESP32-S3-Touch-LCD-3.49 over USB — no Arduino IDE/arduino-cli needed,
# just Python + esptool:
#
#   pip install esptool
#   ./flash.sh                  # auto-detects the port
#   ./flash.sh /dev/cu.usbmodem101   # or give it explicitly
#
# Rebuild these binaries from firmware/ClaudeStatusESP32/ whenever the
# firmware source changes — see firmware/prebuilt/README.md.
set -euo pipefail

cd "$(dirname "$0")"

PORT="${1:-}"
if [ -z "$PORT" ]; then
  CANDIDATES=(/dev/cu.usbmodem* /dev/cu.SLAB_USBtoUART* /dev/cu.wchusbserial*)
  FOUND=()
  for c in "${CANDIDATES[@]}"; do
    [ -e "$c" ] && FOUND+=("$c")
  done
  if [ "${#FOUND[@]}" -eq 1 ]; then
    PORT="${FOUND[0]}"
    echo "Using detected port: $PORT"
  elif [ "${#FOUND[@]}" -eq 0 ]; then
    echo "No ESP32 USB serial port found. Plug in the board, or pass the port explicitly:" >&2
    echo "  $0 /dev/cu.usbmodemXXXX" >&2
    exit 1
  else
    echo "Multiple candidate ports found, pass one explicitly:" >&2
    printf '  %s\n' "${FOUND[@]}" >&2
    exit 1
  fi
fi

# flash-mode/size/freq are all "keep": each .bin already has these baked
# into its own image header from the build (arduino-cli/esp-idf), and
# guessing wrong here corrupts the bootloader header enough to boot-loop
# the board (found the hard way — verified-correct data on flash, board
# stuck resetting on TG0WDT_SYS_RST before ever reaching app code).
python3 -m esptool \
  --chip esp32s3 \
  --port "$PORT" \
  --baud 921600 \
  --before default-reset \
  --after hard-reset \
  write-flash \
  --flash-mode keep \
  --flash-size keep \
  --flash-freq keep \
  0x0 bootloader.bin \
  0x8000 partitions.bin \
  0xe000 boot_app0.bin \
  0x10000 app.bin
