# SPDX-License-Identifier: MPL-2.0
"""Check Vita edit mode on Linux with a local Casa 69 profile.

Configure a Release Linux tree with CMAKE_EXPORT_COMPILE_COMMANDS=ON and
build odh_engine and odh_original_ui. Supply the game directory and a profile
containing UserData. Only disposable copies are opened by the probe.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile


def compile_probe(build, scratch):
    db = json.loads((build / "compile_commands.json").read_text())
    tests = Path(__file__).resolve().parent
    app = tests.parent / "engine/odh-engine/src/app"
    sources = [app / "App.cpp", app / "WorldPicking.cpp", tests / "vita_edit_scene_probe.cpp"]
    objects = []
    for src in sources:
        entry = next(item for item in db if Path(item["file"]).resolve() ==
                     (src if src.parent == app else app / "App.cpp"))
        args = shlex.split(entry["command"])
        obj = scratch / (src.stem + ".o")
        args[args.index("-o") + 1] = str(obj)
        args[args.index("-c") + 1] = str(src)
        args[1:1] = ["-std=c++20", "-DODH_TEST_PORTABLE_EDIT_SCENE", "-I" + str(tests.parent / "tools")]
        if shutil.which("ccache"):
            args.insert(0, "ccache")
        subprocess.run(args, cwd=entry["directory"], check=True)
        objects.append(obj)
    libs = build / "engine"
    pango = shlex.split(subprocess.check_output(["pkg-config", "--libs", "pangocairo"], text=True))
    exe = scratch / "probe"
    subprocess.run([shlex.split(entry["command"])[0], *objects, "-Wl,--start-group", libs / "libodh_engine.a",
                    libs / "original-ui/libodh_original_ui.a", "-Wl,--end-group", *pango,
                    "-lz", "-pthread", "-o", exe], check=True)
    return exe


def run(exe, game, profile, arm):
    trial = exe.parent / arm
    trial.mkdir()
    cache = trial / "cache"
    cache.mkdir()
    save = trial / "profile"
    save.mkdir()
    shutil.copytree(profile / "UserData", save / "UserData")
    (save / "sims_options.txt").write_text(
        "HandheldGraphicsVersion=4\nShadows=1\nLighting=1\nTerrainDetail=2\nCharacterDetail=2\nAntiAlias=0\n")
    out = subprocess.check_output([exe, game, save, cache, arm], cwd=trial)
    rows = [line for line in out.splitlines() if line.startswith((b"[edit] ", b"[pickup] ", b"[catalog-test] "))]
    if len(rows) != 38 or not rows[-2].startswith(b"[pickup] ") or not rows[-1].startswith(b"[catalog-test] "):
        raise RuntimeError(f"incomplete {arm} report")
    print(arm, hashlib.sha256(b"\n".join(rows)).hexdigest(), rows[-2].decode(), rows[-1].decode())
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "game", "profile"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        exe = compile_probe(args.build.resolve(), Path(temp))
        reference, packet = [run(exe, args.game.resolve(), args.profile.resolve(), arm)
                             for arm in ("software", "packet")]
        for a, b in zip(reference, packet):
            if a != b:
                raise RuntimeError(f"edit mode mismatch {a!r} vs {b!r}")
    print("Matched VM and pick IDs across 36 views, camera movement, pickup, cancellation and the catalog sample.")


if __name__ == "__main__":
    main()
