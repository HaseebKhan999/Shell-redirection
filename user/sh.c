// Shell.

#include "kernel/types.h"
#include "user/user.h"
#include "kernel/fcntl.h"
#include "kernel/stat.h"
#include "kernel/param.h"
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

// Keep decoration on the interactive diagnostic channel. No escape
// sequences go to commands, redirected output files or scripted shells.
#define RESET   "\033[0m"
#define CYAN    "\033[1;36m"
#define GREEN   "\033[1;32m"
#define AMBER   "\033[1;33m"
#define PURPLE  "\033[1;35m"
#define RED     "\033[1;31m"
#define BOLD    "\033[1m"
#define BADGE   "\033[30;46m"

static int interactive, ui, tracing, auditing;
static uint inherited;
static int tempopened, tempclosed;
static int tracefd = -1;
static int tracelock[2];

struct binding {
  char *name;
  enum { STREAM, FILE_TARGET, SHUT } kind;
};
static struct binding binding[3];
static char *initial[3];

static void
putstr(int fd, const char *s)
{
  write(fd, s, strlen(s));
}

static void
initui(int single)
{
  struct stat st;
  int console[3];

  for (int i = 0; i < 3; i++) {
    int open = fstat(i, &st) == 0;
    console[i] = open && st.type == T_DEVICE;
    initial[i] = !open ? "closed" : console[i] ? "console" : "inherited";
    binding[i] = (struct binding){initial[i], open ? STREAM : SHUT};
  }
  ui = interactive = !single && console[0] && console[2];
  if (ui)
    putstr(2, "\n" BADGE " xv6 " RESET BOLD "  Shell redirection" RESET
              "    CS-333 / Gp-A2 / M22\n"
              CYAN "      fdtrace on" RESET "  show descriptor maps    "
              CYAN "ui off" RESET "  plain mode\n"
              CYAN "      fdplan" RESET "  preview    " CYAN "fdaudit on" RESET
              "  check FDs    " CYAN "fddemo" RESET "  run examples\n\n");
}

enum event { OPENED, DUPLICATED, CLOSED, FAILED, EXECUTING };
static const char *eventname[] = {"OPEN ", "DUP2 ", "CLOSE", "ERROR", "EXEC "};
static const char *eventcolor[] = {CYAN, PURPLE, AMBER, RED, GREEN};

// The initial state is inherited from sh. The final state includes pipe
// setup and every redirection, in the order applied by this child.
static void
showmap(int out, struct binding map[3])
{
  static const char *label[] = {"stdin ", "stdout", "stderr"};
  static const char *color[] = {CYAN, GREEN, AMBER};

  fprintf(out, "%s    FD   STREAM    BEFORE       AFTER\n%s",
          ui ? BOLD : "", ui ? RESET : "");
  for (int i = 0; i < 3; i++) {
    fprintf(out, "     %d   %s%s%s    %s%s%s%s\n", i,
            ui ? color[i] : "", label[i], ui ? RESET : "", initial[i],
            strlen(initial[i]) == 7 ? "      " : "    ",
            map[i].kind == FILE_TARGET ? "file  " : "", map[i].name);
  }
  putstr(out, "\n");
}

static char *
accessmode(int mode)
{
  return mode == O_RDONLY ? "read" : (mode & O_APPEND) ? "append" : "truncate";
}

// Walk the parsed tree in a child without invoking any of its operations.
// Only the left branch needs a snapshot. The right branch can reuse map.
static void
plan(struct cmd *cmd, struct binding map[3])
{
  struct binding left[3];
  for (;;) {
    switch (cmd->type) {
    case REDIR: {
      struct redircmd *r = (struct redircmd *)cmd;
      if (r->src == FROM_FILE) {
        fprintf(2, "  %s %s -> FD %d\n", accessmode(r->mode), r->file, r->fd);
        map[r->fd] = (struct binding){r->file, FILE_TARGET};
      } else if (r->src == CLOSE_FD) {
        fprintf(2, "  close FD %d\n", r->fd);
        map[r->fd] = (struct binding){"closed", SHUT};
      } else {
        if (map[r->src].kind == SHUT) {
          fprintf(2, "fdplan: cannot copy closed FD %d\n", r->src);
          return;
        }
        fprintf(2, "  copy FD %d -> FD %d\n", r->src, r->fd);
        map[r->fd] = map[r->src];
      }
      cmd = r->cmd;
      break;
    }
    case PIPE: {
      struct pipecmd *p = (struct pipecmd *)cmd;
      memmove(left, map, sizeof(left));
      left[1] = (struct binding){"pipe-write", STREAM};
      plan(p->left, left);
      map[0] = (struct binding){"pipe-read", STREAM};
      cmd = p->right;
      break;
    }
    case LIST: {
      struct listcmd *l = (struct listcmd *)cmd;
      memmove(left, map, sizeof(left));
      plan(l->left, left);
      cmd = l->right;
      break;
    }
    case BACK:
      putstr(2, "  background\n");
      cmd = ((struct backcmd *)cmd)->cmd;
      break;
    case EXEC: {
      char *name = ((struct execcmd *)cmd)->argv[0];
      fprintf(2, "  PLAN  %s\n", name ? name : "(no command)");
      showmap(2, map);
      return;
    }
    default:
      panic("fdplan: unknown command");
    }
  }
}

