// Installed only on the test disk by tests/redirection.py.
#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/param.h"
#include "user/user.h"

static void
check(int ok, char *what)
{
  if (!ok) {
    fprintf(2, "fdcheck failed: %s\n", what);
    exit(1);
  }
}

int
main(void)
{
  char buf[128];
  check(fdmask() == 7, "exact shell inheritance");
  int fd = open("fdtest", O_CREATE | O_TRUNC | O_RDWR);
  check(fd == 3, "no extra descriptors inherited from sh");
  check(dup2(fd, fd) == fd, "same descriptor");
  check(dup2(-1, fd) < 0 && dup2(fd, NOFILE) < 0, "invalid descriptor");
  check(dup2(fd, 9) == 9, "non-contiguous target");
  check(write(fd, "a", 1) == 1 && write(9, "b", 1) == 1, "shared offset");
  close(fd);
  check(fdmask() == (7 | (1U << 9)), "hole before high descriptor");
  check(write(9, "c", 1) == 1, "independent lifetime");
  close(9);
  check(fdmask() == 7, "closed high descriptor");

  // Open twice before forking: a stale open-time offset would lose data.
  int a = open("fdtest", O_WRONLY | O_APPEND);
  int b = open("fdtest", O_WRONLY | O_APPEND);
  check(a >= 0 && b >= 0, "independent append opens");
  int pid = fork();
  check(pid >= 0, "fork");
  for (int i = 0; i < 40; i++)
    check(write(pid ? a : b, pid ? "A" : "B", 1) == 1, "append");
  if (pid == 0)
    exit(0);
  int status;
  check(wait(&status) == pid && status == 0, "child completion");
  close(a);
  close(b);

  fd = open("fdtest", O_RDONLY);
  check(read(fd, buf, sizeof(buf)) == 83 && memcmp(buf, "abc", 3) == 0,
        "preserved prefix and length");
  int na = 0, nb = 0;
  for (int i = 3; i < 83; i++) {
    na += buf[i] == 'A';
    nb += buf[i] == 'B';
  }
  check(na == 40 && nb == 40, "both writers");
  close(fd);
  unlink("fdtest");
  printf("fdcheck OK\n");
  exit(0);
}
