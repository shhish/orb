"""Fails if the integer rings stray visibly from the floating-point reference.

Pixels are RGB565 white at some coverage; two levels of red (of 31) is under
the 1/16 px the integer positions are quantised to.
"""

import sys

fast, exact = (open(p, "rb").read() for p in sys.argv[1:3])
assert len(fast) == len(exact)
worst = off = 0
for i in range(0, len(fast), 2):
    if fast[i] != exact[i] or fast[i + 1] != exact[i + 1]:
        # big-endian on the wire: the first byte holds the top of red
        d = abs((fast[i] >> 3) - (exact[i] >> 3))
        worst = max(worst, d)
        off += d > 2
pixels = len(fast) // 2
print(f"rings: worst {worst}/31, {off} of {pixels} pixels more than 2 levels out")
sys.exit(off > pixels // 1_000_000)
