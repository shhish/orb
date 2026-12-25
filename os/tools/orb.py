"""The Orb dev loop over USB: build, flash, watch, screenshot, poke.

    os/orb build|flash [project]      project defaults to device (or bench)
    os/orb logs [SECONDS]             serial output (default 10)
    os/orb shot OUT.png [-- CMD...]   screenshot, after optional commands
    os/orb send "CMD" ...             tap/swipe/app commands
    os/orb clock                      set the board's clock to this Mac's local time
    os/orb bench [SECONDS]            the timing lines only
    os/orb perf "CMD" ...             run gestures and print the frame timings meanwhile
    os/orb release [NOTES]            next version over Wi-Fi: bump, build, sign, publish (dev)

The board is found automatically; set ORB_PORT to override.
"""

from __future__ import annotations

import base64
import glob
import json
import os
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

import serial

OS_DIR = Path(__file__).resolve().parents[1]
SIZE = 466


def port() -> str:
    found = os.environ.get("ORB_PORT") or next(iter(sorted(glob.glob("/dev/cu.usbmodem*"))), None)
    if not found:
        sys.exit("orb: no board on USB")
    return found


def link() -> serial.Serial:
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port(), 115200, 0.2
    # The S3 resets on RTS without DTR; pyserial drops DTR first, so keep it.
    s.dtr, s.rts = True, False
    s.open()
    return s


def lines(s: serial.Serial, seconds: float):
    end, buf = time.monotonic() + seconds, b""
    while time.monotonic() < end:
        buf += s.read(8192)
        *whole, buf = buf.split(b"\n")
        for raw in whole:
            yield raw.decode("utf-8", "replace").rstrip("\r")


def send(s: serial.Serial, command: str) -> None:
    s.write((command + "\n").encode())
    s.flush()


def write_png(path: Path, rgb: bytes) -> None:
    def chunk(kind: bytes, data: bytes) -> bytes:
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    rows = b"".join(b"\0" + rgb[y * SIZE * 3 : (y + 1) * SIZE * 3] for y in range(SIZE))
    header = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 2, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(rows))
        + chunk(b"IEND", b"")
    )


def shot(s: serial.Serial, out: Path) -> None:
    send(s, "shot")
    rgb = bytearray(SIZE * SIZE * 3)
    window, data = None, bytearray()

    def flush() -> None:
        if not window:
            return
        x0, y0, x1, y1 = window
        values = struct.unpack(f">{len(data) // 2}H", data)
        for i, c in enumerate(values):
            x, y = x0 + i % (x1 - x0 + 1), y0 + i // (x1 - x0 + 1)
            if (x + 0.5 - SIZE / 2) ** 2 + (y + 0.5 - SIZE / 2) ** 2 > (SIZE / 2) ** 2:
                continue
            r, g, b = c >> 11, c >> 5 & 63, c & 31
            rgb[(y * SIZE + x) * 3 : (y * SIZE + x) * 3 + 3] = bytes(
                (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)
            )

    for line in lines(s, 20):
        if not line.startswith("@@SHOT "):
            continue
        body = line[7:]
        if body.startswith("band "):
            flush()
            window, data = tuple(int(v) for v in body.split()[1:]), bytearray()
        elif body == "end":
            flush()
            write_png(out, bytes(rgb))
            print(out)
            return
        elif body.startswith("failed"):
            sys.exit(f"orb: {body}")
        elif not body.startswith("begin"):
            data += base64.b64decode(body)
    sys.exit("orb: no screenshot (is devlink in this firmware?)")


def flash(project: str, defines: list[str]) -> int:
    """Builds and flashes. A project that accepts signed updates also refuses to
    start unsigned, so its image is signed with the release key first."""
    idf = [str(OS_DIR / "idf.sh"), project, *defines]
    built = subprocess.call([*idf, "build"])
    if built:
        return built
    build = OS_DIR / project / "build"
    config = (OS_DIR / project / "sdkconfig").read_text()
    if "CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT=y" not in config:
        return subprocess.call([*idf, "-p", port(), "flash"])
    app = json.loads((build / "project_description.json").read_text())["app_bin"]
    signed = subprocess.call([str(OS_DIR.parent / "scripts" / "sign-app.sh"), str(build / app)])
    if signed:
        return signed
    # Flash these exact bytes: idf.py would build again and lose the signature.
    esptool = [sys.executable, "-m", "esptool", "--chip", "esp32s3", "-p", port(), "-b", "921600"]
    reset = ["--before", "default-reset", "--after", "hard-reset", "write-flash", "@flash_args"]
    return subprocess.call([*esptool, *reset], cwd=build)


