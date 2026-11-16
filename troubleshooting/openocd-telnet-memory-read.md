# OpenOCD telnet: `dump_image`/`mdw` produce no output (0-byte file)

Reading a halted ESP32-S3's memory over OpenOCD's **telnet console** (port
4444) silently returns nothing — `halt` looks fine, but `mdw` prints no words
and `dump_image` writes a 0-byte file. All of it is confirmed against the
Espressif OpenOCD 0.12.0 fork driving the CrowPanel's USB-Serial-JTAG.

## Symptom

Over the telnet console, `halt` returns `Target halted, PC=…`, but:

- `mdw <addr> <count>` prints only the command echo, no memory words.
- `dump_image <…>` creates the output file but leaves it **0 bytes**.

So the framebuffer read in `tools/screenshot.py` comes back empty.

## Root cause

Several independent quirks, each of which alone breaks a naive client (for
context: an earlier on-device **serial pixel transfer** was tried and
abandoned — the device hung at startup with it compiled in and the console
produced 0 bytes, so the read is over JTAG):

1. **The prompt is `> `**, not `-> `. (Upstream OpenOCD docs and many examples
   assume `-> `; the telnet server in this build sends `> ` — see
   `src/server/telnet_server.c`.) A client waiting for `-> ` never sees a
   prompt and times out.

2. **`dump_image` is `dump_image <filename> <address> <size>`** — the filename
   comes **first** (see `handle_dump_image_command` in `src/target/target.c`).
   Passing `address size filename` makes OpenOCD treat the address as the
   filename and write nothing.

3. **Do not call `init`.** `init` performs a **hardware reset**, which wipes
   the kept-alive screenshot buffer before it is read. The target is already
   examined at OpenOCD startup (the `Examination succeed` lines), so `halt`
   alone stops the running CPU.

4. **The console prints a `> ` prompt after *each* line** of a multi-line
   command's output (e.g. `halt` emits one `> ` per status line). Matching the
   *first* prompt returns a partial response early and leaves the rest in the
   buffer, so the next command reads stale data.

5. **`dump_image` is silent for the whole read.** It echoes the command, then
   goes quiet for the multi-second memory read, then prints `dumped N bytes`.
   A "read until quiet" client mistakes the mid-read silence for completion and
   returns before the file is written.

6. **The buffer lives in PSRAM (`0x3C000000+`), not internal SRAM.** Probing
   `mdw 0x3fc80000` (dram0) returns nothing on this board; the LVGL snapshot
   buffer allocated with PSRAM enabled is at a `0x3C…` address. Reading a
   non-existent region is what makes `mdw` print nothing.

## Fix

`tools/screenshot.py` handles all six:

- prompt-independent: it **drains until a quiet period** (no data for ~0.6 s)
  instead of matching a prompt string;
- `dump_image {outfile} 0x{addr:x} {size}` (filename first);
- no `init` — just `halt` → `dump_image` → `resume`;
- `dump_image` completion is detected by **polling the file size** (until it
  equals `bytes`), not by the console, so the mid-read silence is irrelevant;
- the address/size come from the device's own log line, which is a PSRAM
  address.

The working launch (Espressif fork, built-in USB-Serial-JTAG driver — brew's
upstream 0.12.0 lacks it). Build the fork once:

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release -Duse_internal_jimtcl=ON -DGCC_WERROR=OFF
cmake --build build -j
```

(`GCC_WERROR=OFF` silences an AppleClang VLA-folding warning in
`src/target/xtensa/xtensa.c`; if a stale directory blocks
`git submodule update`, re-clone `jimtcl`.) The fork is built, not installed,
and its config tree sits at `<fork>/tcl` with nothing next to the
`build/openocd` binary, so `-s` must point at it explicitly:

```sh
<fork>/build/openocd -s <fork>/tcl \
    -f interface/esp_usb_jtag.cfg -f target/esp32s3.cfg
```

End to end on the reference CrowPanel (verified 2026-11-15 against a fork built
at `~/projects/openocd-esp32`):

```sh
OPENOCD="$HOME/projects/openocd-esp32/build/openocd \
  -s $HOME/projects/openocd-esp32/tcl \
  -f interface/esp_usb_jtag.cfg -f target/esp32s3.cfg"
.venv/bin/python tools/screenshot.py /dev/cu.usbmodem1101 /tmp/shot.png \
    --reset --openocd-cmd "$OPENOCD"
```

- `--reset` sends the DTR/RTS pulse, so the panel re-boots and re-arms its
  `screenshot_after` capture — the run is self-contained (no hand-pressing RESET).
- `--openocd-cmd` is split on whitespace, so the fork's path must contain no
  spaces.
- The RGB565→RGB888 decode must honour `LV_COLOR_16_SWAP`: the device logs
  `swap=` in the capture line, and when it is 1 the pixel is stored
  **low-byte-first** (`p = data[i] | (data[i + 1] << 8)`). Getting the swap
  backwards renders a magenta background instead of the dark theme.
- The capture point is reproducible *within a build*: with `mock: true` the
  state at the `screenshot_after` mark is the same across boots, so capturing
  before and after a change and comparing the two buffers is a usable render
  regression gate (two builds that should look alike diff to **0 differing
  pixels**). Cross-build comparisons need care — see
  [screenshot-capture-mock-tick-skew.md](screenshot-capture-mock-tick-skew.md).

## Prevention

- Drive OpenOCD over the **telnet console**, not `-c "cmd"` chaining — the
  `-c` form exits early after `init` in this build.
- Verify a read with a known-good PSRAM address (`mdw 0x3c000000 4` prints
  real words) before debugging the client; if it prints nothing, the target
  isn't halted or the address is in a non-existent region.
- Re-check the prompt/`dump_image`-order assumptions when upgrading OpenOCD.
