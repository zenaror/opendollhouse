#!/usr/bin/env python3
"""Stamp the source revision into a staged Vita LiveArea background."""

import argparse
from io import BytesIO
from pathlib import Path
import re
import subprocess

from PIL import Image, ImageDraw, ImageFont


def source_ref(repo):
    try:
        root = subprocess.check_output(
            ["git", "-C", str(repo), "rev-parse", "--show-toplevel"],
            text=True, stderr=subprocess.DEVNULL).strip()
        if Path(root).resolve() != repo.resolve():
            return "source"
        revision = subprocess.check_output(
            ["git", "-C", str(repo), "rev-parse", "--short=12", "HEAD"],
            text=True, stderr=subprocess.DEVNULL).strip()
        dirty = subprocess.check_output(
            ["git", "-C", str(repo), "status", "--porcelain", "--untracked-files=no"],
            text=True, stderr=subprocess.DEVNULL).strip()
        return revision + ("-dirty" if dirty else "")
    except (OSError, subprocess.CalledProcessError):
        return "source"


def stamp(source, ref):
    if not re.fullmatch(r"[A-Za-z0-9._+/-]{1,32}", ref):
        raise ValueError("Invalid LiveArea build reference")
    with Image.open(source) as original:
        if original.size != (840, 500):
            raise ValueError("Expected a 840x500 LiveArea background")
        background = original.copy() if original.mode == "P" else original.convert("RGB").quantize(colors=254)

    palette = background.getpalette()
    palette += [0] * (768 - len(palette))
    used = {index for _, index in background.getcolors(maxcolors=256)}
    transparency = background.info.get("transparency")
    translucent = set()
    if isinstance(transparency, int):
        translucent.add(transparency)
    elif isinstance(transparency, bytes):
        translucent.update(index for index, alpha in enumerate(transparency) if alpha != 255)
    used.update(translucent)

    def ink(color):
        free = next((index for index in range(256) if index not in used), None)
        if free is not None:
            palette[free * 3:free * 3 + 3] = color
            used.add(free)
            return free
        return min((i for i in range(256) if i not in translucent),
                   key=lambda i: sum((palette[i * 3 + c] - color[c]) ** 2 for c in range(3)))

    shadow = ink([25, 25, 25])
    white = ink([255, 255, 255])
    background.putpalette(palette)
    font = ImageFont.load_default(size=18)
    text = f"Build {ref}"
    for color, stroke in ((shadow, 1), (white, 0)):
        mask = Image.new("L", background.size)
        ImageDraw.Draw(mask).text((808, 475), text, font=font, fill=255,
                                  anchor="rb", stroke_width=stroke)
        background.paste(color, mask=mask.point(lambda value: 255 if value >= 128 else 0))

    output = BytesIO()
    background.save(output, format="PNG", optimize=True, bits=8)
    return output.getvalue()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("repo", type=Path)
    parser.add_argument("--ref", default="")
    args = parser.parse_args()
    data = stamp(args.source, args.ref or source_ref(args.repo))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_bytes() != data:
        temporary = args.output.with_suffix(".tmp")
        temporary.write_bytes(data)
        temporary.replace(args.output)
