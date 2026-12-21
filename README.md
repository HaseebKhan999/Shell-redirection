# Shell redirection in xv6

CS-333 Operating Systems · Fall 2026 · CS14A · Gp-A2 · Module 22

The shell supports standard error redirection, ordered descriptor copies,
closing, append writes, dry runs, tracing and descriptor audits. The [original Module 22 version](https://github.com/HaseebKhan999/Shell-redirection/tree/core-module-22)
is preserved separately. Use that version to reproduce the initial 53 checks
and the original shell-only implementation.

## Try the extensions

Boot with `make qemu` and enter one command at a time at the xv6 prompt.
Start with no file named `missing`. Use a fresh guest disk for these examples.
The interactive shell opens with a short banner and a cyan `xv6` prompt.
An amber `[trace]` marker appears when tracing is active.

```sh
echo hello > input
fdtrace on
cat input missing >log 2>&1
cat input missing 2>&1 >out
fdtrace off
cat log
cat out
```

The first command involving `missing` sends both lines to `log`. The next
copies the original stdout to stderr **before** changing stdout. Its error
appears on the console and `out` contains only `hello`.

| Syntax | Behavior |
| --- | --- |
| `cmd 2>err` | Create or truncate the error file. |
| `cmd 2>>err` | Create the file if needed and append errors. `>>` appends stdout. |
| `cmd >log 2>&1` | Copy the current binding of stdout to stderr. |
| `cmd 2>err 1>&2` | Copy the current binding of stderr to stdout. |
| `cmd &>log` or `cmd &>>log` | Open the file once for both streams. The second form appends. |
| `cmd 2>&-` or `cmd 1>&-` | Close the indicated stream in the child. Another open can reuse that number. |
| `fdtrace on`, `fdtrace off`, `fdtrace status` | Toggle or inspect shell tracing. It starts off. |
| `ui off`, `ui on`, `ui status` | Select plain or coloured output independently of tracing. |

The shell applies redirections left to right at each nesting level. An explicit
output target can be 1 or 2. A copy source can be 0, 1 or 2. A lone digit
separated from the operator stays an argument. For example, `echo 2 >number`
writes the digit, while `echo hello 2>number` prints hello and empties number.

### Preview, audit and demonstrate

To compare two redirection orders safely, enter these lines in xv6.

```sh
fdplan cat input missing >log 2>&1
fdplan cat input missing 2>&1 >log
```

Read the stderr row in each table. The first plan sends it to `log`.
The second keeps the original console output. Put `fdplan` first on the
line. It parses the entire remaining line, including lists, pipes, groups
and background commands. It never executes the planned commands or opens
their targets. Paths are hypothetical. A missing input can still appear
in the plan. The shell rejects lines over 98 characters before the newline
so the end of a long preview cannot run as a separate command.

```sh
fdaudit on
cat input missing 2>err | cat >out
fdaudit off
fddemo
```

The pipeline prints two audit lines in either order. With the usual three
console streams, each child releases two temporary pipe descriptors and
one temporary file descriptor. A healthy audit shows `temp opened=3 closed=3`,
`unexpected=none`, `missing=none` and `PASS`. Use `fdaudit status` to check
the setting. Auditing starts off and works with or without tracing.

The read-only `fdmask()` syscall returns one bit per open slot in the calling
process. The shell compares those bits with the inherited slots, intentional
stream changes and three diagnostic descriptors. It counts temporary
redirection and pipe slots separately from the diagnostic channel. After
printing the result, it releases that channel and checks the remaining
slots again. A mismatch blocks that program's exec. The audit covers slot
occupancy before exec. It cannot identify which inode a slot points to or
detect leaks inside a running program.

`fddemo` works without setup. It creates a new directory in the guest,
runs ten examples through the real shell, compares exit statuses, captured
stdout, stderr and file bytes, then removes its files. Expected errors
count as passes only when the status and output match. Look for
`fddemo: 10/10 passed`. An existing demo directory is never reused.
Programs can use `exec("/sh", args)` with arguments `{"sh", "-c", command, 0}`
to run one command string without a prompt. This entry point uses the
regular parser and executor. Interactive settings stay in the parent shell.

### Reading the terminal

Every trace event shows the process ID. OPEN is cyan, DUP2 is purple,
CLOSE is amber, EXEC is green and ERROR is red. The labels are also
readable without colour. Just before an attempted exec, a table compares
the shell's initial bindings with the final destinations for descriptors
0, 1 and 2. Each side of a pipeline gets its own table. The shell tracks
its own operations up to exec. It cannot observe later opens by the program.

Use `ui off` for the original `$ ` prompt and compact traces. For example,
`[fd 4]` identifies process 4. The EXEC line lists all three bindings.
Scripts and shells with redirected diagnostics automatically use plain mode.
The banner and colour codes stay on the console. Tracing saves the original
diagnostic stream and uses a two-ended pipe to serialize trace messages
between related children. These three extra descriptors are closed before
exec. Concurrent application output can still interleave with the trace.
The parent handles `cd`, `ui`, `fdaudit` and `fdtrace` as standalone built-ins.

The kernel implements `dup2` for exact slot replacement, including when
another slot was closed earlier. It checks the source before releasing
the target. For `O_APPEND`, filewrite chooses EOF under the inode lock for
each filesystem transaction. Independent writers preserve existing bytes.
Very large writes and multi-write records can interleave between chunks.

xv6 does not return errno. On an open failure the shell checks the path
and distinguishes a directory target, an unavailable parent and a parent
that is a regular file. Other failures use an input or output diagnostic.

## Build and run

The starting point is [MIT xv6-riscv](https://github.com/mit-pdos/xv6-riscv/tree/f780d7850765d74cbdcd1fff4b822d8829f7c9bd)
at `f780d7850765d74cbdcd1fff4b822d8829f7c9bd` from the local checkout.
The upstream license and README are retained. The upstream GitHub Actions workflow is
omitted. The Makefile quotes the compiler path mapping so directories with
spaces work. Use the matching kernel and user programs from the same revision.

Tested on Ubuntu 26.04.1 LTS (x86-64) with GNU Make 4.4.1,
riscv64-linux-gnu-gcc 15.2.0 and QEMU 10.2.1. The build also uses host GCC,
RISC-V binutils, Perl and bc. The automated check uses Python 3 and pexpect
(tested with 3.14.4 and 4.9.0).

From the repository root on Linux, run the following commands.

```sh
python3 tests/redirection.py
make qemu
```

The script checks the banner, prompt, event colours, descriptor maps,
pipeline output, scripted input and trace isolation. It then switches to
plain mode for all 115 redirection checks on the same temporary guest disk.
It installs `tests/fdcheck.c` only on that disk. The probe checks exact
descriptor replacement, shared offsets, cleanup and two concurrent append
writers. It also checks the kernel mask with a gap before FD 9. The script
checks dry runs, audit counts, demo output and cleanup, then boots a second
test build with a deliberately leaked descriptor and a missing stdout.
Only the disposable build contains these faults and the test probe.
Run `CPUS=1 python3 tests/redirection.py` to repeat on a single virtual CPU.
The [original seven checks](https://github.com/HaseebKhan999/Shell-redirection/tree/aad791d8d491856879086951a301b3c7539a2c75)
are available at the baseline commit as `tests/baseline.py`.

In QEMU, enter the commands below one at a time at the xv6 `$` prompt.
Use **Ctrl+A**, release, then **X** to exit. To reset the guest disk,
`make clean` removes the build products and `fs.img`, including guest files.

## Regression checks

On a fresh build in an independent directory, `make qemu` followed by
`usertests` at the xv6 prompt ran all 74 enabled cases in `user/usertests.c`
(68 quick and 6 slow). All 74 reported `OK`, the program printed
`ALL TESTS PASSED`, and a subsequent `echo ready` printed `ready`.
Use a disposable guest disk for this full run. The final two cases
deliberately exhaust blocks and inodes. Both reported `OK` after their
expected allocation errors. These system tests complement the dedicated
checks in `tests/redirection.py`.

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
| `dup2(3, 2)` returns 2 | err | err | 2 |
| `close(3)` | err | Free | 1 |
| `exec("cat", ...)` succeeds | err | Free at entry | 1 |
| Child exits | Closed | Closed | 0 |

`kfork()` in `kernel/proc.c` gives the child its own descriptor table.
`sys_dup2()` in `kernel/sysfile.c` replaces slot 2 explicitly, and
`filedup()` in `kernel/file.c` increments the open file's reference count.
Closing 3 removes one reference. The remaining reference keeps the file
open across `exec()`. In `user/cat.c`, the successful read goes to
`write(1, ...)` and the failed open produces `fprintf(2, ...)`. On exit,
`kexit()` closes the remaining descriptors. The shell waits and prints
its next prompt using its own descriptor 2.

Opening the file before replacing the target costs one free descriptor out of the 16 per process
in `kernel/param.h`. With no free slot, opening fails. This design preserves
the current error destination for reporting open failures. It also releases
the temporary slot before the next redirection or program execution.

## Combined redirection

With `hello` in `input` and no file named `missing`, enter each command at
the xv6 prompt. The first `cat` reads standard input, and the second tries to
open a missing file. Parentheses apply all three redirections to the group.

| Command | Expected and observed console output |
| --- | --- |
| `(cat; cat missing) < input > both 2> errors` | Silent |
| `cat both` | `hello` |
| `cat errors` | `cat: cannot open missing` |
| `echo unexpected 2>` | `missing file for redirection` |
| `echo unexpected 2> .` | `open . failed (destination is a directory)` |
| `echo ready` | `ready` |

A team member verified the combined command, both failures and recovery
manually. All six orders of these three redirects produced the same two
files in the automated QEMU checks.
The test removes both outputs between runs. Each redirect changes a different
descriptor and uses a different file, so the order does not affect this case.
The first invalid command fails during parsing. The second reaches `open()`,
which rejects the directory as an output file. Neither command prints
`unexpected`, and the next command still works.

## Separate streams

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
| `echo unexpected 2> .` | `open . failed (destination is a directory)` | `open . failed (destination is a directory)` |
| `echo ready` | `ready` | `ready` |

### How the shell routes errors

In `user/sh.c`, `matchredir()` recognizes operators at token boundaries.
`parseredirs()` constructs redirections and `ordered()` restores source order.
`redirect()` opens a file before replacing the target so an open failure
can use the current diagnostic stream. `bindfd()` calls `dup2()`. When open
already returned the intended slot, the shell keeps it open.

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

Both team members ran the original parsing and execution exercises together.
The parsing role covers token boundaries and the original shell comparison.
The execution role covers descriptor lifetime, pipes and failure recovery.
The extensions were tested separately through automated QEMU runs.

MIT xv6 is distributed under the included [license](LICENSE). The module
requirements come from the CS-333 Fall 2026 handout, section 7, module 22.
See the [xv6 book](https://github.com/mit-pdos/xv6-riscv-book) for background
on file descriptors and shell execution.

OpenAI Codex assisted with the Makefile fix, kernel and shell changes,
automated tests, QEMU runs, analysis and documentation. The team manually
checked the behavior in QEMU against the original and modified shell output.
