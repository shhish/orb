"""Check the enabled profiler's actual line protocol and exhaustive partition."""

import re
import subprocess
import sys

result = subprocess.run([sys.argv[1]], check=True, text=True, capture_output=True)
lines = [line for line in result.stdout.splitlines() if line.startswith("I home_prof ")]
assert len(lines) == 5, result.stdout
stages = (
    "view scene header list geometry row text disc finish layout glass source unaccounted".split()
)
for line in lines:
    values = {key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", line)}
    assert sum(values[f"{stage}_us"] for stage in stages) == values["total_us"], line
assert [int(re.search(r"objects=(\d+)", line)[1]) for line in lines][0] == 3
assert [int(re.search(r"rows=(\d+)", line)[1]) for line in lines] == [0, 5, 5, 0, 0]
print(result.stdout, end="")

assert [int(re.search(r"retained=(\d+)", line)[1]) for line in lines] == [0, 0, 0, 1, 0]
