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


def motion_admission(directory, first_tick):
    """Read the live Casa 69 receipt from this run's process and camera CSV."""
    pid = json.loads((directory / "active.json").read_bytes())["pid"]
    if not re.fullmatch(r"0x[0-9a-fA-F]+", pid):
        raise ValueError("invalid Vita PID")
    prefix = f"[TTYP0 {pid}] [odh-residential-motion] start_us="
    trace = (directory / "tty.log").read_text(encoding="latin1")
    starts = [line.partition(prefix)[2] for line in trace.splitlines() if prefix in line]
    if len(starts) != 1:
        raise ValueError("expected one private start message from this PID")
    receipt = re.fullmatch(
        r"(\d+) tick=(\d+) seed_tick=(\d+) seed=123456 sim_seed=123456 lead=720", starts[0])
    if not receipt:
        raise ValueError("missing or invalid Casa 69 seed fields")
    stamp, displayed, seeded = map(int, receipt.groups())
    with (directory / "vita-native-residential-motion.csv").open(newline="") as stream:
        camera = next(csv.DictReader(stream), None)
    if not camera or not (first_tick == displayed == seeded == int(camera["tick"])
                          and stamp == int(camera["time_us"])):
        raise ValueError("seed and first presentation do not match")
    return dict(seed=123456, warmup_ticks=720, marco_ready_tick=None, seed_tick=seeded,
                first_measured_tick=displayed, ticks_between_reseed_and_first_presentation=0,
                admitted=True)


def residential_start(odh_receipt, marco_receipt, odh_seed, marco_seed):
    """Validate both capture boundaries before excluding Marco's warm-up."""
    for receipt, tick in ((odh_receipt, odh_seed), (marco_receipt, marco_seed)):
        if (not isinstance(receipt, dict) or receipt.get("admitted") is not True
                or receipt.get("seed_tick") != tick or receipt.get("first_measured_tick") != tick
                or receipt.get("ticks_between_reseed_and_first_presentation") != 0
                or receipt.get("seed") != 123456 or receipt.get("warmup_ticks") != 720):
            raise ValueError("invalid Casa 69 measurement boundary")
    start = marco_receipt.get("marco_ready_tick")
    if type(start) is not int or start < 0 or start + 720 != marco_seed:
        raise ValueError("unexpected Marco warm-up interval")
    return start


def read_window(path, engine, seed, last, *, recording_start=None):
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
    tick = seed if recording_start is None else recording_start
    if tick < 0 or tick > seed:
        raise ValueError("invalid recording start")
    batch = 1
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
        if seed <= tick <= last:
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
    parser.add_argument("--residential", action="store_true",
                        help="require Casa 69 seed-admission.json beside each CSV and validate warm-up")
    parser.add_argument("--odh-motion-receipt", action="store_true",
                        help="use the PID-bound first presentation instead of ODH seed-admission.json")
    args = parser.parse_args()
    if args.odh_motion_receipt and not args.residential:
        parser.error("--odh-motion-receipt requires --residential")
    try:
        start = None
        if args.residential:
            def saved(params):
                return json.loads(Path(params[0]).with_name("seed-admission.json").read_bytes())

            odh_tick = int(args.odh[1])
            receipt = (motion_admission(Path(args.odh[0]).parent, odh_tick)
                       if args.odh_motion_receipt else saved(args.odh))
            start = residential_start(receipt, saved(args.marco), odh_tick, int(args.marco[1]))

        def load(engine, params):
            path, seed, last = params
            return read_window(Path(path), engine, int(seed), int(last),
                               recording_start=start if engine == "marco" else None)

        odh = load("odh", args.odh)
        marco = load("marco", args.marco)
    except (ValueError, csv.Error, OSError) as exc:
        parser.error(str(exc))
    print(json.dumps(compare(odh, marco), indent=2))
    return int(odh != marco)


if __name__ == "__main__":
    raise SystemExit(main())
