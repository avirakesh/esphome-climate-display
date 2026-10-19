#!/usr/bin/env python3
"""Capture a screenshot of an ESPHome device's LVGL screen over JTAG.

The device must be built with the climate_display widget's
``screenshot_after: <seconds>`` option. That many seconds after boot the
device snapshots the active LVGL screen into a buffer it keeps alive (never
frees) and logs where it lives::

    screenshot ready: addr=0x3c0a1234 w=480 h=480 stride=960 cf=rgb565 swap=1 bytes=460800

This script:
  1. reads that log line over the serial console (to learn the address),
  2. halts the CPU over JTAG (OpenOCD, on the device's USB-Serial-JTAG),
  3. reads the buffer back and writes it out as a PNG.

No on-device PNG encoding and no serial data transfer — the pixels come out
over JTAG, and the device is resumed (kept running) afterwards.

Usage:
    python3 tools/screenshot.py /dev/cu.usbmodem1101 out.png
    python3 tools/screenshot.py COM5 out.png --openocd-cmd "openocd -f ... -f ..."

Requires: pip install pyserial, and OpenOCD with ESP32-S3 USB-JTAG support.
The ``--openocd-cmd`` must be the full OpenOCD invocation for the device
(interface + target config); a bare ``openocd`` has no target configured.
"""

import argparse
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

try:
    import serial
except ImportError:
    sys.exit("pyserial is required: pip install pyserial")

# Matches the device's log line (see screenshot.cpp).
SHOT_RE = re.compile(
    r"screenshot ready:\s*addr=(0x[0-9a-fA-F]+)\s+w=(\d+)\s+h=(\d+)\s+"
    r"stride=(\d+)\s+cf=(\w+)\s+swap=(\d+)\s+bytes=(\d+)"
)

def read_screenshot_info(port: str, baud: int, timeout: float, reset: bool = False) -> dict:
    """Read the console log until the 'screenshot ready' line; return a dict.

    If ``reset`` is set, a DTR/RTS reset pulse is sent first — the ESP32-S3
    native USB-Serial-JTAG honours it — so the device re-boots and re-captures,
    making the run self-contained (no need to tap RESET by hand). Returns an
    empty dict if the line is not seen within ``timeout``.
    """
    with serial.Serial(port, baud, timeout=0.5) as s:
        if reset:
            s.dtr, s.rts = False, True
            time.sleep(0.1)
            s.dtr, s.rts = True, False
            time.sleep(0.1)
            s.reset_input_buffer()
        deadline = time.monotonic() + timeout
        buf = b""
        while time.monotonic() < deadline:
            chunk = s.read(1024)
            if chunk:
                buf += chunk
                if len(buf) > 65536:  # bound memory; the line is short
                    buf = buf[-32768:]
                m = SHOT_RE.search(buf.decode("utf-8", "replace"))
                if m:
                    return {
                        "addr": int(m.group(1), 16),
                        "w": int(m.group(2)),
                        "h": int(m.group(3)),
                        "stride": int(m.group(4)),
                        "cf": m.group(5),
                        "swap": int(m.group(6)),
                        "bytes": int(m.group(7)),
                    }
    return {}


