// Shell.

#include "kernel/types.h"
#include "user/user.h"
#include "kernel/fcntl.h"
#include "kernel/stat.h"
#include <stdarg.h>

void vprintf(int, const char *, va_list);

// Parsed command representation
#define EXEC  1
#define REDIR 2
#define PIPE  3
#define LIST  4
#define BACK  5

#define MAXARGS 10

struct cmd {
  int type;
};

struct execcmd {
  int type;
  char *argv[MAXARGS];
  char *eargv[MAXARGS];
};

struct redircmd {
  int type;
  struct cmd *cmd;
  char *file;
  char *efile;
  int mode;
  int fd;
  int src; // FROM_FILE, CLOSE_FD, or a descriptor to duplicate
};

enum { FROM_FILE = -1, CLOSE_FD = -2 };

struct pipecmd {
  int type;
  struct cmd *left;
  struct cmd *right;
};

struct listcmd {
  int type;
  struct cmd *left;
  struct cmd *right;
};

struct backcmd {
  int type;
  struct cmd *cmd;
};

int fork1(void); // Fork but panics on failure.
void panic(char *);
struct cmd *parsecmd(char *);
void runcmd(struct cmd *) __attribute__((noreturn));

// A child keeps a copy of the original diagnostic stream for tracing.
// The shell tracks its own bindings, not file operations inside programs.
static int tracing;
static int tracefd = -1;
static int tracelock[2];
static char *binding[] = {"console", "console", "console"};

static void
trace(char *fmt, ...)
{
  if (tracefd < 0)
    return;
  // xv6 fprintf writes one byte at a time. Serialize pipeline traces.
  char token;
  if (read(tracelock[0], &token, 1) != 1)
    return;
  fprintf(tracefd, "[fd %d] ", getpid());
  va_list ap;
  va_start(ap, fmt);
  vprintf(tracefd, fmt, ap);
  va_end(ap);
  write(tracelock[1], &token, 1);
}

static void
starttrace(void)
{
  if (!tracing)
    return;
  tracefd = dup(2);
  if (tracefd < 0 || pipe(tracelock) < 0 || write(tracelock[1], "t", 1) != 1)
    panic("fdtrace: no spare descriptors");
}

static int
tracecmd(char *cmd)
{
  char *arg = cmd;
  while (*arg && !strchr(" \t\r\n", *arg))
    arg++;
  if (arg - cmd != 7 || memcmp(cmd, "fdtrace", 7))
    return 0;
  while (*arg == ' ' || *arg == '\t')
    arg++;
  char *end = arg + strlen(arg);
  while (end > arg && strchr(" \t\r\n", end[-1]))
    *--end = 0;
  if (strcmp(arg, "on") == 0)
    tracing = 1;
  else if (strcmp(arg, "off") == 0)
    tracing = 0;
  else if (*arg && strcmp(arg, "status") != 0) {
    fprintf(2, "usage: fdtrace [on|off|status]\n");
    return 1;
  }
  fprintf(2, "fdtrace %s\n", tracing ? "on" : "off");
  return 1;
}

// xv6 open returns -1 without errno. Only report causes we can verify.
static char *
openreason(char *path, int mode)
{
  struct stat st;
  if (mode != O_RDONLY && stat(path, &st) == 0 && st.type == T_DIR)
    return "destination is a directory";
  for (char *s = path + 1; *s; s++) {
    if (*s != '/')
      continue;
    *s = 0;
    int found = stat(path, &st);
    *s = '/';
    if (found < 0)
      return "parent path unavailable";
    if (st.type != T_DIR)
      return "parent is not a directory";
  }
  return mode == O_RDONLY ? "cannot read input" : "cannot open output";
}

static void
bindfd(int from, int to, char *name)
{
  if (dup2(from, to) < 0) {
    trace("ERROR  invalid source FD %d\n", from);
    fprintf(2, "redirect: cannot duplicate FD %d to FD %d\n", from, to);
    exit(1);
  }
  binding[to] = name;
  trace("DUP2   %d -> %d  (%s)\n", from, to, name);
}

static void
redirect(struct redircmd *r)
{
  if (r->src == CLOSE_FD) {
    close(r->fd); // Closing an already closed stream is harmless.
    binding[r->fd] = "closed";
    trace("CLOSE  %d\n", r->fd);
  } else if (r->src >= 0) {
    bindfd(r->src, r->fd, binding[r->src]);
  } else {
    int fd = open(r->file, r->mode);
    if (fd < 0) {
      char *reason = openreason(r->file, r->mode);
      trace("ERROR  %s (%s)\n", r->file, reason);
      fprintf(2, "open %s failed (%s)\n", r->file, reason);
      exit(1);
    }
    char *mode = r->mode == O_RDONLY ? "read" :
                 (r->mode & O_APPEND) ? "append" : "truncate";
    trace("OPEN   %s -> %d  (%s)\n", r->file, fd, mode);
    // An earlier >&- may have freed this exact slot.
    if (fd == r->fd) {
      binding[fd] = r->file;
    } else {
      bindfd(fd, r->fd, r->file);
      close(fd);
      trace("CLOSE  %d\n", fd);
    }
  }
}

