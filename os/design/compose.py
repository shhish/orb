"""Turn concept frames into 3:4 tiles (round screens on a desk-dark card)."""

import sys
from pathlib import Path

from PIL import Image, ImageDraw

W, H, D = 600, 800, 376
src, out = Path(sys.argv[1]), Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)


def disc(path: Path) -> Image.Image:
    screen = Image.open(path).convert("RGB")
    big = screen.width * 4
    mask = Image.new("L", (big, big), 0)
    ImageDraw.Draw(mask).ellipse((0, 0, big - 1, big - 1), fill=255)
    ring = Image.new("RGBA", (screen.width + 16, screen.height + 16), (0, 0, 0, 0))
    bezel = Image.new("L", ((screen.width + 16) * 4,) * 2, 0)
    ImageDraw.Draw(bezel).ellipse((0, 0, bezel.width - 1, bezel.height - 1), fill=255)
    ring.paste((22, 22, 24, 255), (0, 0), bezel.resize(ring.size, Image.LANCZOS))
    ring.paste(screen, (8, 8), mask.resize(screen.size, Image.LANCZOS))
    return ring.resize((D, D), Image.LANCZOS)


for key in "abc":
    tile = Image.new("RGB", (W, H), (84, 84, 88))
    for i in (1, 2):
        d = disc(src / f"{key}{i}.ppm")
        tile.paste(d, ((W - D) // 2, 16 + (i - 1) * (D + 16)), d)
    tile.save(out / f"concept-{key}.png", optimize=True)
    print(out / f"concept-{key}.png", (out / f"concept-{key}.png").stat().st_size)
