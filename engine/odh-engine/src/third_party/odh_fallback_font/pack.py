#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Pack the attributed GNU Unifont glyph data into a read-only paged atlas."""

import argparse
import pathlib
import tarfile
import zlib


def categories(path):
    result = {}
    start = None
    for line in path.read_text(encoding="utf-8").splitlines():
        code, name, category, *_ = line.split(";")
        code = int(code, 16)
        if name.endswith(", First>"):
            start = code
        elif name.endswith(", Last>"):
            result.update(dict.fromkeys(range(start, code + 1), category))
            start = None
        else:
            result[code] = category
    return result


def glyphs(source, unicode_categories):
    root = "unifont-16.0.04/font/precompiled/"
    with tarfile.open(source, "r:gz") as archive:
        for filename in ("unifont-16.0.04.hex", "unifont_upper-16.0.04.hex"):
            for line in archive.extractfile(root + filename):
                code, rows = line.strip().split(b":")
                code = int(code, 16)
                category = unicode_categories.get(code, "Cn")
                if code < 0xA0 or category in {"Cc", "Cf", "Cn", "Co", "Cs"}:
                    continue
                data = bytes.fromhex(rows.decode("ascii"))
                if len(data) == 8 * 16 // 8:
                    data = bytes(component for pixel in data for component in (pixel, 0))
                    width = 1
                elif len(data) == 16 * 16 // 8:
                    width = 2
                else:
                    raise ValueError(f"Unexpected glyph size at U+{code:04X}")
                if category in {"Mn", "Me"}:
                    width += 2
                yield code, width, data


def hex_string(blob):
    for start in range(0, len(blob), 28):
        yield '    "' + "".join(f"\\x{b:02x}" for b in blob[start:start + 28]) + '"\n'


def write_atlas(path, items):
    # Each mask is 16 rows with two bytes per row, MSB first. The width
    # metadata is separate so measurement never has to decompress the image.
    pages = {}
    for code, width, data in items:
        page, index = divmod(code, 128)
        widths, mask = pages.setdefault(page, (bytearray(64), bytearray(4096)))
        widths[index // 2] |= width << (4 * (index % 2))
        mask[index * 32:(index + 1) * 32] = data
    with path.open("w", encoding="ascii", newline="\n") as out:
        out.write("// OpenDollhouse fallback glyph atlas, derived from GNU Unifont 16.0.04.\n"
                  "// SPDX-License-Identifier: OFL-1.1\n"
                  "// See engine/odh-engine/LICENSES/OFL-1.1-OpenDollhouseFallback.txt.\n"
                  "// Regenerate with the adjacent pack.py.\n\n"
                  "constexpr FallbackPage fallbackPages[] = {\n")
        offset = 0
        packed_pages = []
        for page, (widths, mask) in sorted(pages.items()):
            packed = zlib.compress(mask, level=9)
            out.write(f"    {{0x{page:04x}, {offset}, {len(packed)}}},\n")
            packed_pages.append((widths, packed))
            offset += len(packed)
        out.write("};\n\nconstexpr char fallbackWidths[] =\n")
        for widths, _ in packed_pages:
            out.writelines(hex_string(widths))
        out.write(";\n\nconstexpr char fallbackMasks[] =\n")
        for _, packed in packed_pages:
            out.writelines(hex_string(packed))
        out.write(";\n")
    print(f"{len(pages)} populated pages, {offset} compressed mask bytes")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=pathlib.Path, help="upstream GNU Unifont 16.0.04 source tar.gz")
    parser.add_argument("unicode", type=pathlib.Path, help="UnicodeData.txt from Unicode 16.0.0")
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args()
    write_atlas(args.output, glyphs(args.source, categories(args.unicode)))


if __name__ == "__main__":
    main()
