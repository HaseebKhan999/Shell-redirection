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


ANSI = re.compile(r"\x1b\[[0-9;]*m")


def check_ui(vm):
    """Exercise the interactive interface before switching to plain mode."""
    def require(ok, transcript):
        if not ok:
            raise SystemExit(f"FAIL terminal UI: {transcript!r}")

    def run(command, prompt="xv6 "):
        vm.sendline(command)
        vm.expect_exact("$ ")
        raw = vm.before.replace("\r", "")
        text = ANSI.sub("", raw)
        require(text.startswith(command + "\n") and text.endswith(prompt), raw)
        if prompt:
            require(raw.endswith("\x1b[0m "), raw)
        else:
            require("\x1b" not in raw, raw)
        return raw, text[len(command) + 1:len(text) - len(prompt)]

    banner = vm.before.replace("\r", "")
    require("Shell redirection" in banner and "fdtrace on" in banner and
            "ui off" in banner and "\x1b[" in banner, banner)
    require(run("ui status")[1] == "ui on\n", "initial UI status")
    require(run("ui invalid")[1] == "usage: ui [on|off|status]\n", "UI usage")
    run("echo hello > input")
    raw, output = run("fdplan cat input missing >uiout 2>&1")
    require("PLAN  cat" in output and output.count("file  uiout") == 2 and
            "\x1b[1;36mstdin" in raw, raw)
    run("fdaudit on")
    raw, output = run("echo hello >uiout")
    require("temp opened=1 closed=1" in output and "\x1b[1;32mPASS" in raw, raw)
    run("fdaudit off")
    active = "xv6 [trace] "
    run("fdtrace on", active)
    raw, output = run("cat input missing > uilog 2>&1", active)
    for code, label in [(36, "OPEN"), (35, "DUP2"), (33, "CLOSE"), (32, "EXEC")]:
        require(f"\x1b[1;{code}m{label}" in raw, raw)
    require("FD   STREAM    BEFORE       AFTER" in output, output)
    require("0   stdin     console      console" in output, output)
    require("1   stdout    console      file  uilog" in output, output)
    require("2   stderr    console      file  uilog" in output, output)

    _, output = run("cat input missing 2>&1 > uiout", active)
    require("1   stdout    console      file  uiout" in output and
            "2   stderr    console      console" in output and
            output.endswith(ERROR), output)
    _, output = run("cat missing 2>&-", active)
    require("2   stderr    console      closed" in output and ERROR not in output, output)
    _, output = run("cat <input 2>&1 | cat > uipipe", active)
    require(output.count("FD   STREAM") == 2 and
            "0   stdin     console      file  input" in output and
            "2   stderr    console      pipe-write" in output and
            "0   stdin     console      pipe-read" in output, output)
    raw, output = run("echo no 2> .", active)
    require("\x1b[1;31mERROR" in raw and "destination is a directory" in output
            and "EXEC" not in output, output)
    require(run("fdcheck", active)[1].endswith("fdcheck OK\n"), "trace cleanup")
    run("ui off", "")
    require(run("fdtrace status", "")[1] == "fdtrace on\n", "tracing remains on")
    run("fdtrace off", "")
    # Byte-for-byte checks here include any stray ANSI codes in saved output.
    for name, expected in [("uilog", BOTH), ("uiout", "hello\n"), ("uipipe", "hello\n")]:
        require(run("cat " + name, "")[1] == expected, name)
    run("ui on")
    run("echo ui on > script")
    run("sh < script 2> scriptlog")
    run("ui off", "")
    # The nested shell prints two literal prompts into scriptlog.
    vm.sendline("cat scriptlog")
    vm.expect_exact("cat scriptlog\r\n$ ui: interactive console required\r\n$ $ ")
    print("PASS  terminal UI, stream maps, trace isolation and plain mode")


