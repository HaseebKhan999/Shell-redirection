"""Run the redirection checks in an isolated xv6 guest."""

from itertools import permutations
from pathlib import Path
import re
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
    ("echo unexpected 2> .", "open . failed (destination is a directory)\n"),
    ("echo unexpected 2> absent/err", "open absent/err failed (parent path unavailable)\n"),
    ("cat missing", "cat: cannot open missing\n"),
    ("echo ready", "ready\n"),
]


ERROR = "cat: cannot open missing\n"
BOTH = "hello\n" + ERROR
CASES += [
    # A copy captures the binding at this point, not at the end.
    ("cat input missing > log 2>&1", ""),
    ("cat log", BOTH),
    ("cat input missing 2>&1 > log", ERROR),
    ("cat log", "hello\n"),
    ("cat input missing 2>&1>log", ERROR),
    ("cat log", "hello\n"),
    ("cat missing 2>&1 | cat", ERROR),
    ("echo redirected 2> err 1>&2", ""),
    ("cat err", "redirected\n"),
    ("echo duplicate 1>&1", "duplicate\n"),
    ("echo second >first >second", ""),
    ("cat first", ""),
    ("cat second", "second\n"),
    ("(echo inner >inside; echo outer) >outside", ""),
    ("cat inside", "inner\n"),
    ("cat outside", "outer\n"),
    # Open the combined target once and share its offset.
    ("cat input missing &>combined", ""),
    ("cat combined", BOTH),
    ("echo extra &>>combined", ""),
    ("cat combined", BOTH + "extra\n"),
    ("&>combined cat input missing", ""),
    ("cat combined", BOTH),
    ("nosuchcmd &>combined", ""),
    ("cat combined", "exec nosuchcmd failed\n"),
    # Append creates absent targets and preserves existing bytes.
    ("cat missing 2>>errors", ""),
    ("cat absent 2>> errors", ""),
    ("cat errors", ERROR + "cat: cannot open absent\n"),
    ("echo start > text", ""),
    ("echo next >>text", ""),
    ("echo last 1>>text", ""),
    ("cat text", "start\nnext\nlast\n"),
    ("cat missing 2>errors", ""),
    ("cat errors", ERROR),
    # Reusing a closed slot must not close the new file.
    ("cat input missing 2>&-", "hello\n"),
    ("echo quiet 1>&-", ""),
    ("cat missing 2>&- 2>err", ""),
    ("cat err", ERROR),
    ("echo reopened 1>&- >out", ""),
    ("cat out", "reopened\n"),
    ("echo redirected 1>&- 2>err 1>&2", ""),
    ("cat err", "redirected\n"),
    ("(echo piped | cat) 2>&-", "piped\n"),
    ("cat missing", ERROR),
    # Invalid syntax is rejected before any open or exec.
    ("echo stop 2>&", "redirect: expected FD 0, 1, 2 or - after >&\n"),
    ("echo stop 2>&10", "redirect: expected FD 0, 1, 2 or - after >&\n"),
    ("echo stop 2>&file", "redirect: expected FD 0, 1, 2 or - after >&\n"),
    ("echo stop 1>&- 2>&1", "redirect: cannot duplicate FD 1 to FD 2\n"),
    ("echo stop &>", "missing file for redirection\n"),
    ("echo stop 2>>", "missing file for redirection\n"),
    ("echo stop &>input/out", "open input/out failed (parent is not a directory)\n"),
    ("cat <missing", "open missing failed (cannot read input)\n"),
    ("fdtrace status", "fdtrace off\n"),
    ("fdtrace unknown", "usage: fdtrace [on|off|status]\n"),
    ("fdcheck", "fdcheck OK\n"),
    ("fdtrace on", "fdtrace on\n"),
    ("fdtrace status", "fdtrace on\n"),
    ("cat input missing > log 2>&1",
     "[fd PID] OPEN   log -> 6  (truncate)\n"
     "[fd PID] DUP2   6 -> 1  (log)\n"
     "[fd PID] CLOSE  6\n"
     "[fd PID] DUP2   1 -> 2  (log)\n"
     "[fd PID] EXEC   cat | 0=console  1=log  2=log\n"),
    ("cat missing 2>&-",
     "[fd PID] CLOSE  2\n"
     "[fd PID] EXEC   cat | 0=console  1=console  2=closed\n"),
    ("fdcheck",
     "[fd PID] EXEC   fdcheck | 0=console  1=console  2=console\nfdcheck OK\n"),
    ("fdtrace off", "fdtrace off\n"),
    ("cat log", BOTH),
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
    # The kernel probe is never installed on the normal project disk.
    shutil.copy(ROOT / "tests/fdcheck.c", build / "user")
    with (build / "Makefile").open("a") as makefile:
        makefile.write("\nUPROGS += user/_fdcheck\nfs.img: user/_fdcheck\n")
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
            if "[fd PID]" in expected:
                ids = set(re.findall(r"\[fd (\d+)\]", transcript))
                if len(ids) == 1:
                    transcript = transcript.replace(f"[fd {ids.pop()}]", "[fd PID]")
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
