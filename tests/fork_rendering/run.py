#!/usr/bin/env python3
"""Checks what this fork adds to Godot (FSR 3/4, ray traced lighting) by drawing it. See README.md.

    python tests/fork_rendering/run.py [name ...] [--godot PATH] [--allow-skips] [--verbose]

Run it after merging upstream and building the editor. Opens a small window for each test in turn.
Windows, a graphics card that can trace rays, and AMD's FSR DLLs next to the executable are needed to
check everything; what can't be checked counts as failed unless --allow-skips is given, because a merge
that breaks how support is found looks just the same. Exits with 0 if all is well.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
BIN = HERE.parent.parent / "bin"
TIMEOUT = 180  # Seconds.
BAD = re.compile(r"^\s*(FAIL|SKIP) |SCRIPT ERROR|Parse Error|^ERROR")
# Printed though all is well: Godot's shader reflection doesn't know what a ray query is.
EXPECTED = re.compile(r"OpTypeRayQueryKHR is not supported yet")

# Name: script, Godot's arguments, the script's arguments, whether to leave AMD's DLLs out.
TESTS = {
    "api": ("api_test.gd", ["--headless"], [], False),
    "fsr": ("fsr_test.gd", [], [], False),
    "fsr_without_dlls": ("fsr_test.gd", [], ["--without-dlls"], True),
    "ray_traced_lighting": ("ray_traced_lighting_test.gd", [], [], False),
    "ray_query": ("ray_query_test.gd", [], [], False),
}


def find_godot():
    found = sorted(BIN.glob("godot.*editor*console*")) or sorted(BIN.glob("godot.*editor*"))
    if not found:
        sys.exit(f"no editor in {BIN}: build it, or give --godot")
    return max(found, key=lambda p: p.stat().st_mtime)


def without_dlls(godot, folder):
    """The same Godot in a folder of its own, where AMD's DLLs aren't."""
    for file in godot.parent.glob(godot.name.replace(".console", "").removesuffix(godot.suffix) + "*" + godot.suffix):
        try:
            os.link(file, folder / file.name)
        except OSError:  # Another drive.
            shutil.copy2(file, folder / file.name)
    if (godot.parent / "GodotSharp").is_dir():  # .NET builds don't start without it.
        shutil.copytree(godot.parent / "GodotSharp", folder / "GodotSharp")
    return folder / godot.name


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("names", nargs="*", help=f"tests to run, of: {', '.join(TESTS)} (default: all)")
    parser.add_argument("--godot", type=Path, help="the editor to test (default: the newest in bin/)")
    parser.add_argument("--allow-skips", action="store_true", help="pass though something can't be checked here")
    parser.add_argument("--verbose", "-v", action="store_true", help="print all the tests' output")
    opts = parser.parse_args()
    if unknown := set(opts.names) - set(TESTS):
        parser.error(f"no test {', '.join(sorted(unknown))}")
    godot = (opts.godot or find_godot()).resolve()
    print(f"testing {godot}")

    failed = []
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as temp:
        # One at a time: they share a shader cache, and Godots that fill it together trip over each other.
        for name in opts.names or TESTS:
            script, engine_args, args, no_dlls = TESTS[name]
            executable = without_dlls(godot, Path(temp)) if no_dlls else godot
            command = [executable, *engine_args, "--path", HERE, "--script", f"res://{script}", "--", *args]
            log = Path(temp) / f"{name}.log"
            late = False
            with open(log, "wb") as out:
                try:
                    code = subprocess.run(command, stdout=out, stderr=subprocess.STDOUT, timeout=TIMEOUT).returncode
                except subprocess.TimeoutExpired:
                    late = True
            lines = [line for line in log.read_text("utf-8", "replace").splitlines() if not EXPECTED.search(line)]
            bad = [
                line
                for line in lines
                if BAD.search(line) and not (opts.allow_skips and line.strip().startswith("SKIP"))
            ]
            if late:
                bad.append(f"not done after {TIMEOUT} s")
            elif not any(line.startswith("FAILS: ") for line in lines):
                bad += ["didn't get to its end:"] + lines[-10:]
            elif code != 0 and not bad:
                bad.append(f"exited with {code}")
            print(f"{'FAIL' if bad else 'ok  '} {name}")
            for line in lines if opts.verbose else bad:
                print("     " + line)
            if bad:
                failed.append(name)
    print(f"failed: {', '.join(failed)}" if failed else "all is well")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