def check_tools(vm):
    """Check complete plans, kernel-backed audits and the on-disk example runner."""
    def run(command):
        vm.sendline(command)
        vm.expect_exact("$ ", timeout=60)
        transcript = vm.before.replace("\r", "")
        if not transcript.startswith(command + "\n") or "\x1b" in transcript:
            raise SystemExit(f"Unexpected plain output: {transcript!r}")
        return transcript[len(command) + 1:]

    def require(ok, output):
        if not ok:
            raise SystemExit(f"FAIL descriptor tools: {output!r}")

    def exact(command, expected):
        output = run(command)
        require(output == expected, (command, expected, output))

    exact("fdplan", "usage: fdplan command\n")
    exact("fdplan echo bad >input 2>", "missing file for redirection\n")
    exact("fdplanner", "exec fdplanner failed\n")
    output = run("  fdplan (echo x >input; rm input) &>>newlog; cat <absent | cat 2>&- &")
    require(output.count("  PLAN  ") == 4 and "background" in output and
            "append newlog" in output and "read absent" in output and
            "stdout    console      file  input" in output and
            "stdout    console      file  newlog" in output and
            "stderr    console      closed" in output and
            "pipe-read" in output and "pipe-write" in output, output)
    exact("cat input", "hello\n")
    exact("cat newlog", "cat: cannot open newlog\n")
    exact("fdplan echo " + "x" * 87 + "rm input", "sh: input line too long\n")
    exact("cat input", "hello\n")
    output = run("fdplan echo x 1>&- 2>&1")
    require("cannot copy closed FD 1" in output and "PLAN  echo" not in output, output)
    output = run("fdplan cat <missing 2>&1 >out")
    require("stdout    console      file  out" in output and
            "stderr    console      console" in output and "failed" not in output, output)
    output = run("fdplan cat >closed 2>&1")
    require(output.count("file  closed") == 2, output)
    print("PASS  plans preserve files, order, groups, pipes and closed slots")

    exact("fdaudit status", "fdaudit off\n")
    exact("fdaudit wrong", "usage: fdaudit [on|off|status]\n")
    exact("fdaudit on", "fdaudit on\n")
    exact("fdaudit status", "fdaudit on\n")

    def audit(command, counts, rest=""):
        output = run(command)
        pattern = r"\[audit \d+\] \w+  temp opened=(\d+) closed=\1  unexpected=none  missing=none  PASS\n"
        found = sorted(int(n) for n in re.findall(pattern, output))
        require(found == counts and re.sub(pattern, "", output) == rest, output)

    audit("cat input missing >audout 2>auderr", [2])
    audit("cat missing 2>&- 2>auderr", [0])
    audit("cat input missing 2>&-", [0], "hello\n")
    audit("echo x >closed 2>&1", [1])
    audit("cat input missing 2>auderr | cat >audout", [3, 3])
    audit("(echo hello | cat) 1>&- 2>&-", [2, 2])
    audit("fdcheck", [0], "fdcheck OK\n")
    exact("fdtrace on", "fdtrace on\n")
    output = run("fdcheck")
    require("EXEC   fdcheck" in output and "missing=none  PASS\nfdcheck OK\n" in output,
            output)
    output = run("fdplan echo x >audout")
    require("  PLAN  echo" in output and "[audit" not in output and "[fd" not in output,
            output)
    exact("fdtrace off", "fdtrace off\n")
    exact("fdaudit off", "fdaudit off\n")
    exact("cat audout", "hello\n")
    exact("cat auderr", ERROR)
    print("PASS  audit counts, pipe slot reuse, trace cleanup and stream isolation")

    exact("echo keep >log", "")
    for command in ("fddemo", "fddemo 2>&-"):
        output = run(command)
        require(output.count("PASS  exit expected") == 10 and
                'expected "hello\\n"  actual "hello\\n"' in output and
                "FAIL" not in output and output.endswith("fddemo: 10/10 passed\n"), output)
    exact("cat log", "keep\n")
    exact("cat input", "hello\n")
    output = run("ls")
    require(not re.search(r"^fdd\d+\s", output, re.M), output)
    print("PASS  live demo twice, including closed stderr, cleanup and existing files")


def check_bad_descriptors(build):
    """Introduce faults only in the disposable copy after testing the real shell."""
    source = build / "user/sh.c"
    original = source.read_text()
    marker = "    uint actual = fdmask();"
    if original.count(marker) != 1:
        raise SystemExit("Update the temporary fault injection point in sh.c")
    source.write_text(original.replace(marker, '    dup(0); close(1);\n' + marker))
    subprocess.run(["make", "-s", "fs.img"], cwd=build, check=True)
    with pexpect.spawn("make", ["-s", "qemu"], cwd=str(build), encoding="utf-8",
                       echo=False, timeout=30) as vm:
        vm.expect_exact("$ ")
        for cmd in ("ui off", "fdaudit on", "touchme"):
            vm.sendline(cmd)
            vm.expect_exact("$ ")
        # The first free slot after the three streams and diagnostic FDs is 6.
        if "unexpected=6  missing=1  FAIL" not in vm.before or "exec touchme" in vm.before:
            raise SystemExit(f"FAIL fault injection: {vm.before!r}")
        vm.sendline("fdaudit off")
        vm.expect_exact("$ ")
        vm.sendline("echo ready")
        vm.expect_exact("$ ")
        if vm.before.replace("\r", "") != "echo ready\nready\n":
            raise SystemExit(f"FAIL recovery: {vm.before!r}")
        vm.send("\x01x")
        vm.expect(pexpect.EOF)
    print("PASS  audit rejects an extra descriptor and a missing stream before exec")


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
        check_ui(vm)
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
        check_tools(vm)
        vm.send("\x01x")  # QEMU exit sequence, Ctrl-A then x
        vm.expect(pexpect.EOF)
    check_bad_descriptors(build)
    print(f"All {len(CASES)} redirection checks passed.")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="xv6 redirection ") as directory:
        run_tests(Path(directory))