VERSION_FILE = OS_DIR / "device" / "CMakeLists.txt"


def next_version() -> str:
    """9.0.4-orb2 becomes 9.0.5-orb2, written back to the device's CMakeLists."""
    text = VERSION_FILE.read_text()
    marker = 'set(PROJECT_VER "'
    start = text.index(marker) + len(marker)
    current = text[start : text.index('"', start)]
    number, _, suffix = current.partition("-")
    major, minor, patch = (int(part) for part in number.split("."))
    version = f"{major}.{minor}.{patch + 1}" + (f"-{suffix}" if suffix else "")
    VERSION_FILE.write_text(text[:start] + version + text[start + len(current) :])
    return version


def release(notes: str) -> int:
    """The hub offers a dev-channel image only above the version the Orb runs, and the
    Orb installs it at once, checks in, and rolls back on its own if it can't."""
    version = next_version()
    built = subprocess.call([str(OS_DIR / "idf.sh"), "device", "build"])
    if built:
        return built
    build = OS_DIR / "device" / "build"
    app = build / json.loads((build / "project_description.json").read_text())["app_bin"]
    signed = build / f"orb_device-{version}.bin"
    if subprocess.call(
        [str(OS_DIR.parent / "scripts" / "sign-app.sh"), str(app), "-o", str(signed)]
    ):
        return 1
    hub = os.environ.get("ORB_HUB", str(Path.home() / ".venvs" / "orb-hub" / "bin" / "orb-hub"))
    if not notes:
        notes = subprocess.run(
            ["git", "-c", "maintenance.auto=false", "log", "-1", "--format=%s"],
            cwd=OS_DIR,
            capture_output=True,
            text=True,
        ).stdout.strip()
    published = subprocess.call(
        [hub, "release", "--channel", "dev", "--notes", notes[:200], str(signed)]
    )
    if not published:
        print(f"orb: {version} offered to the dev channel; the Orb installs it over Wi-Fi")
    return published


def main() -> None:
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    verb, rest = args[0], args[1:]
    if verb == "release":
        sys.exit(release(" ".join(rest)))
    if verb in ("build", "flash"):
        project = rest[0] if rest and rest[0] != "--" else "device"
        defines = rest[rest.index("--") + 1 :] if "--" in rest else []
        if verb == "flash":
            sys.exit(flash(project, defines))
        sys.exit(subprocess.call([str(OS_DIR / "idf.sh"), project, *defines, "build"]))
    s = link()
    if verb in ("logs", "bench"):
        for line in lines(s, float(rest[0]) if rest else 10):
            if (
                verb == "logs"
                or line.startswith(("BENCH", "PROF"))
                or "abort" in line
                or "Guru" in line
            ):
                print(line, flush=True)
    elif verb == "perf":
        for _ in range(3):
            for command in rest:
                send(s, command)
                for line in lines(s, 0.8):
                    if (
                        line.startswith(("BENCH", "PROF", "STALL", "NET", "LINK"))
                        or "abort" in line
                    ):
                        print(line)
        for line in lines(s, 2.5):
            if line.startswith(("BENCH", "PROF", "STALL", "NET", "LINK")) or "abort" in line:
                print(line)
    elif verb == "clock":
        local = time.time() + time.localtime().tm_gmtoff
        send(s, f"clock {local:.0f}")
        time.sleep(0.2)
    elif verb == "send":
        for command in rest:
            send(s, command)
            time.sleep(0.4)
    elif verb == "shot":
        if not rest:
            sys.exit("orb: shot OUT.png [-- CMD...]")
        for command in rest[2:] if rest[1:2] == ["--"] else []:
            send(s, command)
            time.sleep(0.6)
        shot(s, Path(rest[0]))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
