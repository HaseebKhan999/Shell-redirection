"""Run the redirection checks in an isolated xv6 guest."""

from itertools import permutations
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory

import pexpect

ROOT = Path(__file__).resolve().parents[1]
# Expected console output after each command, excluding the prompt and input.
CASES = [
    ("echo hello > input", ""),
    ("cat < input", "hello\n"),
    ("cat input missing 2> err", "hello\n"),
    ("cat err", "cat: cannot open missing\n"),
    # A real argument 2 and a digit at the end of a word stay intact.
    ("echo 2 > number", ""),
    ("cat number", "2\n"),
    ("echo file2> word", ""),
    ("cat word", "file2\n"),
    ("echo 2 20 22", "2 20 22\n"),
    # Compact syntax, truncation, and redirections before the command.
    ("echo clean 2>err", "clean\n"),
    ("cat err", ""),
    ("2>err cat missing", ""),
    ("cat err", "cat: cannot open missing\n"),
    ("nosuchcmd 2>err", ""),
    ("cat err", "exec nosuchcmd failed\n"),
    # Each stream has a different destination.
    ("cat input missing > out 2> err", ""),
    ("cat out", "hello\n"),
    ("cat err", "cat: cannot open missing\n"),
    ("cat 2> err < input > copy", ""),
    ("cat copy", "hello\n"),
    ("cat err", ""),
    ("cat input missing 2>err | cat", "hello\n"),
    ("cat err", "cat: cannot open missing\n"),
]

# Exercise each order with distinct files for stdin, stdout and stderr.
# Remove both outputs so an earlier success cannot hide a failed redirect.
for order in permutations(["< input", "> both", "2> errors"]):
    CASES.extend([
        ("(cat; cat missing) " + " ".join(order), ""),
        ("cat both", "hello\n"),
        ("cat errors", "cat: cannot open missing\n"),
        ("rm both errors", ""),
    ])

CASES += [
    # An invalid target must prevent execution and preserve diagnostics.
    ("echo unexpected 2>", "missing file for redirection\n"),
    ("echo unexpected 2> > out", "missing file for redirection\n"),
    ("echo unexpected 2> .", "open . failed\n"),
    ("echo unexpected 2> absent/err", "open absent/err failed\n"),
    ("cat missing", "cat: cannot open missing\n"),
    ("echo ready", "ready\n"),
]


def run_tests(build):
    # Build a fresh disk without touching the developer's fs.img.
    for name in ("Makefile", "README"):
        shutil.copy(ROOT / name, build)
    for name in ("kernel", "mkfs", "user"):
        (build / name).mkdir()
        for src in (ROOT / name).iterdir():
            if src.suffix in {".c", ".h", ".S", ".ld", ".pl"} and src.name != "usys.S":
                shutil.copy(src, build / name)
    subprocess.run(["make", "-s", "-j4", "kernel/kernel", "fs.img"], cwd=build, check=True)
    with pexpect.spawn(
        "make", ["-s", "qemu"], cwd=str(build), encoding="utf-8", echo=False, timeout=20,
    ) as vm:
        vm.expect_exact("init: starting sh")
        vm.expect_exact("$ ")
        for command, expected in CASES:
            vm.sendline(command)
            vm.expect_exact("$ ")
            transcript = vm.before.replace("\r", "")
            if transcript != command + "\n" + expected:
                raise SystemExit(
                    f"FAIL {command}\nExpected output: {expected!r}\n"
                    f"Received (including input): {transcript!r}"
                )
            print(f"PASS  {command}  ->  {expected.rstrip() or '(silent)'}")
        vm.send("\x01x")  # QEMU exit sequence, Ctrl-A then x
        vm.expect(pexpect.EOF)
    print(f"All {len(CASES)} redirection checks passed.")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="xv6 redirection ") as directory:
        run_tests(Path(directory))
