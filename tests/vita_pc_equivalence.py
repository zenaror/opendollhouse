#!/usr/bin/env python3
"""Compare the default PC engine against a reference build with isolated saves.

Both builds must be completed Linux Ninja Release desktop builds of the two
revisions. No game files or saves are stored in the repository. Example:

  python3 tests/vita_pc_equivalence.py --baseline-build /tmp/old-build \
    --candidate-build /tmp/new-build --data-root /path/to/TheSims \
    --seed-root /path/to/private/seed --output /tmp/odh-state-hashes

Optional profiles compare experiments with their reference paths. The
person-check profile runs both sides with the same portable owner policy.
Every run starts from its own copy of the same seed.
"""
import argparse
import hashlib
import json
import os
import math
from pathlib import Path
import shlex
import shutil
import subprocess
import sys


def compile_probe(build: Path, output: Path, candidate: bool) -> Path:
    commands = subprocess.check_output(
        ["ninja", "-C", str(build), "-t", "commands", "engine/platform/desktop/opendollhouse"],
        text=True,
    ).splitlines()
    source = Path(__file__).with_name("vita_pc_state_hash.cpp").resolve()
    line = next(line for line in commands if " -c " in line and line.endswith("/simantics/VM.cpp"))
    command = shlex.split(line)
    old_source = command[-1]
    old_object = command[command.index("-o") + 1]
    obj = output / "probe.o"
    objects = [obj]
    command = [
        str(source) if part == old_source else str(obj) if part == old_object
        else str(obj) + ".d" if part == old_object + ".d" else part
        for part in command
    ]
    if candidate:
        command.insert(-2, "-DODH_EQUIVALENCE_CANDIDATE")
        vita = (build / old_source).resolve().parents[3] / "platform" / "vita"
        command.insert(2,"-I"+str(vita))
    subprocess.run(command, cwd=build, check=True)
    if candidate:
        worker=output/"frame-worker.o"
        worker_command=[str(vita/"VitaFrameWorker.cpp") if part==str(source) else
                        str(worker) if part==str(obj) else str(worker)+".d" if part==str(obj)+".d"
                        else part for part in command]
        subprocess.run(worker_command,cwd=build,check=True)
        objects.append(worker)
    link = next(line for line in commands if line.startswith(": &&") and
                " -o engine/platform/desktop/opendollhouse " in line)
    arguments = shlex.split(link)[2:-2]
    libraries = arguments[arguments.index("-o") + 2:]
    probe = output / "probe"
    subprocess.run([arguments[0], "-O3", *map(str,objects), "-pthread", "-o", str(probe), *libraries],
                   cwd=build, check=True)
    return probe


