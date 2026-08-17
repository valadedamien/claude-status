# Pre-built firmware

Flash the board without installing Arduino IDE / arduino-cli / any
libraries — just Python and `esptool`. This exact content is also
downloadable as `ClaudeStatus-esp32.zip` from the
[latest release](https://github.com/valadedamien/claude-status/releases/latest)
if you don't want to clone the whole repo.

```sh
pip install esptool
./flash.sh                        # auto-detects the USB port
./flash.sh /dev/cu.usbmodem101    # or give it explicitly
```

Targets the Waveshare ESP32-S3-Touch-LCD-3.49 specifically (pins, QSPI
panel init, flash layout — see the main `firmware/README.md`). Four files,
each written at a fixed offset — this is exactly what `arduino-cli upload`
itself does under the hood, just without needing arduino-cli installed:

| File | Offset | What it is |
|---|---|---|
| `bootloader.bin` | `0x0` | ESP-IDF second-stage bootloader |
| `partitions.bin` | `0x8000` | Partition table (16M Flash, 3MB APP/9.9MB FATFS) |
| `boot_app0.bin` | `0xe000` | OTA boot selector (picks which APP partition to run) |
| `app.bin` | `0x10000` | The actual firmware |

**Don't pass explicit `--flash-mode`/`--flash-size`/`--flash-freq` values**
to `esptool write-flash` for this board — `flash.sh` uses `keep` for all
three, which tells esptool to leave each file's own embedded image header
alone. Guessing values here (even ones that look right, like matching the
Arduino IDE board menu's literal option names) can silently corrupt the
bootloader header enough to boot-loop the board on `TG0WDT_SYS_RST` before
it ever reaches app code, despite every byte on flash verifying correctly —
found this the hard way.

## Rebuilding

These binaries are a snapshot — nothing regenerates them automatically.
After changing anything under `firmware/ClaudeStatusESP32/`, rebuild with
arduino-cli (see `firmware/README.md` for the full toolchain setup) and
copy the four output files back in here:

```sh
FQBN="esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,CPUFreq=240,FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,UploadMode=default,UploadSpeed=921600"
arduino-cli compile --fqbn "$FQBN" \
  --build-property "compiler.c.extra_flags=-ffile-prefix-map=$HOME=/build" \
  --build-property "compiler.cpp.extra_flags=-ffile-prefix-map=$HOME=/build" \
  --output-dir /tmp/fwbuild ../ClaudeStatusESP32
# The --build-property flags keep your home directory out of embedded
# __FILE__/debug strings in the binary — see TROUBLESHOOTING.md. Don't skip
# them for a binary anyone else will download.

cp /tmp/fwbuild/ClaudeStatusESP32.ino.bin app.bin
cp /tmp/fwbuild/ClaudeStatusESP32.ino.bootloader.bin bootloader.bin
cp /tmp/fwbuild/ClaudeStatusESP32.ino.partitions.bin partitions.bin
# boot_app0.bin is generic (not sketch-specific) — only needs re-copying
# if you change PartitionScheme. Find the esp32 core's install path with:
arduino-cli compile --fqbn "$FQBN" --show-properties ../ClaudeStatusESP32 2>/dev/null | grep '^runtime.platform.path'
# then: cp <that path>/tools/partitions/boot_app0.bin boot_app0.bin
```
