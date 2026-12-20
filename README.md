# Shell redirection in xv6

CS-333 Operating Systems · Fall 2026 · CS14A · Gp-A2 · Module 22

The goal is to make `2> file` send standard error to a file while
preserving standard input (`<`) and standard output (`>`). A bad destination
must produce a visible diagnostic and leave the shell usable.

## Checkpoints

1. **Baseline** (current). Build and boot xv6. Reproduce the original behavior
   and compare the console with the contents of the redirected file.
2. **Implement 2>** in `user/sh.c`. Recognize the operator at a token boundary,
   redirect descriptor 2 and keep ordinary arguments like `2` and `file2` intact.
   Test output and errors from the same command.
3. **Combined redirection and failures**. Exercise `<`, `>` and `2>` together,
   check missing filenames, directories and inaccessible paths, and verify
   recovery. Test an existing destination, a pipe and ordinary redirection.
4. **Analysis and regression tests**. Compare before and after, trace descriptor
   allocation and duplication, and run xv6 user tests. Record actual results,
   limitations and each member's verified contributions.
5. **Submission and viva**. Rehearse the demo, prepare the report and check a
   clean build from the source ZIP. Include both members' names and CMS IDs in the submission
   README and report. Use `CS333_Gp-A2_M22.zip` and `CS333_Gp-A2_M22.pdf`.

For each checkpoint, run the automated checks, repeat the key case at the
xv6 prompt and review the result together before merging the tested branch.

## Build and run

The starting point is [MIT xv6-riscv](https://github.com/mit-pdos/xv6-riscv/tree/f780d7850765d74cbdcd1fff4b822d8829f7c9bd)
at `f780d7850765d74cbdcd1fff4b822d8829f7c9bd` from the local checkout.
Confirm the instructor-approved revision before submission. The upstream
license and README are retained. The upstream GitHub Actions workflow is
omitted. The Makefile quotes the compiler path mapping so directories with
spaces work. The shell and kernel are unchanged at checkpoint 1.

Tested on Ubuntu 26.04.1 LTS (x86-64) with GNU Make 4.4.1,
riscv64-linux-gnu-gcc 15.2.0 and QEMU 10.2.1. The build also uses host GCC,
RISC-V binutils, Perl and bc. The automated check uses Python 3 and pexpect
(tested with 3.14.4 and 4.9.0).

From the repository root on Linux, run the following commands.

```sh
python3 tests/baseline.py
make qemu
```

The script checks the original behavior in a fresh temporary build.
It should print seven PASS lines. After the feature is implemented, the two
observations involving `err` should change. Run this baseline on the original
checkpoint for comparison.

In QEMU, enter the commands below one at a time at the xv6 `$` prompt.
Use **Ctrl+A**, release, then **X** to exit. To reset the guest disk,
`make clean` removes the build products and `fs.img`, including guest files.

## Checkpoint 1 results

These results were observed in a fresh xv6 guest with no file named `missing`.
The expected column describes the **original** shell. Silent means only the
next prompt appeared.

| xv6 command | Expected console output | Observed console output |
| --- | --- | --- |
| `echo hello > input` | Silent | Silent |
| `cat < input` | `hello` | `hello` |
| `cat input missing 2> err` | `cat: cannot open missing` | `cat: cannot open missing` |
| `cat err` | `hello` | `hello` |
| `echo 2 > number` | Silent | Silent |
| `cat number` | `2` | `2` |
| `echo ready` | `ready` | `ready` |

In `user/sh.c`, the original tokenizer reads `2` as an argument and `>` as
a separate operator. The shell redirects descriptor 1 to `err`. The program
`cat` writes the contents of `input` to descriptor 1, then reports the missing
file on descriptor 2 and exits before reaching the argument `2`.

With the feature implemented, the same command should print `hello` on the
console and `cat err` should print `cat: cannot open missing`. The space in
`echo 2 > number` must keep the digit as an ordinary argument.

## Attribution and team record

MIT xv6 is distributed under the included [license](LICENSE). The module
requirements come from the CS-333 Fall 2026 handout, section 7, module 22.
See the [xv6 book](https://github.com/mit-pdos/xv6-riscv-book) for background
on file descriptors and shell execution.

OpenAI Codex assisted with setup, the Makefile fix, baseline test code,
QEMU runs and this documentation. Record further assistance and the team's
own implementation, verification, analysis and writing as the work proceeds.
