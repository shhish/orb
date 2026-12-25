#!/usr/bin/env python3
"""Summarize complete production open receipts, including all presented frames."""

import argparse
import json
import re
import statistics
from collections import defaultdict
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    summary = {}
    for variant in ("trunk", "d4", "final"):
        cases = defaultdict(list)
        for path in sorted(args.directory.glob(f"verified-{variant}-*.log")):
            for line in path.read_text().splitlines():
                if not line.startswith("OPEN "):
                    continue
                record = dict(re.findall(r"(\w+)=(\S+)", line))
                if record["run"] == "0":
                    continue
                surface = record.pop("surface")
                cases[surface].append({key: int(value) for key, value in record.items()})
        summary[variant] = {
            surface: {
                "samples": len(records),
                "median": {
                    key: statistics.median(record[key] for record in records)
                    for key in records[0]
                    if key != "run"
                },
                "worst_slice_us": max(record["max_slice_us"] for record in records),
                "draw_range_us": [
                    min(record["draw_us"] for record in records),
                    max(record["draw_us"] for record in records),
                ],
            }
            for surface, records in cases.items()
        }
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