// Pipe endpoints may reuse closed standard descriptors in a group.
// Install the required end before releasing either temporary slot.
static void
bindpipe(int p[2], int dest)
{
  bindfd(p[dest], dest, dest ? "pipe-write" : "pipe-read");
  for (int i = 0; i < 2; i++)
    if (p[i] != dest)
      close(p[i]);
}

// Execute cmd.  Never returns.
void
runcmd(struct cmd *cmd)
{
  int p[2];
  struct backcmd *bcmd;
  struct execcmd *ecmd;
  struct listcmd *lcmd;
  struct pipecmd *pcmd;
  while (cmd && cmd->type == REDIR) {
    struct redircmd *r = (struct redircmd *)cmd;
    redirect(r);
    cmd = r->cmd;
  }

  if (cmd == 0)
    exit(1);

  switch (cmd->type) {
  default:
    panic("runcmd");

  case EXEC:
    ecmd = (struct execcmd *)cmd;
    if (ecmd->argv[0] == 0)
      exit(1);
    if (tracefd >= 0) {
      trace("EXEC   %s | 0=%s  1=%s  2=%s\n", ecmd->argv[0],
            binding[0], binding[1], binding[2]);
      close(tracelock[0]);
      close(tracelock[1]);
      close(tracefd);
    }
    exec(ecmd->argv[0], ecmd->argv);
    fprintf(2, "exec %s failed\n", ecmd->argv[0]);
    break;

  case LIST:
    lcmd = (struct listcmd *)cmd;
    if (fork1() == 0)
      runcmd(lcmd->left);
    wait(0);
    runcmd(lcmd->right);
    break;

  case PIPE:
    pcmd = (struct pipecmd *)cmd;
    if (pipe(p) < 0)
      panic("pipe");
    if (fork1() == 0) {
      bindpipe(p, 1);
      runcmd(pcmd->left);
    }
    if (fork1() == 0) {
      bindpipe(p, 0);
      runcmd(pcmd->right);
    }
    close(p[0]);
    close(p[1]);
    wait(0);
    wait(0);
    break;

  case BACK:
    bcmd = (struct backcmd *)cmd;
    if (fork1() == 0)
      runcmd(bcmd->cmd);
    break;
  }
  exit(0);
}

int
getcmd(char *buf, int nbuf)
{
  write(2, "$ ", 2);
  memset(buf, 0, nbuf);
  gets(buf, nbuf);
  if (buf[0] == 0) // EOF
    return -1;
  return 0;
}

int
main(void)
{
  static char buf[100];
  int fd;

  // Ensure that three file descriptors are open.
  while ((fd = open("console", O_RDWR)) >= 0) {
    if (fd >= 3) {
      close(fd);
      break;
    }
  }

  // Read and run input commands.
  while (getcmd(buf, sizeof(buf)) >= 0) {
    char *cmd = buf;
    while (*cmd == ' ' || *cmd == '\t')
      cmd++;
    if (*cmd == '\n') // is a blank command
      continue;
    if (tracecmd(cmd))
      continue;
    if (cmd[0] == 'c' && cmd[1] == 'd' && cmd[2] == ' ') {
      // Chdir must be called by the parent, not the child.
      cmd[strlen(cmd) - 1] = 0; // chop \n
      if (chdir(cmd + 3) < 0)
        fprintf(2, "cannot cd %s\n", cmd + 3);
    } else {
      if (fork1() == 0) {
        struct cmd *parsed = parsecmd(cmd);
        starttrace();
        runcmd(parsed);
      }
      wait(0);
    }
  }
  exit(0);
}

void
panic(char *s)
{
  fprintf(2, "%s\n", s);
  exit(1);
}

int
fork1(void)
{
  int pid;

  pid = fork();
  if (pid == -1)
    panic("fork");
  return pid;
}

//PAGEBREAK!
// Constructors

struct cmd *
execcmd(void)
{
  struct execcmd *cmd;

  cmd = malloc(sizeof(*cmd));
  memset(cmd, 0, sizeof(*cmd));
  cmd->type = EXEC;
  return (struct cmd *)cmd;
}

