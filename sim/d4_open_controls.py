#!/usr/bin/env python3
"""Link historical D4 controls against the same host renderer and benchmark."""

import argparse
import shlex
import shutil
import subprocess
from pathlib import Path


def run(command, **kwargs):
    subprocess.run(command, check=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("sim/build"))
    args = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    build = args.build.resolve()
    out = build / "d4r"
    out.mkdir(exist_ok=True)
    lines = (build / "CMakeFiles/orb.dir/flags.make").read_text().splitlines()
    flags = []
    for key in ("C_DEFINES =", "C_INCLUDES =", "C_FLAGS ="):
        flags += shlex.split(next(line.split("=", 1)[1] for line in lines if line.startswith(key)))
    for label, revision in (("trunk", "1b4b3a32"), ("d4", "b3a128ad")):
        archive = out / f"liborb-{label}.a"
        shutil.copyfile(build / "liborb.a", archive)
        sources = out / label
        sources.mkdir(exist_ok=True)
        for component, name in (
            ("orb_games", "orb_game_play"),
            ("orb_shell", "orb_workspace_page"),
            ("orb_shell", "orb_workspace"),
        ):
            source = sources / (name + ".c")
            obj = source.with_suffix(".c.o")
            source.write_bytes(
                subprocess.check_output(
                    [
                        "git",
                        "-c",
                        "maintenance.auto=false",
                        "show",
                        f"{revision}:firmware/components/{component}/{name}.c",
                    ],
                    cwd=root,
                )
            )
            run(
                [
                    "nice",
                    "cc",
                    *flags,
                    "-I",
                    str(root / "firmware/components" / component),
                    "-c",
                    str(source),
                    "-o",
                    str(obj),
                ]
            )
            run(["ar", "r", str(archive), str(obj)])
        run(["ranlib", str(archive)])
        renderer = out / f"liblvgl-{label}.a"
        shutil.copyfile(build / "liblvgl.a", renderer)
        fill_path = "firmware/third_party/lvgl__lvgl/src/draw/sw/lv_draw_sw_fill.c"
        source = sources / "lv_draw_sw_fill.c"
        source.write_bytes(
            subprocess.check_output(
                ["git", "-c", "maintenance.auto=false", "show", f"{revision}:{fill_path}"], cwd=root
            )
        )
        lvgl_flags = []
        lines = (build / "CMakeFiles/lvgl.dir/flags.make").read_text().splitlines()
        for key in ("C_DEFINES =", "C_INCLUDES =", "C_FLAGS ="):
            lvgl_flags += shlex.split(
                next(line.split("=", 1)[1] for line in lines if line.startswith(key))
            )
        obj = source.with_suffix(".c.o")
        run(
            [
                "nice",
                "cc",
                *lvgl_flags,
                "-I",
                str((root / fill_path).parent),
                "-c",
                str(source),
                "-o",
                str(obj),
            ]
        )
        run(["ar", "r", str(renderer), str(obj)])
        run(["ranlib", str(renderer)])
        link = shlex.split((build / "CMakeFiles/bench_d4_open.dir/link.txt").read_text())
        link = [str(archive) if item == "liborb.a" else item for item in link]
        link = [str(renderer) if item == "liblvgl.a" else item for item in link]
        link[link.index("-o") + 1] = str(out / f"bench-{label}")
        run(["nice", *link], cwd=build)


if __name__ == "__main__":
    main()
