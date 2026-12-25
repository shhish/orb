"""The README's pictures: `clips.py FILM OUT [SHOTS...]`.

GIFs of the clips from `make film`, round, with a clear corner; and any screens given as
strip=a.png,b.png,... side by side in one PNG.
"""

import sys
from pathlib import Path

from PIL import Image, ImageDraw

SIZE, FPS = 280, 20
film, out = Path(sys.argv[1]), Path(sys.argv[2])
mask = Image.new("L", (SIZE * 4, SIZE * 4), 0)
ImageDraw.Draw(mask).ellipse((0, 0, SIZE * 4 - 1, SIZE * 4 - 1), fill=255)
mask = mask.resize((SIZE, SIZE), Image.LANCZOS).point(lambda v: 255 if v > 127 else 0)
for strip in sys.argv[3:]:
    name, _, files = strip.partition("=")
    shots = [Image.open(f).convert("RGB") for f in files.split(",")]
    side, gap = 440, 24
    big = Image.new("L", (side * 4, side * 4), 0)
    ImageDraw.Draw(big).ellipse((0, 0, side * 4 - 1, side * 4 - 1), fill=255)
    row = Image.new("RGBA", (len(shots) * (side + gap) - gap, side), (0, 0, 0, 0))
    for i, shot in enumerate(shots):
        disc = shot.resize((side, side), Image.LANCZOS).convert("RGBA")
        disc.putalpha(big.resize((side, side), Image.LANCZOS))
        row.paste(disc, (i * (side + gap), 0))
    row.quantize(255).save(out / f"{name}.png", optimize=True)

for clip in sorted(p for p in film.iterdir() if p.is_dir()):
    frames = [
        Image.open(p).convert("RGB").resize((SIZE, SIZE), Image.LANCZOS)
        for p in sorted(clip.glob("*.ppm"))
    ]
    # One palette for the whole clip, so nothing flickers; the last colour is the clear corner.
    strip = Image.new("RGB", (SIZE, SIZE * len(frames[::8])))
    for i, frame in enumerate(frames[::8]):
        strip.paste(frame, (0, SIZE * i))
    palette = strip.quantize(63, method=Image.Quantize.MEDIANCUT)
    shots = []
    for frame in frames:
        shot = frame.quantize(palette=palette, dither=Image.Dither.NONE)
        shot.paste(63, (0, 0), mask.point(lambda v: 255 - v))
        shots.append(shot)
    name = out / f"orb-{clip.name}.gif"
    shots[0].save(
        name,
        save_all=True,
        append_images=shots[1:],
        duration=1000 // FPS,
        loop=0,
        transparency=63,
        disposal=2,
    )
    print(name, len(shots), "frames", name.stat().st_size // 1024, "KB")