struct cmd *
redircmd(struct cmd *subcmd, char *file, char *efile, int mode, int fd, int src)
{
  struct redircmd *cmd;

  cmd = malloc(sizeof(*cmd));
  memset(cmd, 0, sizeof(*cmd));
  cmd->type = REDIR;
  cmd->cmd = subcmd;
  cmd->file = file;
  cmd->efile = efile;
  cmd->mode = mode;
  cmd->fd = fd;
  cmd->src = src;
  return (struct cmd *)cmd;
}

struct cmd *
pipecmd(struct cmd *left, struct cmd *right)
{
  struct pipecmd *cmd;

  cmd = malloc(sizeof(*cmd));
  memset(cmd, 0, sizeof(*cmd));
  cmd->type = PIPE;
  cmd->left = left;
  cmd->right = right;
  return (struct cmd *)cmd;
}

struct cmd *
listcmd(struct cmd *left, struct cmd *right)
{
  struct listcmd *cmd;

  cmd = malloc(sizeof(*cmd));
  memset(cmd, 0, sizeof(*cmd));
  cmd->type = LIST;
  cmd->left = left;
  cmd->right = right;
  return (struct cmd *)cmd;
}

struct cmd *
backcmd(struct cmd *subcmd)
{
  struct backcmd *cmd;

  cmd = malloc(sizeof(*cmd));
  memset(cmd, 0, sizeof(*cmd));
  cmd->type = BACK;
  cmd->cmd = subcmd;
  return (struct cmd *)cmd;
}
//PAGEBREAK!
// Parsing

char whitespace[] = " \t\r\n\v";
char symbols[] = "<|>&;()";

// Match the longest operator first, and only at a word boundary.
enum { COPY_FD = -1, BOTH = 3 };
#define WRITE_FILE (O_WRONLY | O_CREATE | O_TRUNC)
#define APPEND_FILE (O_WRONLY | O_CREATE | O_APPEND)

static struct redirop {
  char *text;
  int fd;
  int mode;
} operators[] = {
  {"2>&", 2, COPY_FD},     {"1>&", 1, COPY_FD},    {">&", 1, COPY_FD},
  {"&>>", BOTH, APPEND_FILE}, {"&>", BOTH, WRITE_FILE},
  {"2>>", 2, APPEND_FILE}, {"2>", 2, WRITE_FILE},
  {"1>>", 1, APPEND_FILE}, {"1>", 1, WRITE_FILE},
  {">>", 1, APPEND_FILE},  {">", 1, WRITE_FILE},    {"<", 0, O_RDONLY},
  {0, 0, 0},
};

static struct redirop *
matchredir(char *s, char *es)
{
  for (struct redirop *op = operators; op->text; op++) {
    int len = strlen(op->text);
    if (es - s >= len && memcmp(s, op->text, len) == 0)
      return op;
  }
  return 0;
}

int
gettoken(char **ps, char *es, char **q, char **eq)
{
  char *s;
  int ret;

  s = *ps;
  while (s < es && strchr(whitespace, *s))
    s++;
  if (q)
    *q = s;
  ret = *s;
  struct redirop *op = matchredir(s, es);
  if (op) {
    s += strlen(op->text);
    ret = 'r';
  } else if (s < es && strchr(symbols, *s)) {
    s++;
  } else if (s < es) {
    ret = 'a';
    while (s < es && !strchr(whitespace, *s) && !strchr(symbols, *s))
      s++;
  }
  if (eq)
    *eq = s;

  while (s < es && strchr(whitespace, *s))
    s++;
  *ps = s;
  return ret;
}

int
peek(char **ps, char *es, char *toks)
{
  char *s;

  s = *ps;
  while (s < es && strchr(whitespace, *s))
    s++;
  *ps = s;
  return *s && strchr(toks, *s);
}

struct cmd *parseline(char **, char *);
struct cmd *parsepipe(char **, char *);
struct cmd *parseexec(char **, char *);
struct cmd *nulterminate(struct cmd *);

struct cmd *
parsecmd(char *s)
{
  char *es;
  struct cmd *cmd;

  es = s + strlen(s);
  cmd = parseline(&s, es);
  peek(&s, es, "");
  if (s != es) {
    fprintf(2, "leftovers: %s\n", s);
    panic("syntax");
  }
  nulterminate(cmd);
  return cmd;
}

struct cmd *
parseline(char **ps, char *es)
{
  struct cmd *cmd;

  cmd = parsepipe(ps, es);
  while (peek(ps, es, "&")) {
    gettoken(ps, es, 0, 0);
    cmd = backcmd(cmd);
  }
  if (peek(ps, es, ";")) {
    gettoken(ps, es, 0, 0);
    cmd = listcmd(cmd, parseline(ps, es));
  }
  return cmd;
}