static void
trace(enum event event, const char *fmt, ...)
{
  if (!tracing || tracefd < 0)
    return;
  // Hold one token across the event and its complete descriptor table.
  char token;
  if (read(tracelock[0], &token, 1) != 1)
    return;
  if (ui)
    fprintf(tracefd, "  pid %d  %s%s" RESET "  ", getpid(),
            eventcolor[event], eventname[event]);
  else
    fprintf(tracefd, "[fd %d] %s  ", getpid(), eventname[event]);
  va_list ap;
  va_start(ap, fmt);
  vprintf(tracefd, fmt, ap);
  va_end(ap);
  if (ui && event == EXECUTING)
    showmap(tracefd, binding);
  write(tracelock[1], &token, 1);
}

static void
startdiagnostics(void)
{
  if (!tracing && !auditing)
    return;
  if (auditing)
    inherited = fdmask();
  tracefd = dup(2);
  if (tracefd < 0 || pipe(tracelock) < 0 || write(tracelock[1], "t", 1) != 1)
    panic("shell diagnostics: no spare descriptors");
}

// Account for scratch slots along this child's path through the tree.
// The three diagnostics descriptors have a separate, fixed lifetime.
static void
closetemp(int fd)
{
  if (close(fd) == 0)
    tempclosed++;
}

static void
slots(uint mask)
{
  if (!mask)
    putstr(tracefd, "none");
  for (int i = 0; i < NOFILE; i++) {
    if (mask & (1U << i)) {
      fprintf(tracefd, "%d", i);
      mask &= ~(1U << i);
      if (mask)
        putstr(tracefd, ",");
    }
  }
}

static void
finishdiagnostics(char *name)
{
  uint expected = inherited;
  int ok = 1;
  if (auditing) {
    for (int i = 0; i < 3; i++) {
      if (binding[i].kind == SHUT)
        expected &= ~(1U << i);
      else
        expected |= 1U << i;
    }
    uint tools = (1U << tracefd) | (1U << tracelock[0]) | (1U << tracelock[1]);
    uint actual = fdmask();
    uint extra = actual & ~(expected | tools);
    uint missing = (expected | tools) & ~actual;
    ok = !extra && !missing && tempopened == tempclosed;
    char token;
    if (read(tracelock[0], &token, 1) != 1)
      panic("fdaudit: lock failed");
    fprintf(tracefd, "[audit %d] %s  temp opened=%d closed=%d  unexpected=",
            getpid(), name, tempopened, tempclosed);
    slots(extra);
    putstr(tracefd, "  missing=");
    slots(missing);
    fprintf(tracefd, "  %s%s%s\n", ui ? (ok ? GREEN : RED) : "",
            ok ? "PASS" : "FAIL", ui ? RESET : "");
    write(tracelock[1], &token, 1);
  }
  close(tracelock[0]);
  close(tracelock[1]);
  close(tracefd);
  // Check again after releasing the original diagnostic channel and lock.
  if (auditing && (!ok || fdmask() != expected))
    exit(1);
}

