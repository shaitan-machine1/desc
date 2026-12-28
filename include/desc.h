/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef DESC_H
#define DESC_H
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

/* Only fixture builds supply these at compile time. */
#ifndef DESC_PREFIX
#define DESC_PREFIX ""
#endif
#ifndef DESC_BIN
#define DESC_BIN "/usr/bin/"
#endif
#define DESC DESC_PREFIX "/usr/lib/desc"
#define BACKEND DESC "/dinit"
#define BIN DESC_BIN
#define X11 "/tmp/.X11-unix"

static inline const char *env(const char *key)
{
    const char *s = getenv(key);
    return s ? s : "";
}

/* Format strings are internal; the result is bounded by the caller's buffer. */
static inline bool format(char *s, size_t size, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(s, size, fmt, args);
    va_end(args);
    if (n < 0 || (size_t)n >= size) {
        errno = ENAMETOOLONG;
        return false;
    }
    return true;
}

static inline bool token_char(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
}

static inline bool runtime_ok(const char *path)
{
    if (*path != '/') return false;
    const char *directory = path;
    const char *part = ++path;
    for (;;) {
        if (*path == '/' || !*path) {
            size_t n = (size_t)(path - part);
            if (!n || (n == 1 && part[0] == '.') || (n == 2 && !memcmp(part, "..", 2))) return false;
            if (!*path) break;
            part = path + 1;
        } else if (!token_char((unsigned char)*path)) return false;
        ++path;
    }
    struct stat st;
    return !stat(directory, &st) && S_ISDIR(st.st_mode);
}

static inline bool socket_path_ok(const char *s)
{
    if (strlen(s) < sizeof(((struct sockaddr_un *)0)->sun_path)) return true;
    fprintf(stderr, "Unix socket path too long: %s\n", s);
    return false;
}

static inline bool number(const char *s, long max, long *value)
{
    if (!*s || strspn(s, "0123456789") != strlen(s)) return false;
    char *end;
    errno = 0;
    long n = strtol(s, &end, 10);
    if (errno || *end || n > max) return false;
    *value = n;
    return true;
}

static inline int display_number(const char *s)
{
    long n;
    return *s == ':' && s[1] != '0' && number(s + 1, 120, &n) && n >= 99 ? (int)n : -1;
}

static inline bool write_all(int fd, const void *buf, size_t size)
{
    const char *p = buf;
    while (size) {
        ssize_t n = write(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

static inline int exec_error(const char *path)
{
    int error = errno;
    fprintf(stderr, "%s: %s\n", path, strerror(error));
    return error == ENOENT ? 127 : 126;
}

static inline int child_status(pid_t pid)
{
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) { perror("waitpid"); return 1; }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static inline int run_wait(const char *path, char *const argv[])
{
    pid_t pid = fork();
    if (!pid) { execv(path, argv); _exit(exec_error(path)); }
    if (pid < 0) { perror("fork"); return 1; }
    return child_status(pid);
}

/* An absent desktop hook is allowed; do not mistake other lookup errors for absence. */
static inline bool desktop_finish_path(char *path, size_t size, const char *desktop)
{
    if (!format(path, size, BACKEND "/%s/finish", desktop)) return false;
    struct stat st;
    if (!lstat(path, &st)) return true;
    if (errno != ENOENT) { perror(path); return false; }
    *path = '\0';
    return true;
}

static inline bool reserve(char display[5])
{
    int p[2];
    char pidstr[32];
    snprintf(pidstr, sizeof pidstr, "%ld", (long)getpid());
    if (pipe(p)) { perror("pipe"); return false; }
    pid_t pid = fork();
    if (!pid) {
        close(p[0]);
        if (dup2(p[1], STDOUT_FILENO) < 0) _exit(1);
        if (p[1] != STDOUT_FILENO) close(p[1]);
        execl(DESC "/xdisplay", "xdisplay", "reserve", "--pid", pidstr, (char *)NULL);
        _exit(exec_error(DESC "/xdisplay"));
    }
    close(p[1]);
    if (pid < 0) { close(p[0]); perror("fork"); return false; }
    size_t used = 0;
    while (used < 4) {
        ssize_t n = read(p[0], display + 1 + used, 4 - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
    }
    close(p[0]);
    if (child_status(pid) || used < 3 || display[used] != '\n') return false;
    display[0] = ':';
    display[used] = '\0';
    return display_number(display) >= 0;
}

static inline int release(char *display)
{
    char *args[] = {"xdisplay", "release", display, NULL};
    return run_wait(DESC "/xdisplay", args);
}

static inline bool hostname(char *name, size_t size)
{
    if (gethostname(name, size) || !memchr(name, 0, size) || !*name) return false;
    for (const char *p = name; *p; ++p) if (!token_char((unsigned char)*p)) return false;
    return true;
}

static inline bool config_home(char *path, size_t size)
{
    const char *xdg = env("XDG_CONFIG_HOME"), *home = env("HOME");
    if (*xdg ? *xdg == '/' && format(path, size, "%s", xdg) :
               *home == '/' && format(path, size, "%s/.config", home)) return true;
    fputs("XDG_CONFIG_HOME (or HOME when unset) must be absolute and fit the configured path\n", stderr);
    return false;
}

static inline bool same_display(void)
{
    return display_number(env("DISPLAY")) >= 0 && !strcmp(env("DISPLAY"), env("XWAYLAND_DISPLAY"));
}
#endif
