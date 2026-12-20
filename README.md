# Shell redirection in xv6

CS-333 Operating Systems · Fall 2026 · CS14A · Gp-A2 · Module 22

The goal is to make `2> file` send standard error to a file while
preserving standard input (`<`) and standard output (`>`). A bad destination
must produce a visible diagnostic and leave the shell usable.

## Verified behavior

The team ran the parsing and execution exercises together. Testing covered
the original shell, the modified shell, all six orders of three distinct
redirections, failure handling and recovery. The automated runs passed 53
shell checks and all 74 enabled xv6 user tests. The sections below include
commands, expected results and a descriptor trace.

## Build and run

The starting point is [MIT xv6-riscv](https://github.com/mit-pdos/xv6-riscv/tree/f780d7850765d74cbdcd1fff4b822d8829f7c9bd)
at `f780d7850765d74cbdcd1fff4b822d8829f7c9bd` from the local checkout.
The upstream
license and README are retained. The upstream GitHub Actions workflow is
omitted. The Makefile quotes the compiler path mapping so directories with
spaces work. The shell change is confined to `user/sh.c`. The kernel is unchanged.

Tested on Ubuntu 26.04.1 LTS (x86-64) with GNU Make 4.4.1,
riscv64-linux-gnu-gcc 15.2.0 and QEMU 10.2.1. The build also uses host GCC,
RISC-V binutils, Perl and bc. The automated check uses Python 3 and pexpect
(tested with 3.14.4 and 4.9.0).

From the repository root on Linux, run the following commands.

```sh
python3 tests/redirection.py
make qemu
```

The script runs 53 checks in a temporary build with its own guest disk.
The [original seven checks](https://github.com/HaseebKhan999/Shell-redirection/tree/aad791d8d491856879086951a301b3c7539a2c75)
are available at the baseline commit as `tests/baseline.py`.

In QEMU, enter the commands below one at a time at the xv6 `$` prompt.
Use **Ctrl+A**, release, then **X** to exit. To reset the guest disk,
`make clean` removes the build products and `fs.img`, including guest files.

## Checkpoint 4 analysis and regressions

On a fresh build in an independent directory, `make qemu` followed by
`usertests` at the xv6 prompt ran all 74 enabled cases in `user/usertests.c`
(68 quick and 6 slow). All 74 reported `OK`, the program printed
`ALL TESTS PASSED`, and a subsequent `echo ready` printed `ready`.
Use a disposable guest disk for this full run. The final two cases
deliberately exhaust blocks and inodes. Both reported `OK` after their
expected allocation errors. These system tests complement the 53
shell-specific checks in `tests/redirection.py`.

The two exercises below start with `echo hello > input` in xv6. Leave
`missing` absent. Run each command separately. The observations below are
from a fresh QEMU guest. A silent command returns directly to the prompt.

| Exercise | Command | Expected and observed console output |
| --- | --- | --- |
| Parsing | `echo 2 > number` | Silent |
| Parsing | `cat number` | `2` |
| Parsing | `echo hello 2>number` | `hello` |
| Parsing | `cat number` | Silent |
| Execution | `cat input missing 2> pipeerr \| cat` | `hello` |
| Execution | `cat pipeerr` | `cat: cannot open missing` |
| Execution | `cat missing` | `cat: cannot open missing` |
| Execution | `usertests sharedfd` | `test sharedfd: OK` and `ALL TESTS PASSED` |

In the first exercise, the space between `2` and `>` leaves a digit for
`echo` to print. In the third command, `2>` redirects errors and truncates
the existing file at open time. A successful `echo` produces no errors,
so the last `cat number` reads an empty file.

In the second exercise, the pipe carries descriptor 1 to the receiving
`cat`. Only the sending process redirects descriptor 2. Running
`cat missing` again shows that the next child still inherits the console
from the parent shell. The separate `sharedfd` test checks that two processes
can write via an inherited open file. It checks the counts of both writers'
bytes. The shell tests above check which stream reaches each destination.

### Descriptor trace for `cat input missing 2> err`

This trace follows the source with only descriptors 0, 1 and 2 open in
the shell. Standard input and output stay on the console throughout.

| Operation in the child | Descriptor 2 | Descriptor 3 | References to the open error file |
| --- | --- | --- | --- |
| After `fork()` | Console | Free | 0 |
| `open("err", O_WRONLY \| O_CREATE \| O_TRUNC)` | Console | err | 1 |
| `close(2)` | Free | err | 1 |
| `dup(3)` returns 2 | err | err | 2 |
| `close(3)` | err | Free | 1 |
| `exec("cat", ...)` succeeds | err | Free at entry | 1 |
| Child exits | Closed | Closed | 0 |

`kfork()` in `kernel/proc.c` gives the child its own descriptor table.
`sys_dup()` in `kernel/sysfile.c` uses `fdalloc()` to choose slot 2, and
`filedup()` in `kernel/file.c` increments the open file's reference count.
Closing 3 removes one reference. The remaining reference keeps the file
open across `exec()`. In `user/cat.c`, the successful read goes to
`write(1, ...)` and the failed open produces `fprintf(2, ...)`. On exit,
`kexit()` closes the remaining descriptors. The shell waits and prints
its next prompt using its own descriptor 2.

Opening before closing costs one free descriptor out of the 16 per process
in `kernel/param.h`. With no free slot, opening fails. This design preserves
the current error destination for reporting open failures. It also releases
the temporary slot before the next redirection or program execution.

## Checkpoint 3 demo and results

With `hello` in `input` and no file named `missing`, enter each command at
the xv6 prompt. The first `cat` reads standard input, and the second tries to
open a missing file. Parentheses apply all three redirections to the group.

| Command | Expected and observed console output |
| --- | --- |
| `(cat; cat missing) < input > both 2> errors` | Silent |
| `cat both` | `hello` |
| `cat errors` | `cat: cannot open missing` |
| `echo unexpected 2>` | `missing file for redirection` |
| `echo unexpected 2> .` | `open . failed` |
| `echo ready` | `ready` |

A team member verified the combined command, both failures and recovery
manually. All six orders of these three redirects produced the same two
files in the automated QEMU checks.
The test removes both outputs between runs. Each redirect changes a different
descriptor and uses a different file, so the order does not affect this case.
The first invalid command fails during parsing. The second reaches `open()`,
which rejects the directory as an output file. Neither command prints
`unexpected`, and the next command still works.

## Checkpoint 2 demo and results

Run these commands in xv6 with no file named `missing`. Each row shows
what appeared at the console during a fresh QEMU run.

| xv6 command | Expected console output | Observed console output |
| --- | --- | --- |
| `echo hello > input` | Silent | Silent |
| `cat < input` | `hello` | `hello` |
| `cat input missing 2> err` | `hello` | `hello` |
| `cat err` | `cat: cannot open missing` | `cat: cannot open missing` |
| `(cat; cat missing) < input > both 2> err` | Silent | Silent |
| `cat both` | `hello` | `hello` |
| `cat err` | `cat: cannot open missing` | `cat: cannot open missing` |
| `echo unexpected 2> .` | `open . failed` | `open . failed` |
| `echo ready` | `ready` | `ready` |

### How the shell routes errors

In `user/sh.c`, `gettoken()` recognizes adjacent `2>` at the start of
a token. Both `2>err` and `2> err` work. In `echo 2 > number`, the space
keeps `2` as an argument. In `echo file2> word`, the digit belongs to
`file2`. The parser rejects a missing destination before running the command.

`parseredirs()` builds a redirection for descriptor 2 with the same create
and truncate flags as `>`. In the child, `runcmd()` opens the destination
while stderr is still available for diagnostics. For a typical command, the
new file gets descriptor 3. Closing descriptor 2 and calling `dup(3)` makes
2 refer to the same open file because `fdalloc()` in `kernel/sysfile.c`
chooses the lowest unused slot. The child closes 3 before executing the
program. The parent shell retains its console descriptors, so the prompt
and subsequent errors still appear on screen.

This uses one temporary descriptor. The kernel is unchanged. The shell
keeps xv6's existing nested redirection order and special handling of
the parent built-in `cd`. The feature covers file redirection for parsed
commands. It does not add `2>>` or descriptor-copy syntax such as `2>&1`.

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

A team member manually verified the first four commands before and after
the change in QEMU. The two rows involving `err` show the change in behavior.

## Attribution and team record

Both team members ran the parsing and execution exercises together.
The parsing role covers token boundaries and the original shell comparison.
The execution role covers descriptor lifetime, pipes and failure recovery.
The submission copy includes the team identifiers.

MIT xv6 is distributed under the included [license](LICENSE). The module
requirements come from the CS-333 Fall 2026 handout, section 7, module 22.
See the [xv6 book](https://github.com/mit-pdos/xv6-riscv-book) for background
on file descriptors and shell execution.

OpenAI Codex assisted with the Makefile fix, shell implementation,
automated tests, QEMU runs, analysis and documentation. The team manually
checked the behavior in QEMU against the original and modified shell output.