def run_probe(probe: Path, root: Path, data: Path, seed: Path,
              house: int, frames: int, profile: str,keep_profiles: bool,pointer) -> Path:
    root.mkdir()
    saves, cache = root / "save", root / "cache"
    shutil.copytree(seed, saves)
    cache.mkdir()
    env = os.environ.copy()
    env.pop("ODH_TS1_ROUTE_GRID", None)
    env.pop("ODH_TS1_ENVIRONMENT_DELTA", None)
    env.pop("ODH_TS1_ENVIRONMENT_EVENTS", None)
    env.pop("ODH_TS1_ENVIRONMENT_EVENTS_VERIFY", None)
    env.pop("ODH_TS1_VISUAL_EVENTS", None)
    env.pop("ODH_TS1_VISUAL_EVENTS_VERIFY", None)
    marker = saves / "vita-route-grid"
    if marker.exists():
        marker.unlink()
    if profile == "route":
        env["ODH_TS1_ROUTE_GRID"] = "1"
    if profile == "route-marker":
        marker.touch()
    engine_profile="route" if profile=="route-marker" else profile
    if profile in ("environment-delta", "environment-events", "environment-events-checked",
                   "visual-events", "visual-events-checked"):
        env["ODH_TS1_ENVIRONMENT_DELTA"] = "1"
        if profile != "environment-delta":
            env["ODH_TS1_ENVIRONMENT_EVENTS"] = "1"
        if profile == "environment-events-checked":
            env["ODH_TS1_ENVIRONMENT_EVENTS_VERIFY"] = "1"
        if profile.startswith("visual-events"):
            env["ODH_TS1_VISUAL_EVENTS"] = "1"
            if profile == "visual-events-checked":
                env["ODH_TS1_VISUAL_EVENTS_VERIFY"] = "1"
        engine_profile = "default"
    ledger = root / "hashes.csv"
    with (root / "run.log").open("w") as log:
        subprocess.run([str(probe), str(data), str(saves), str(cache), str(house),
                        str(frames), str(ledger), engine_profile,*map(str,pointer)],
                       env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
    if len(ledger.read_text().splitlines())!=frames+1:
        raise RuntimeError("incomplete hash ledger")
    if not keep_profiles:
        shutil.rmtree(saves)
        shutil.rmtree(cache)
    return ledger


def compare(left: Path, right: Path) -> dict:
    a, b = left.read_text().splitlines(), right.read_text().splitlines()
    if len(a) != len(b) or not a or not a[0].startswith("map,") or not b[0].startswith("map,"):
        raise RuntimeError("incomplete or incompatible ledgers")
    mismatches = {"tick": [], "vm": [], "pixels": []}
    for x, y in zip(a[1:], b[1:]):
        i, tick, vm, pixels = x.split(",")
        j, other_tick, other_vm, other_pixels = y.split(",")
        if i != j:
            raise RuntimeError("frame indices differ")
        for key, before, after in (("tick", tick, other_tick), ("vm", vm, other_vm),
                                   ("pixels", pixels, other_pixels)):
            if before != after:
                mismatches[key].append(int(i))
    def wall(path):
        values = sorted(int(value) / 1000 for value in (path.parent / "job-wall-us.txt").read_text().splitlines())
        if len(values) != len(a) - 1:
            raise RuntimeError("incomplete wall-time ledger")
        return {"mean_ms": sum(values) / len(values), "min_ms": values[0],
                **{f"p{p}_ms": values[math.ceil(len(values) * p / 100) - 1] for p in (50, 95, 99)},
                "max_ms": values[-1]}
    samples={}
    for path in left.parent.glob("hud-pixels-*.rgba"):
        other=right.parent/path.name
        if not other.is_file():continue
        x,y=path.read_bytes(),other.read_bytes()
        if len(x)!=len(y) or len(x)%4:raise RuntimeError("incompatible HUD pixel samples")
        delta=[abs(i-j) for i,j in zip(x,y)]
        differing=sum(any(delta[i:i+4]) for i in range(0,len(delta),4))
        samples[path.name]={"pixels":len(delta)//4,"different":differing,
                            "max_channel_delta":max(delta,default=0),
                            "max_rgb_delta":max((max(delta[i:i+3]) for i in range(0,len(delta),4)),default=0),
                            "max_alpha_delta":max(delta[3::4],default=0),
                            "pixels_delta_gt_2":sum(max(delta[i:i+4])>2 for i in range(0,len(delta),4)),
                            "pixels_rgb_delta_gt_2":sum(max(delta[i:i+3])>2 for i in range(0,len(delta),4))}
    scene_ledgers = [path.parent / "scene-hashes.csv" for path in (left, right)]
    scene_equal = None
    if any(path.exists() for path in scene_ledgers):
        if not all(path.is_file() for path in scene_ledgers):
            raise RuntimeError("missing camera scene ledger")
        scenes = [path.read_bytes() for path in scene_ledgers]
        if any(len(scene.splitlines()) != len(a) - 1 for scene in scenes):
            raise RuntimeError("incomplete camera scene ledger")
        scene_equal = scenes[0] == scenes[1]
    return {
        "scene_equal": scene_equal,
        "hud_pixel_samples":samples,
        "frames": len(a) - 1,
        "map_equal": a[0] == b[0],
        "mismatches": {key: {"count": len(values), "first": values[:5]}
                       for key, values in mismatches.items()},
        "sha256": [hashlib.sha256(path.read_bytes()).hexdigest() for path in (left, right)],
        "job_wall": [wall(left), wall(right)],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline-build", type=Path, required=True)
    parser.add_argument("--candidate-build", type=Path, required=True)
    parser.add_argument("--data-root", type=Path, required=True)
    parser.add_argument("--seed-root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--houses", type=int, nargs="+", default=[69, 85, 94, 43, 26])
    parser.add_argument("--frames", type=int, default=600)
    parser.add_argument("--profile", choices=["route", "route-marker", "prefilter", "worker", "native-hud", "person-check",
        "environment-delta", "environment-events", "environment-events-checked", "visual-events", "visual-events-checked",
        "bound-animation", "bound-animation-checked", "model-pose", "model-pose-checked",
        "offscreen-model", "offscreen-model-camera", "rtti-admission", "native-hud-coverage", "camera-batch", "object-damage"], action="append", default=[])
    parser.add_argument("--keep-profiles",action="store_true",help="retain the generated save/cache copies after a successful run")
    parser.add_argument("--allow-native-hud-pixel-differences",action="store_true",
                        help="require exact VM/tick/map for native HUD while retaining its pixel and alpha differences for portable visual review")
    parser.add_argument("--pointer",type=int,nargs=2,default=(-1,-1),metavar=("X","Y"),
                        help="default pointer outside the window avoids the hover's real-wall-time delay")
    args = parser.parse_args()
    data, seed = args.data_root.resolve(strict=True), args.seed_root.resolve(strict=True)
    output = args.output.resolve()
    if data == seed or data in seed.parents or seed in data.parents or any(
        parent == output or parent in output.parents for parent in (data, seed)
    ):
        raise ValueError("data, seed and output must be separate directories")
    if args.frames <= 0:
        raise ValueError("frames must be positive")
    if not (seed / "UserData").is_dir():
        raise ValueError("seed must be an isolated profile with UserData")
    output.mkdir(parents=True, exist_ok=False)
    base = output / "baseline";base.mkdir()
    candidate = output / "candidate";candidate.mkdir()
    probes = [
        compile_probe(args.baseline_build.resolve(strict=True), base, False),
        compile_probe(args.candidate_build.resolve(strict=True), candidate, True),
    ]
    results = {}
    equal = True
    for house in args.houses:
        before = run_probe(probes[0], output / f"{house}-baseline", data, seed, house, args.frames, "default",args.keep_profiles,args.pointer)
        after = run_probe(probes[1], output / f"{house}-default", data, seed, house, args.frames, "default",args.keep_profiles,args.pointer)
        scenarios = [("default", before, after)]
        for profile in args.profile:
            left = after
            if profile == "native-hud":
                left = run_probe(probes[1], output / f"{house}-native-hud-reference",
                                 data, seed, house, args.frames, "native-hud-reference", args.keep_profiles,args.pointer)
            if profile in ("model-pose", "model-pose-checked"):
                reference = output / f"{house}-model-pose-reference"
                if not reference.exists():
                    left = run_probe(probes[1], reference, data, seed, house, args.frames,
                                     "model-pose-reference", args.keep_profiles, args.pointer)
                else:
                    left = reference / "hashes.csv"
            if profile in ("offscreen-model", "offscreen-model-camera", "native-hud-coverage"):
                reference = profile+"-reference"
                left = run_probe(probes[1], output / f"{house}-{reference}",
                                 data, seed, house, args.frames, reference, args.keep_profiles,args.pointer)
            if profile == "person-check":
                left = run_probe(probes[1], output / f"{house}-person-check-reference",
                                 data, seed, house, args.frames, "person-check-reference", args.keep_profiles,args.pointer)
            if profile == "camera-batch":
                left = run_probe(probes[1], output / f"{house}-camera-reference",
                                 data, seed, house, args.frames, "camera-reference", args.keep_profiles,args.pointer)
            right = run_probe(probes[1], output / f"{house}-{profile}",
                              data, seed, house, args.frames, profile,args.keep_profiles,args.pointer)
            scenarios.append((profile,left,right))
        for label, left, right in scenarios:
            result = compare(left, right)
            results[f"{house}-{label}"] = result
            required = ("tick","vm") if label=="native-hud" and args.allow_native_hud_pixel_differences else ("tick","vm","pixels")
            equal &= result["map_equal"] and result["scene_equal"] is not False and all(result["mismatches"][key]["count"] == 0 for key in required)
            print(f"{house}-{label}: {json.dumps(result, sort_keys=True)}", flush=True)
            (output / "report.json").write_text(json.dumps(results, indent=2) + "\n")
    return 0 if equal else 1


if __name__ == "__main__":
    sys.exit(main())