static int
setting(char *cmd)
{
  char *arg = cmd;
  while (*arg && !strchr(" \t\r\n", *arg))
    arg++;
  int *value;
  char *name;
  if (arg - cmd == 7 && memcmp(cmd, "fdtrace", 7) == 0) {
    value = &tracing;
    name = "fdtrace";
  } else if (arg - cmd == 7 && memcmp(cmd, "fdaudit", 7) == 0) {
    value = &auditing;
    name = "fdaudit";
  } else if (arg - cmd == 2 && memcmp(cmd, "ui", 2) == 0) {
    value = &ui;
    name = "ui";
  } else {
    return 0;
  }
  while (*arg == ' ' || *arg == '\t')
    arg++;
  char *end = arg + strlen(arg);
  while (end > arg && strchr(" \t\r\n", end[-1]))
    *--end = 0;
  if (strcmp(arg, "on") == 0) {
    if (value == &ui && !interactive) {
      fprintf(2, "ui: interactive console required\n");
      return 1;
    }
    *value = 1;
  } else if (strcmp(arg, "off") == 0) {
    *value = 0;
  } else if (*arg && strcmp(arg, "status") != 0) {
    fprintf(2, "usage: %s [on|off|status]\n", name);
    return 1;
  }
  fprintf(2, "%s %s\n", name, *value ? "on" : "off");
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
bindfd(int from, int to, struct binding target)
{
  if (dup2(from, to) < 0) {
    trace(FAILED, "invalid source FD %d\n", from);
    fprintf(2, "redirect: cannot duplicate FD %d to FD %d\n", from, to);
    exit(1);
  }
  binding[to] = target;
  trace(DUPLICATED, "%d -> %d  (%s)\n", from, to, target.name);
}

static void
redirect(struct redircmd *r)
{
  if (r->src == CLOSE_FD) {
    close(r->fd); // Closing an already closed stream is harmless.
    binding[r->fd] = (struct binding){"closed", SHUT};
    trace(CLOSED, "%d\n", r->fd);
  } else if (r->src >= 0) {
    bindfd(r->src, r->fd, binding[r->src]);
  } else {
    int fd = open(r->file, r->mode);
    if (fd < 0) {
      char *reason = openreason(r->file, r->mode);
      trace(FAILED, "%s (%s)\n", r->file, reason);
      fprintf(2, "open %s failed (%s)\n", r->file, reason);
      exit(1);
    }
    char *mode = accessmode(r->mode);
    trace(OPENED, "%s -> %d  (%s)\n", r->file, fd, mode);
    // An earlier >&- may have freed this exact slot.
    struct binding target = {r->file, FILE_TARGET};
    if (fd == r->fd) {
      binding[fd] = target;
    } else {
      tempopened++;
      bindfd(fd, r->fd, target);
      closetemp(fd);
      trace(CLOSED, "%d\n", fd);
    }
  }
}

// Pipe endpoints may reuse closed standard descriptors in a group.
// Install the required end before releasing either temporary slot.
static void
bindpipe(int p[2], int dest)
{
  struct binding target = {dest ? "pipe-write" : "pipe-read", 0};
  // If the required endpoint is already installed, only its peer is
  // temporary. dup2 itself closes a peer occupying the destination.
  tempopened += p[dest] == dest ? 1 : 2;
  bindfd(p[dest], dest, target);
  if (p[1 - dest] == dest)
    tempclosed++;
  for (int i = 0; i < 2; i++)
    if (p[i] != dest)
      closetemp(p[i]);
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
    if (tracing) {
      if (ui)
        trace(EXECUTING, BOLD "%s" RESET "\n", ecmd->argv[0]);
      else
        trace(EXECUTING, "%s | 0=%s  1=%s  2=%s\n", ecmd->argv[0],
              binding[0].name, binding[1].name, binding[2].name);
    }
    if (tracefd >= 0)
      finishdiagnostics(ecmd->argv[0]);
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
  if (ui)
    putstr(2, tracing ? CYAN "xv6" RESET AMBER " [trace]" RESET " "
                      : CYAN "xv6" RESET " ");
  write(2, "$ ", 2);
  memset(buf, 0, nbuf);
  gets(buf, nbuf);
  // Never let a long dry run spill over into a second, executable line.
  if (buf[nbuf - 2] && !strchr("\r\n", buf[nbuf - 2])) {
    char ch;
    while (read(0, &ch, 1) == 1 && ch != '\n' && ch != '\r')
      ;
    putstr(2, "sh: input line too long\n");
    buf[0] = '\n';
    buf[1] = 0;
  }
  if (buf[0] == 0) // EOF
    return -1;
  return 0;
}

static void
runline(char *cmd)
{
  while (*cmd == ' ' || *cmd == '\t')
    cmd++;
  if (strlen(cmd) >= 6 && memcmp(cmd, "fdplan", 6) == 0 &&
      (cmd[6] == 0 || strchr(" \t\r\n<>|&;()", cmd[6]))) {
    cmd += 6;
    while (*cmd && strchr(" \t\r\n", *cmd))
      cmd++;
    if (!*cmd)
      panic("usage: fdplan command");
    struct cmd *tree = parsecmd(cmd);
    putstr(2, "Dry run only. No commands run or paths checked.\n");
    plan(tree, binding);
    exit(0);
  }
  struct cmd *parsed = parsecmd(cmd);
  startdiagnostics();
  runcmd(parsed);
}

int
main(int argc, char **argv)
{
  static char buf[100];
  int fd;

  // A single command from a program such as fddemo. Preserve its streams.
  if (argc > 1 && strcmp(argv[1], "-c") == 0) {
    if (argc != 3 || strlen(argv[2]) >= sizeof(buf))
      panic("usage: sh -c command (under 100 bytes)");
    initui(1);
    runline(argv[2]);
    exit(1);
  }

  // Ensure that three file descriptors are open.
  while ((fd = open("console", O_RDWR)) >= 0) {
    if (fd >= 3) {
      close(fd);
      break;
    }
  }

  initui(0);

  // Read and run input commands.
  while (getcmd(buf, sizeof(buf)) >= 0) {
    char *cmd = buf;
    while (*cmd == ' ' || *cmd == '\t')
      cmd++;
    if (*cmd == '\n') // is a blank command
      continue;
    if (setting(cmd))
      continue;
    if (cmd[0] == 'c' && cmd[1] == 'd' && cmd[2] == ' ') {
      // Chdir must be called by the parent, not the child.
      cmd[strlen(cmd) - 1] = 0; // chop \n
      if (chdir(cmd + 3) < 0)
        fprintf(2, "cannot cd %s\n", cmd + 3);
    } else {
      if (fork1() == 0)
        runline(cmd);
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