struct cmd *
parsepipe(char **ps, char *es)
{
  struct cmd *cmd;

  cmd = parseexec(ps, es);
  if (peek(ps, es, "|")) {
    gettoken(ps, es, 0, 0);
    cmd = pipecmd(cmd, parsepipe(ps, es));
  }
  return cmd;
}

// Each new redirection wraps the previous one. Reverse only this level
// so execution visits operators left-to-right, before entering any group.
static struct cmd *
ordered(struct cmd *head, struct cmd *base)
{
  struct cmd *out = base;
  while (head != base) {
    struct redircmd *r = (struct redircmd *)head;
    head = r->cmd;
    r->cmd = out;
    out = (struct cmd *)r;
  }
  return out;
}

struct cmd *
parseredirs(struct cmd *cmd, char **ps, char *es)
{
  char *q, *eq;
  struct redirop *op;
  peek(ps, es, "");
  while ((op = matchredir(*ps, es)) != 0) {
    *ps += strlen(op->text);
    if (op->mode == COPY_FD) {
      // Read a single operand here. In 2>&1>out, 1 belongs to 2>&.
      peek(ps, es, "");
      char *arg = *ps;
      if (arg == es || !strchr("012-", *arg) ||
          (arg + 1 < es && !strchr(whitespace, arg[1]) &&
           !strchr(symbols, arg[1])))
        panic("redirect: expected FD 0, 1, 2 or - after >&");
      int src = *arg == '-' ? CLOSE_FD : *arg - '0';
      cmd = redircmd(cmd, 0, 0, 0, op->fd, src);
      (*ps)++;
      peek(ps, es, "");
    } else {
      if (gettoken(ps, es, &q, &eq) != 'a')
        panic("missing file for redirection");
      if (op->fd == BOTH) {
        // &> opens once and shares one file offset, just like >file 2>&1.
        cmd = redircmd(cmd, q, eq, op->mode, 1, FROM_FILE);
        cmd = redircmd(cmd, 0, 0, 0, 2, 1);
      } else {
        cmd = redircmd(cmd, q, eq, op->mode, op->fd, FROM_FILE);
      }
    }
  }
  return cmd;
}

struct cmd *
parseblock(char **ps, char *es)
{
  struct cmd *cmd;

  if (!peek(ps, es, "("))
    panic("parseblock");
  gettoken(ps, es, 0, 0);
  cmd = parseline(ps, es);
  if (!peek(ps, es, ")"))
    panic("syntax - missing )");
  gettoken(ps, es, 0, 0);
  return ordered(parseredirs(cmd, ps, es), cmd);
}

struct cmd *
parseexec(char **ps, char *es)
{
  char *q, *eq;
  int tok, argc;
  struct execcmd *cmd;
  struct cmd *ret;

  if (peek(ps, es, "("))
    return parseblock(ps, es);

  ret = execcmd();
  cmd = (struct execcmd *)ret;

  argc = 0;
  ret = parseredirs(ret, ps, es);
  while (!peek(ps, es, "|)&;")) {
    if ((tok = gettoken(ps, es, &q, &eq)) == 0)
      break;
    if (tok != 'a')
      panic("syntax");
    cmd->argv[argc] = q;
    cmd->eargv[argc] = eq;
    argc++;
    if (argc >= MAXARGS)
      panic("too many args");
    ret = parseredirs(ret, ps, es);
  }
  cmd->argv[argc] = 0;
  cmd->eargv[argc] = 0;
  return ordered(ret, (struct cmd *)cmd);
}

// NUL-terminate all the counted strings.
struct cmd *
nulterminate(struct cmd *cmd)
{
  int i;
  struct backcmd *bcmd;
  struct execcmd *ecmd;
  struct listcmd *lcmd;
  struct pipecmd *pcmd;
  struct redircmd *rcmd;

  if (cmd == 0)
    return 0;

  switch (cmd->type) {
  case EXEC:
    ecmd = (struct execcmd *)cmd;
    for (i = 0; ecmd->argv[i]; i++)
      *ecmd->eargv[i] = 0;
    break;

  case REDIR:
    rcmd = (struct redircmd *)cmd;
    nulterminate(rcmd->cmd);
    if (rcmd->efile)
      *rcmd->efile = 0;
    break;

  case PIPE:
    pcmd = (struct pipecmd *)cmd;
    nulterminate(pcmd->left);
    nulterminate(pcmd->right);
    break;

  case LIST:
    lcmd = (struct listcmd *)cmd;
    nulterminate(lcmd->left);
    nulterminate(lcmd->right);
    break;

  case BACK:
    bcmd = (struct backcmd *)cmd;
    nulterminate(bcmd->cmd);
    break;
  }
  return cmd;
}
