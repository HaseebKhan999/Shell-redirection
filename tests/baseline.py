"""Check the original xv6 shell before adding stderr redirection."""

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
    ("cat input missing 2> err", "cat: cannot open missing\n"),
    ("cat err", "hello\n"),
    ("echo 2 > number", ""),
    ("cat number", "2\n"),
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
    print("Baseline confirmed. The original shell redirects stdout for 2>.")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="xv6 baseline ") as directory:
        run_tests(Path(directory))
