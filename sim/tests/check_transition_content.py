#!/usr/bin/env python3
"""Compare every transition scanline, excluding declared glass control bounds.

The raw crop pairs remain unmodified. The content-only pairs black out the
listed control rectangles. No text recognition or semantic-trace equality can
substitute for the framebuffer comparison here.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from parity import read_png, write_png  # noqa: E402


def glass_bounds(base: Path, new: Path, relative: Path) -> list[tuple[int, ...]]:
    """Navigation controls in these scenarios: discs, action pills, sliders.

    Exclude the Face's flat activity discs (80 px, centre y=316), launcher
    catalogue discs (84 px), and all content cards/rows. The 12 px margin
    includes their shadow/rim and the compositor's small depth transform.
    Both endpoints and current live hit bounds cover translated controls.
    """
    rectangles = set()
    for root in (base, new):
        for frame in (
            relative,
            relative.with_name("source.png"),
            relative.with_name("settled.png"),
        ):
            trace = json.loads((root / frame.with_suffix(".json")).read_text())
            for control in trace["controls"]:
                x1, y1, x2, y2 = control["bounds"]
                width, height = x2 - x1 + 1, y2 - y1 + 1
                cy = (y1 + y2) / 2
                small = 46 <= width <= 64 and 46 <= height <= 64
                microphone = 76 <= width <= 82 and 76 <= height <= 82 and cy >= 340
                pill = 100 <= width <= 200 and 46 <= height <= 64
                if (
                    control["type"] == "object"
                    and control["role"] == "control"
                    and cy >= 300
                    and (small or microphone or pill)
                ):
                    rectangles.add((x1 - 12, y1 - 12, x2 + 12, y2 + 12))
    return sorted(rectangles)


def aperture_edge(base, relative, a, b, width, height, rectangles):
    """Reverse iris uses the Face launch token: verify a <1 px radial band.

    The centre comes from the independent Wave A endpoint hit geometry. A
    missing line/glyph away from this aperture makes the check fail; no RGB
    tolerance or nearest-neighbour text matching is used.
    """
    if relative.parts[0] != "transition.iris-close":
        return None
    trace = json.loads((base / relative.with_name("settled.json")).read_text())
    tokens = [
        c["bounds"]
        for c in trace["controls"]
        if c["role"] == "control"
        and c["bounds"][2] - c["bounds"][0] == 55
        and c["bounds"][1] >= 370
    ]
    if len(tokens) != 1:
        return None
    x1, y1, x2, y2 = tokens[0]
    cx, cy = (x1 + x2 + 1) / 2, (y1 + y2 + 1) / 2
    radii = []
    for y in range(height):
        for x in range(width):
            off = (y * width + x) * 3
            if a[off : off + 3] == b[off : off + 3] or any(
                x1 <= x <= x2 and y1 <= y <= y2 for x1, y1, x2, y2 in rectangles
            ):
                continue
            radii.append(math.hypot(x - cx, y - cy))
    if not radii or max(radii) - min(radii) >= 1:
        return None
    return {"centre": [cx, cy], "min_radius": min(radii), "max_radius": max(radii)}


def scanlines(
    a: bytes, b: bytes, width: int, height: int, rectangles: list[tuple[int, ...]], aperture=None
):
    rows = [[y, 0, 0, 0, 0] for y in range(height)]
    masked_a, masked_b = bytearray(a), bytearray(b)
    for y in range(height):
        for x in range(width):
            offset = (y * width + x) * 3
            glass = any(x1 <= x <= x2 and y1 <= y <= y2 for x1, y1, x2, y2 in rectangles)
            if glass:
                masked_a[offset : offset + 3] = masked_b[offset : offset + 3] = bytes(3)
            if a[offset : offset + 3] == b[offset : offset + 3]:
                continue
            rows[y][1] += 1
            if glass:
                rows[y][2] += 1
            elif (
                aperture
                and aperture["min_radius"]
                <= math.hypot(x - aperture["centre"][0], y - aperture["centre"][1])
                <= aperture["max_radius"]
            ):
                rows[y][3] += 1
            else:
                rows[y][4] += 1
    return rows, masked_a, masked_b


def pair(path: Path, a: bytes, b: bytes, width: int, height: int, crop=None):
    x1, y1, x2, y2 = crop or (0, 0, width, height)
    pixels = b"".join(
        a[(y * width + x1) * 3 : (y * width + x2) * 3]
        + b[(y * width + x1) * 3 : (y * width + x2) * 3]
        for y in range(y1, y2)
    )
    write_png(path, (x2 - x1) * 2, y2 - y1, pixels)


def run(base: Path, new: Path, output: Path) -> int:
    output.mkdir(parents=True, exist_ok=True)
    records, crops, errors = [], [], []
    for path in sorted(new.rglob("*.png")):
        relative = path.relative_to(new)
        if path.read_bytes() == (base / relative).read_bytes():
            continue
        if not relative.parts[0].startswith("transition.") or not relative.name.startswith(
            "sample-"
        ):
            errors.append(str(relative))
            continue
        width, height, a = read_png(base / relative)
        nw, nh, b = read_png(path)
        assert (width, height) == (nw, nh)
        rectangles = glass_bounds(base, new, relative)
        aperture = aperture_edge(base, relative, a, b, width, height, rectangles)
        rows, masked_a, masked_b = scanlines(a, b, width, height, rectangles, aperture)
        stem = str(relative.with_suffix("")).replace("/", "--")
        csv_path, png_path = output / (stem + ".csv"), output / (stem + "--content.png")
        with csv_path.open("w") as stream:
            writer = csv.writer(stream)
            writer.writerow(
                ("y", "raw_changed_pixels", "glass_pixels", "edge_pixels", "unexplained_pixels")
            )
            writer.writerows(rows)
        pair(png_path, masked_a, masked_b, width, height)
        unexplained = sum(row[4] for row in rows)
        records.append(
            {
                "frame": str(relative),
                "glass_bounds": rectangles,
                "aperture_edge": aperture,
                "scanlines": csv_path.name,
                "content_pair": png_path.name,
                "raw_pixels": sum(r[1] for r in rows),
                "glass_pixels": sum(r[2] for r in rows),
                "edge_pixels": sum(r[3] for r in rows),
                "unexplained_pixels": unexplained,
            }
        )
        if unexplained:
            errors.append(f"{relative}: {unexplained} unexplained pixels")
    for scenario in ("transition.slide-left", "transition.sheet-arrival"):
        for sample in (120, 160, 240, 400):
            relative = Path(scenario) / "default" / f"sample-{sample:03d}.png"
            width, height, a = read_png(base / relative)
            _, _, b = read_png(new / relative)
            crop = (0, 104, 466, 360) if scenario.endswith("slide-left") else (60, 96, 406, 466)
            name = str(relative.with_suffix("")).replace("/", "--") + "--crop.png"
            pair(output / name, a, b, width, height, crop)
            pair(output / name.replace("--crop", "--full"), a, b, width, height)
            equal = a == b
            crops.append(
                {"frame": str(relative), "crop": crop, "pair": name, "full_frame_identical": equal}
            )
            if not equal:
                errors.append(f"{relative}: requested arrival frame differs")
    report = {
        "method": "Every pixel on every scanline, exact RGB equality outside declared glass bounds and a verified <1 px reverse-iris aperture annulus. Centre from Wave A launch-token geometry. No RGB tolerance or OCR.",
        "frames": records,
        "requested_crops": crops,
        "errors": errors,
    }
    (output / "content-check.json").write_text(json.dumps(report, indent=2) + "\n")
    print(
        f"{'FAIL' if errors else 'PASS'}: {len(records)} changed frames, {len(crops)} requested arrival crops; {len(errors)} content errors"
    )
    for error in errors:
        print(error)
    return bool(errors)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("new", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    raise SystemExit(run(args.base, args.new, args.output))
