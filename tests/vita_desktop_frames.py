# SPDX-License-Identifier: MPL-2.0
"""Compare two desktop builds using identical disposable Casa 69 saves.

Build each tree as described in vita_edit_scene_equivalence.py, then run
python3 tests/vita_desktop_frames.py OLD_BUILD NEW_BUILD GAME PROFILE
from the newer source tree. Both builds need compile_commands.json.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile


def capture(build, game, profile, trial):
    trial.mkdir()
    db = json.loads((build / "compile_commands.json").read_text())
    entry = next(row for row in db if row["file"].endswith("/app/App.cpp"))
    root = Path(entry["file"]).parents[4]
    args = shlex.split(entry["command"])
    obj = trial / "probe.o"
    args[args.index("-o") + 1] = str(obj)
    args[args.index("-c") + 1] = str(Path(__file__).with_suffix(".cpp").resolve())
    args[1:1] = ["-std=c++20", "-I" + str(root / "tools")]
    subprocess.run(args, cwd=entry["directory"], check=True)
    exe = trial / "probe"
    libs = build / "engine"
    pango = shlex.split(subprocess.check_output(["pkg-config", "--libs", "pangocairo"], text=True))
    subprocess.run([args[0], obj, "-Wl,--start-group", libs / "libodh_engine.a",
                    libs / "original-ui/libodh_original_ui.a", "-Wl,--end-group", *pango,
                    "-lz", "-pthread", "-o", exe], check=True)
    save = trial / "profile"
    shutil.copytree(profile / "UserData", save / "UserData")
    if (profile / "sims_options.txt").is_file():
        shutil.copyfile(profile / "sims_options.txt", save / "sims_options.txt")
    cache = trial / "cache"
    cache.mkdir()
    output = subprocess.check_output([exe, game, save, cache], cwd=trial)
    rows = [row for row in output.splitlines(keepends=True) if row.startswith(b"[desktop] ")]
    if len(rows) != 44:
        raise RuntimeError(f"incomplete desktop record for {build}")
    print(build, hashlib.sha256(b"".join(rows)).hexdigest())
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("before", "after", "game", "profile"):
        parser.add_argument(arg, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        left, right = [capture(build, args.game, args.profile, Path(scratch) / name)
                       for name, build in (("before", args.before), ("after", args.after))]
        for a, b in zip(left, right):
            if a != b:
                raise RuntimeError(f"VM or pixel hash mismatch {a!r} vs {b!r}")
    print("Matched VM and pixel hashes on 44 desktop frames.")


if __name__ == "__main__":
    main()
