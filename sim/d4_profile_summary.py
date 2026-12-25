#!/usr/bin/env python3
"""Summarize paired bench_d4_refresh CSVs without the >50 ms log filter."""

import argparse
import csv
import json
import statistics
from collections import defaultdict
from pathlib import Path

FIELDS = (
    "pass",
    "surface",
    "step",
    "native",
    "total_us",
    "other_n",
    "other_us",
    "image_us",
    "sync_us",
    "shell_us",
)


def summarize(paths):
    frames = defaultdict(list)
    entries = defaultdict(list)
    entry_frames = defaultdict(list)
    for path in paths:
        per_entry = defaultdict(list)
        for line in path.read_text().splitlines():
            if not line.startswith("D4,"):
                continue
            values = next(csv.reader([line]))[1:]
            record = dict(zip(FIELDS, map(int, values), strict=True))
            if not record["pass"]:
                continue  # first cold pass is warmup, not a warm-entry sample
            surface = str(record["surface"])
            phase = "entry" if record["step"] < 120 else "settled_full"
            if phase == "entry":
                per_entry[surface, record["pass"]].append(record)
            if record["native"]:
                frames[surface, phase].append(record)
                if phase == "entry":
                    entry_frames[surface, record["step"]].append(record["total_us"])
        for (surface, _), records in per_entry.items():
            entries[surface].append(
                {
                    "frames": len(records),
                    "total_us": sum(record["total_us"] for record in records),
                }
            )
    result = {}
    for (surface, phase), records in sorted(frames.items()):
        result.setdefault(surface, {})[phase] = {
            "samples": len(records),
            **{
                "median_" + field: statistics.median(record[field] for record in records)
                for field in FIELDS[4:]
            },
        }
    for surface, records in entries.items():
        result.setdefault(surface, {})["whole_entry"] = {
            "samples": len(records),
            "median_frames": statistics.median(record["frames"] for record in records),
            "median_total_us": statistics.median(record["total_us"] for record in records),
        }
    for (surface, step), times in sorted(entry_frames.items()):
        result[surface].setdefault("entry_frames", {})[str(step)] = {
            "samples": len(times),
            "median_total_us": statistics.median(times),
        }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    base = summarize(sorted(args.directory.glob("base-*.csv")))
    new = summarize(sorted(args.directory.glob("new-*.csv")))
    changes = {}
    for surface, phases in base.items():
        changes[surface] = {}
        for phase, record in phases.items():
            if phase == "entry_frames":
                continue
            before = record["median_total_us"]
            after = new[surface][phase]["median_total_us"]
            changes[surface][phase] = round((after / before - 1) * 100, 2)
    print(json.dumps({"baseline": base, "candidate": new, "change_percent": changes}, indent=2))


if __name__ == "__main__":
    main()
