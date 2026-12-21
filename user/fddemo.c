// Run real shell commands in a new guest directory. Capture stdout and
// stderr separately so a message on the wrong stream fails the example.
#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#define ERROR "cat: cannot open missing\n"
#define BOTH "hello\n" ERROR

static struct example {
  char *command;
  int status;
  char *out, *err, *file;
} examples[] = {
  {"/echo hello >log", 0, "", "", "hello\n"},
  {"/cat <input", 0, "hello\n", "", 0},
  {"/cat input missing 2>log", 1, "hello\n", "", ERROR},
  {"/cat input missing &>log", 1, "", "", BOTH},
  {"/echo first >log; /echo next >>log", 0, "", "", "first\nnext\n"},
  {"/cat input missing >log 2>&1", 1, "", "", BOTH},
  {"/cat input missing 2>&1 >log", 1, ERROR, "", "hello\n"},
  {"/cat input missing 2>&-", 1, "hello\n", "", 0},
  {"/cat input missing 2>log | /cat", 0, "hello\n", "", ERROR},
  {"/echo unexpected 2>.", 1, "", "open . failed (destination is a directory)\n", 0},
};

static int
create(char *name)
{
  return open(name, O_CREATE | O_TRUNC | O_WRONLY);
}

// An open can reuse a closed standard slot. Install each stream before
// opening the next one, and only release a genuinely temporary slot.
static void
capture(char *name, int dest)
{
  int fd = create(name);
  if (fd < 0 || dup2(fd, dest) < 0)
    exit(2);
  if (fd != dest)
    close(fd);
}

static int
run(char *command)
{
  int pid = fork();
  if (pid < 0)
    return -1;
  if (pid == 0) {
    capture("out", 1);
    capture("err", 2);
    char *args[] = {"sh", "-c", command, 0};
    exec("/sh", args);
    exit(2);
  }
  int status;
  return wait(&status) == pid ? status : -1;
}

static void
quote(char *s, int n)
{
  printf("\"");
  for (int i = 0; i < n; i++) {
    if (s[i] == '\n')
      printf("\\n");
    else
      printf("%c", s[i]);
  }
  printf("\"");
}

static int
compare(char *path, char *expected)
{
  int fd = open(path, O_RDONLY);
  if (!expected && fd < 0)
    return 1;
  char data[96];
  int n = fd < 0 ? -1 : read(fd, data, sizeof(data));
  if (fd >= 0)
    close(fd);
  int ok = expected && n >= 0 && n == strlen(expected) &&
           memcmp(data, expected, n) == 0;
  if (!ok || n > 0) {
    printf("    %s  expected ", path);
    if (expected)
      quote(expected, strlen(expected));
    else
      printf("(absent)");
    printf("  actual ");
    if (n < 0)
      printf("(unavailable)");
    else
      quote(data, n);
    printf("\n");
  }
  return ok;
}

int
main(void)
{
  // Never enter or clean an existing directory, even on a PID collision.
  char dir[14] = "fdd";
  int pos = 3;
  for (int pid = getpid(); pid; pid /= 10)
    dir[pos++] = '0' + pid % 10;
  dir[pos] = 0;
  if (mkdir(dir) < 0) {
    fprintf(2, "fddemo: cannot create fresh directory %s\n", dir);
    exit(1);
  }
  if (chdir(dir) < 0) {
    unlink(dir);
    fprintf(2, "fddemo: cannot enter %s\n", dir);
    exit(1);
  }
  int passed = 0, total = sizeof(examples) / sizeof(examples[0]);
  int input = create("input");
  int ready = input >= 0 && write(input, "hello\n", 6) == 6;
  if (input >= 0)
    close(input);
  if (!ready)
    fprintf(2, "fddemo: cannot prepare input\n");
  for (int i = 0; ready && i < total; i++) {
    struct example *e = &examples[i];
    printf("\n[%d/%d] %s\n", i + 1, total, e->command);
    int status = run(e->command);
    int ok = status == e->status;
    ok &= compare("out", e->out);
    ok &= compare("err", e->err);
    ok &= compare("log", e->file);
    printf("    %s  exit expected %d  actual %d\n",
           ok ? "PASS" : "FAIL", e->status, status);
    passed += ok;
    unlink("out");
    unlink("err");
    unlink("log");
  }
  unlink("input");
  if (chdir("..") < 0 || unlink(dir) < 0) {
    fprintf(2, "fddemo: cleanup failed for %s\n", dir);
    exit(1);
  }
  printf("\nfddemo: %d/%d passed\n", passed, total);
  exit(passed != total);
}
