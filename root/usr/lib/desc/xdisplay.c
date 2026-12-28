/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"
#include <signal.h>
#include <time.h>

static volatile sig_atomic_t stopped;
static void stop(int signo) { stopped = signo; }

/* -1 means unknown, not available. */
static int available(int n)
{
    char path[64];
    snprintf(path, sizeof path, X11 "/X%d", n);
    struct stat st;
    if (!lstat(path, &st)) return 0;
    if (errno != ENOENT) return -1;
#ifdef __linux__
    FILE *unix_sockets = fopen("/proc/net/unix", "r");
    if (!unix_sockets) return -1;
    char *line = NULL;
    size_t cap = 0;
    int answer = 1;
    while (getline(&line, &cap, unix_sockets) >= 0) {
        char *end = strrchr(line, '\n');
        if (end) *end = 0;
        char *name = strrchr(line, ' ');
        if (!name) continue;
        ++name;
        if (!strcmp(name, path) || (*name == '@' && !strcmp(name + 1, path))) {
            answer = 0;
            break;
        }
    }
    if (ferror(unix_sockets)) answer = -1;
    free(line);
    fclose(unix_sockets);
    return answer;
#else
    return 1;
#endif
}

static void rollback(const char *lock, const char *temp)
{
    struct stat a, b;
    if (!lstat(lock, &a) && !lstat(temp, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino) unlink(lock);
}

static int claim(long pid)
{
    struct sigaction sa = {.sa_handler = stop};
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, NULL) || sigaction(SIGHUP, &sa, NULL) ||
        sigaction(SIGINT, &sa, NULL)) { perror("sigaction"); return 1; }
    sa.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &sa, NULL)) { perror("sigaction"); return 1; }
    char temp[] = "/tmp/.sglogin-xlock.XXXXXXXX";
    int fd = mkstemp(temp);
    if (fd < 0) { perror(temp); return 1; }
    char record[16], lock[64];
    int len = snprintf(record, sizeof record, "%10ld\n", pid);
    bool ok = write_all(fd, record, (size_t)len) && !fchmod(fd, 0444);
    if (!ok) perror(temp);
    if (close(fd)) ok = false;
    for (int n = 99; ok && !stopped && n <= 120; ++n) {
        snprintf(lock, sizeof lock, "/tmp/.X%d-lock", n);
        if (link(temp, lock)) continue;
        int usable = available(n);
        if (usable < 0) perror("cannot inspect local X11 listeners");
        if (usable == 1 && !stopped) {
            len = snprintf(record, sizeof record, "%d\n", n);
            if (write_all(STDOUT_FILENO, record, (size_t)len)) { unlink(temp); return 0; }
            perror("xdisplay stdout");
        }
        rollback(lock, temp);
        if (usable != 0) { ok = false; break; }
    }
    unlink(temp);
    if (ok && !stopped) fputs("xdisplay: no free X11 reservation in :99 through :120\n", stderr);
    return stopped ? 128 + stopped : 1;
}

int main(int argc, char **argv)
{
    long pid;
    if (argc == 4 && !strcmp(argv[1], "reserve") && !strcmp(argv[2], "--pid") &&
        argv[3][0] != '0' && strlen(argv[3]) <= 10 && number(argv[3], LONG_MAX, &pid) && pid > 0) return claim(pid);
    int n;
    if (argc == 3 && !strcmp(argv[1], "release") && (n = display_number(argv[2])) >= 0) {
        char lock[64];
        snprintf(lock, sizeof lock, "/tmp/.X%d-lock", n);
        for (int attempt = 0; attempt < 20; ++attempt) {
            int usable = available(n);
            if (usable == 1) {
                if (!unlink(lock) || errno == ENOENT) return 0;
                perror(lock);
                return 1;
            }
            if (usable < 0) { perror("cannot inspect local X11 listeners"); return 1; }
            nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
        }
        fprintf(stderr, "xdisplay: retaining %s: an X11 socket still exists\n", lock);
        return 1;
    }
    fputs("usage: xdisplay reserve --pid PID | xdisplay release :DISPLAY\n", stderr);
    return 1;
}