class OpenocdConsole:
    """A minimal client for OpenOCD's telnet console.

    OpenOCD's telnet console in this build prints a ``> `` prompt after *each*
    line of a multi-line command's output (e.g. ``halt``), so matching the first
    prompt returns a partial response early. Instead we read until a quiet
    period (no data for ``quiet`` seconds), which marks the end of the command's
    output no matter how many prompts appear.
    """

    def __init__(self, host: str, port: int, timeout: float = 20.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(0.25)  # short: the drain loop polls for quiet

    def drain(self, quiet: float = 0.6, timeout: float = 30.0) -> str:
        """Read until a quiet period (no data for ``quiet`` s) or ``timeout``."""
        out = b""
        deadline = time.monotonic() + timeout
        last = time.monotonic()
        while time.monotonic() < deadline:
            try:
                chunk = self.sock.recv(4096)
            except socket.timeout:
                chunk = b""
            if chunk:
                out += chunk
                last = time.monotonic()
            elif out and (time.monotonic() - last) >= quiet:
                break
        return out.decode("utf-8", "replace")

    def cmd(self, command: str, quiet: float = 0.6, timeout: float = 30.0) -> str:
        self.sock.sendall(command.encode() + b"\n")
        return self.drain(quiet=quiet, timeout=timeout)

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def wait_for_port(host: str, port: int, timeout: float = 30.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with socket.create_connection((host, port), timeout=1.0):
                return True
        except OSError:
            time.sleep(0.5)
    return False


def parse_mdw(output: str, size: int) -> bytes:
    """Reconstruct a byte stream from OpenOCD ``mdw`` output.

    ``mdw`` prints 32-bit words in the target's (little-endian) endianness, so
    each printed word is packed back to 4 little-endian bytes.
    """
    words = []
    for line in output.splitlines():
        if ":" not in line:
            continue
        for tok in line.split(":", 1)[1].split():
            try:
                words.append(int(tok, 16))
            except ValueError:
                continue
    return b"".join(struct.pack("<I", w) for w in words)[:size]


def dump_via_openocd(info: dict, openocd_cmd: str, host: str, port: int) -> bytes:
    """Halt the CPU via OpenOCD and read ``info['bytes']`` at ``info['addr']``."""
    addr, size = info["addr"], info["bytes"]
    proc = subprocess.Popen(openocd_cmd.split(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        if not wait_for_port(host, port, timeout=30.0):
            raise RuntimeError(
                f"OpenOCD telnet port {port} did not come up — check --openocd-cmd / --telnet-port"
            )
        console = OpenocdConsole(host, port)
        try:
            console.drain()  # consume the banner
            # No 'init' here: it performs a hardware reset, which would wipe the
            # screenshot buffer before we read it. The target is already examined
            # at OpenOCD startup, so 'halt' alone stops the running CPU.
            console.cmd("halt")
            outfile = tempfile.NamedTemporaryFile(delete=False).name
            try:
                # 'dump_image <filename> <address> <size>'. It writes the file
                # only after the (multi-second) read finishes, so completion is
                # detected by polling the file size, not the console — the
                # console is silent for the whole read (a long gap that a
                # quiet-period read would mistake for "done").
                console.sock.sendall(f"dump_image {outfile} 0x{addr:x} {size}\n".encode())
                data = None
                deadline = time.monotonic() + 120
                while time.monotonic() < deadline:
                    if os.path.exists(outfile) and os.path.getsize(outfile) == size:
                        with open(outfile, "rb") as f:
                            data = f.read()
                        break
                    time.sleep(0.2)
                console.drain(timeout=15.0)  # consume the 'dumped N bytes' line
                if data is None:  # fallback: parse 'mdw' word output
                    count = (size + 3) // 4
                    data = parse_mdw(console.cmd(f"mdw 0x{addr:x} {count}", timeout=180.0), size)
            finally:
                try:
                    os.unlink(outfile)
                except OSError:
                    pass
            console.cmd("resume")  # keep the device running
            return data
        finally:
            console.close()
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


def rgb565_to_rgb(data: bytes, w: int, h: int, stride: int, swap: int):
    """Decode an RGB565 buffer into a list of RGB888 rows.

    ``swap`` mirrors the device's ``LV_COLOR_16_SWAP``: when it is 1 the 16-bit
    pixel is stored low-byte-first, so the second byte is the high byte.
    """
    rows = []
    for y in range(h):
        base = y * stride
        row = bytearray()
        for x in range(w):
            i = base + 2 * x
            p = data[i] | (data[i + 1] << 8) if swap else (data[i] << 8) | data[i + 1]
            r5, g6, b5 = (p >> 11) & 0x1F, (p >> 5) & 0x3F, p & 0x1F
            row.append((r5 << 3) | (r5 >> 2))
            row.append((g6 << 2) | (g6 >> 4))
            row.append((b5 << 3) | (b5 >> 2))
        rows.append(bytes(row))
    return rows


def write_png(path: str, w: int, h: int, rows) -> None:
    """Write an 8-bit RGB PNG (pure Python: zlib + struct, no PIL)."""
    raw = b"".join(b"\x00" + row for row in rows)  # filter type 0 per row

    def chunk(typ: bytes, payload: bytes) -> bytes:
        body = typ + payload
        return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)  # 8-bit, color type 2 (RGB)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def main() -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("port", help="serial console port, e.g. /dev/cu.usbmodem1101 or COM5")
    ap.add_argument("out", nargs="?", default="screenshot.png", help="output PNG path")
    ap.add_argument("--baud", type=int, default=115200, help="console baud (nominal on USB-Serial-JTAG)")
    ap.add_argument(
        "--log-timeout", type=float, default=90.0, help="seconds to wait for the 'screenshot ready' log line"
    )
    ap.add_argument(
        "--reset",
        action="store_true",
        help="send a DTR/RTS reset pulse first so the device re-boots and re-captures "
        "(native USB-Serial-JTAG); makes the run self-contained",
    )
    ap.add_argument(
        "--openocd-cmd",
        default="openocd",
        help="full OpenOCD command with the ESP32-S3 interface/target -f files",
    )
    ap.add_argument("--telnet-host", default="127.0.0.1", help="OpenOCD telnet host")
    ap.add_argument("--telnet-port", type=int, default=4444, help="OpenOCD telnet port")
    args = ap.parse_args()

    print(f"reading console log on {args.port} for the screenshot address ...")
    info = read_screenshot_info(args.port, args.baud, args.log_timeout, reset=args.reset)
    if not info:
        print(
            "no 'screenshot ready' line seen. The device captures screenshot_after "
            "seconds after boot — make sure it is freshly booted and the console is "
            "emitting logs, then re-run.",
            file=sys.stderr,
        )
        return 1
    print(
        f"found buffer: addr=0x{info['addr']:08X} {info['w']}x{info['h']} "
        f"stride={info['stride']} swap={info['swap']} bytes={info['bytes']}"
    )

    print("reading the buffer over JTAG (OpenOCD) ...")
    data = dump_via_openocd(info, args.openocd_cmd, args.telnet_host, args.telnet_port)
    if data is None or len(data) < info["bytes"]:
        got = 0 if data is None else len(data)
        print(f"failed to read {info['bytes']} bytes over JTAG (got {got})", file=sys.stderr)
        return 1
    data = data[: info["bytes"]]

    rows = rgb565_to_rgb(data, info["w"], info["h"], info["stride"], info["swap"])
    write_png(args.out, info["w"], info["h"], rows)
    print(f"wrote {args.out} ({info['w']}x{info['h']})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
