# SPDX-License-Identifier: MPL-2.0
"""Compare private ODH and Marco censuses relative to their recorded seed ticks.

Pass the inclusive last tick of each active gameplay window. The CSV may also
cover teardown. Retain duplicates (multiple instances can share a GUID).
Exit 1 for a mismatch or unequal coverage, 2 for invalid input.
"""
import argparse
from collections import Counter
import csv
import json
from pathlib import Path
import re


def read_window(path, engine, seed, last):
    if seed < 0 or last < seed:
        raise ValueError("invalid tick range")
    lines = path.read_text().splitlines()
    footer = lines and re.fullmatch(r"# batches=(\d+) overflow=0 .*", lines[-1])
    if not footer or int(footer[1]) == 0:
        raise ValueError(f"{engine} missing footer, overflow or empty capture")
    rows = csv.DictReader(lines[:-1], strict=True)
    count = "on_lot" if engine == "odh" else "people"
    required = {"batch", "tick", count, "active_guids"}
    if not required.issubset(rows.fieldnames or ()):
        raise ValueError(f"{engine} missing census columns")
    batch, tick = 1, seed
    result = []
    pending = False
    for row in rows:
        if None in row or None in row.values() or int(row["batch"]) != batch:
            raise ValueError(f"{engine} malformed batch {batch}")
        if int(row["tick"]) == -1:
            if row["active_guids"] or int(row[count]) != -1:
                raise ValueError(f"{engine} unexpected population in batch timing")
            pending = False
            batch += 1
            continue
        if tick != int(row["tick"]):
            raise ValueError(f"{engine} expected tick {tick}")
        ids = row["active_guids"].split()
        if len(ids) != int(row[count]) or any(
                not re.fullmatch("[0-9a-fA-F]{8}", g) or int(g, 16) == 0 for g in ids):
            raise ValueError(f"{engine} invalid population at {tick}")
        if tick <= last:
            result.append(sorted(g.lower() for g in ids))
        pending = True
        tick += 1
    if pending or batch != int(footer[1]) + 1 or tick <= last:
        raise ValueError(f"{engine} incomplete capture")
    return result


def compare(odh, marco):
    shared = min(len(odh), len(marco))
    counts = matches = 0
    first = None
    for offset, (a, b) in enumerate(zip(odh, marco)):
        counts += len(a) == len(b)
        matches += a == b
        if a != b and first is None:
            first = dict(offset=offset, odh_only=list((Counter(a) - Counter(b)).elements()),
                         marco_only=list((Counter(b) - Counter(a)).elements()))
    return dict(common=shared, same_count=counts, same_guids=matches, first_difference=first,
                odh_extra=len(odh) - shared, marco_extra=len(marco) - shared)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for engine in ("odh", "marco"):
        parser.add_argument("--" + engine, required=True, nargs=3, metavar=("CSV", "SEED_TICK", "LAST_TICK"))
    args = parser.parse_args()
    try:
        def load(engine, params):
            path, seed, last = params
            return read_window(Path(path), engine, int(seed), int(last))

        odh = load("odh", args.odh)
        marco = load("marco", args.marco)
    except (ValueError, csv.Error, OSError) as exc:
        parser.error(str(exc))
    print(json.dumps(compare(odh, marco), indent=2))
    return int(odh != marco)


if __name__ == "__main__":
    raise SystemExit(main())
