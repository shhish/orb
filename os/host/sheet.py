"""PPM frames to PNG, plus one contact sheet (five across)."""

import sys
from pathlib import Path

from PIL import Image

COLUMNS = 5

out = Path(sys.argv[1])
frames = []
for ppm in sorted(out.glob("*.ppm")):
    img = Image.open(ppm).convert("RGB")
    img.save(ppm.with_suffix(".png"))
    ppm.unlink()
    frames.append(img)
if frames:
    across = min(COLUMNS, len(frames))
    down = (len(frames) + across - 1) // across
    sheet = Image.new("RGB", (across * 486 + 20, down * 486 + 20), (48, 48, 50))
    for i, img in enumerate(frames):
        sheet.paste(img, (20 + i % across * 486, 20 + i // across * 486))
    sheet.save(out / "sheet.png")
