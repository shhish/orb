#!/usr/bin/env python3
"""Capture D2's old/new motion, per-frame medians, and comparison contact sheets."""

from __future__ import annotations

import argparse
import csv
import io
import json
import statistics
import subprocess
from pathlib import Path

from parity import read_png, write_png

PROFILES = ("default", "ax3", "reduce-motion")
SAMPLES = (0, 48, 80, 144, 320, 352)


def run(binary: Path, profile: str, output: Path | None, legacy: bool, cold: bool):
    args = [str(binary), profile, str(output) if output else "-", "legacy" if legacy else "direct"]
    if cold:
        args.append("cold")
    result = subprocess.run(args, check=True, capture_output=True, text=True)
    lines = [
        line for line in result.stdout.splitlines() if line.startswith("ms,") or line[:1].isdigit()
    ]
    return [
        {key: int(value) for key, value in row.items()}
        for row in csv.DictReader(io.StringIO("\n".join(lines)))
    ]


def sheet(root: Path, profile: str):
    width, height = 233 * len(SAMPLES), 466
    pixels = bytearray(width * height * 3)
    differences = []
    for column, ms in enumerate(SAMPLES):
        images = []
        for row, kind in enumerate(("legacy", "direct")):
            w, _, rgb = read_png(root / kind / f"{profile}-{ms:03}.png")
            images.append(rgb)
            for y in range(233):
                line = b"".join(
                    rgb[(2 * y * w + 2 * x) * 3 : (2 * y * w + 2 * x) * 3 + 3] for x in range(233)
                )
                start = ((row * 233 + y) * width + column * 233) * 3
                pixels[start : start + 233 * 3] = line
        before, after = images
        differences.append(
            {
                "ms": ms,
                "different_pixels": sum(
                    before[i : i + 3] != after[i : i + 3] for i in range(0, len(before), 3)
                ),
                "mean_absolute_channel_error": sum(abs(a - b) for a, b in zip(before, after))
                / len(before),
            }
        )
    write_png(root / f"{profile}-samples.png", width, height, bytes(pixels))
    return differences


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--binary", type=Path, default=Path("sim/build/test_apps_pop"))
    parser.add_argument("--runs", type=int, default=21)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    binary = args.binary.resolve()
    summary = {"runs": args.runs, "frames": {}, "pixels": {}}
    for cold in (False, True):
        root = args.out / ("cold" if cold else "warm")
        for kind in ("legacy", "direct"):
            (root / kind).mkdir(parents=True, exist_ok=True)
        for profile in PROFILES:
            results = {"legacy": [], "direct": []}
            # Alternate paths to avoid assigning all thermal/load drift to one.
            for repeat in range(args.runs):
                for kind in ("legacy", "direct"):
                    destination = root / kind if repeat == 0 else None
                    rows = run(binary, profile, destination, kind == "legacy", cold)
                    results[kind].append(rows)
                    if repeat == 0:
                        with (root / kind / f"{profile}.csv").open("w") as f:
                            writer = csv.DictWriter(f, fieldnames=rows[0].keys())
                            writer.writeheader()
                            writer.writerows(rows)
            medians = {}
            for kind, runs in results.items():
                medians[kind] = [
                    {
                        key: statistics.median(run_rows[i][key] for run_rows in runs)
                        for key in runs[0][i]
                    }
                    for i in range(len(runs[0]))
                ]
            summary["frames"][f"{root.name}/{profile}"] = medians
            summary["pixels"][f"{root.name}/{profile}"] = sheet(root, profile)
    (args.out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(f"D2 evidence: {args.out}/summary.json; rows legacy/direct, columns {SAMPLES} ms")


if __name__ == "__main__":
    main()
