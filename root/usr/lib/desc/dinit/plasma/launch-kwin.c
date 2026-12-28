/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/file.h>
#include <sys/socket.h>

static volatile sig_atomic_t stop_signal, child_pid;
static void stop(int signo)
{
    int saved = errno;
    stop_signal = signo;
    if (child_pid > 0) kill((pid_t)child_pid, signo);
    errno = saved;
}

static bool public_reservation(int number)
{
    char path[64], expected[32], found[32];
    snprintf(path, sizeof path, "/tmp/.X%d-lock", number);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    int len = snprintf(expected, sizeof expected, "%10ld\n", (long)getppid());
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() &&
        (st.st_mode & 07777) == 0444 && read(fd, found, sizeof found) == len && !memcmp(found, expected, (size_t)len);
    close(fd);
    return ok;
}

static bool remove_owned(const char *path, mode_t type)
{
    struct stat st;
    if (lstat(path, &st)) return errno == ENOENT;
    if (st.st_uid != getuid() || (st.st_mode & S_IFMT) != type) { errno = EPERM; return false; }
    return !unlink(path);
}

static bool prepare_wayland(const char *path)
{
    char lock[PATH_MAX];
    if (!format(lock, sizeof lock, "%s.lock", path)) return false;
    int fd = open(lock, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT && remove_owned(path, S_IFSOCK);
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid();
    if (!ok) errno = EPERM;
    else ok = !flock(fd, LOCK_EX | LOCK_NB) && remove_owned(path, S_IFSOCK);
    close(fd);
    return ok;
}

static bool address(struct sockaddr_un *addr, socklen_t *len, const char *path, bool abstract)
{
    if (!socket_path_ok(path)) { errno = ENAMETOOLONG; return false; }
    *addr = (struct sockaddr_un){.sun_family = AF_UNIX};
    size_t n = strlen(path);
    memcpy(addr->sun_path + (abstract ? 1 : 0), path, n);
    /* One extra byte for the abstract prefix or pathname terminator. */
    *len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n + 1);
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__DragonFly__) || defined(__OpenBSD__) || defined(__NetBSD__)
    addr->sun_len = (unsigned char)*len;
#endif
    return true;
}

struct node { const char *path; struct stat stat; };

static void remove_created(struct node *node)
{
    struct stat st;
    if (node->path && !lstat(node->path, &st) && st.st_dev == node->stat.st_dev && st.st_ino == node->stat.st_ino && unlink(node->path))
        perror(node->path);
}

static bool remove_stale_listener(const char *path, const struct stat *created)
{
    struct stat st;
    if (lstat(path, &st)) return errno == ENOENT;
    if (created && (st.st_ino != created->st_ino || st.st_dev != created->st_dev)) return true;
    if (!S_ISSOCK(st.st_mode) || st.st_uid != getuid()) { errno = EPERM; return false; }
    struct sockaddr_un addr;
    socklen_t len;
    if (!address(&addr, &len, path, false)) return false;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    bool dead = !fcntl(fd, F_SETFL, O_NONBLOCK) && connect(fd, (struct sockaddr *)&addr, len) < 0 && errno == ECONNREFUSED;
    close(fd);
    if (!dead) { errno = EADDRINUSE; return false; }
    struct node node = {path, st};
    remove_created(&node);
    return true;
}

static int listen_at(const char *path, bool abstract, struct node *node)
{
    struct sockaddr_un addr;
    socklen_t len;
    if (!address(&addr, &len, path, abstract)) return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) || bind(fd, (struct sockaddr *)&addr, len)) goto fail;
    if (!abstract) {
        if (lstat(path, &node->stat)) goto fail;
        node->path = path;
    }
    if (listen(fd, SOMAXCONN)) goto fail;
    return fd;
fail: {
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}
}

static bool value(int fd, unsigned n)
{
    unsigned char bytes[] = {(unsigned char)(n >> 8), (unsigned char)n};
    return write_all(fd, bytes, sizeof bytes);
}

static bool field(int fd, const void *data, size_t n)
{
    return value(fd, (unsigned)n) && write_all(fd, data, n);
}

static bool make_cookie(unsigned char cookie[16])
{
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    size_t used = 0;
    while (used < 16) {
        ssize_t n = read(fd, cookie + used, 16 - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
    }
    close(fd);
    return used == 16;
}

static bool write_authority(const char *path, const char *display, const char *setup, struct node *node)
{
    unsigned char cookie[16];
    char host[256];
    if (!hostname(host, sizeof host) || !make_cookie(cookie)) { errno = EIO; return false; }
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = !fstat(fd, &node->stat);
    if (ok) node->path = path;
    const char *displays[] = {display + 1, setup + 1};
    for (size_t i = 0; i < 2 && ok; ++i) {
        for (size_t wild = 0; wild < 2 && ok; ++wild) {
            ok = value(fd, wild ? 65535 : 256) && field(fd, host, wild ? 0 : strlen(host)) &&
                field(fd, displays[i], strlen(displays[i])) && field(fd, "MIT-MAGIC-COOKIE-1", 18) &&
                field(fd, cookie, sizeof cookie);
        }
    }
    if (close(fd)) ok = false;
    return ok;
}

int main(int argc, char **argv)
{
    (void)argv;
    const char *runtime = env("SESSION_RUNTIME_DIR");
    char wayland[PATH_MAX], authority[PATH_MAX], display[5], setup[5], public_path[64], setup_path[64];
    long notify, seat;
    struct stat st;
    int n = display_number(env("DISPLAY"));
    if (argc != 1 || !runtime_ok(runtime) || !same_display() ||
        !format(wayland, sizeof wayland, "%s/wayland", runtime) || strcmp(wayland, env("WAYLAND_DISPLAY")) ||
        !format(authority, sizeof authority, "%s/Xauthority", runtime) || strcmp(authority, env("XAUTHORITY")) ||
        !number(env("NOTIFY_FD"), INT_MAX, &notify) || !number(env("SEATD_FD"), INT_MAX, &seat) ||
        lstat(X11, &st) || !S_ISDIR(st.st_mode) || st.st_uid || !(st.st_mode & S_ISVTX) || !public_reservation(n)) {
        fputs("launch-kwin: invalid compositor endpoints or display reservation\n", stderr);
        return 1;
    }
    snprintf(display, sizeof display, ":%d", n);
    struct sigaction sa = {.sa_handler = stop};
    sigset_t signals, mask;
    sigemptyset(&signals);
    sigaddset(&signals, SIGTERM); sigaddset(&signals, SIGINT); sigaddset(&signals, SIGHUP);
    sa.sa_mask = signals;
    if (sigaction(SIGTERM, &sa, NULL) || sigaction(SIGINT, &sa, NULL) || sigaction(SIGHUP, &sa, NULL)) {
        perror("launch-kwin sigaction"); return 1;
    }
    if (!reserve(setup)) return stop_signal ? 128 + stop_signal : 1;

    int public_fd = -1, abstract_fd = -1, setup_fd = -1, result = 1;
    bool spawned = false;
    struct node public_node = {0}, setup_node = {0}, auth_node = {0};
    snprintf(public_path, sizeof public_path, X11 "/X%d", n);
    snprintf(setup_path, sizeof setup_path, X11 "/X%s", setup + 1);
    if (stop_signal) goto done;
    if (!prepare_wayland(wayland)) { perror(wayland); goto done; }
#ifdef __linux__
    if ((abstract_fd = listen_at(public_path, true, NULL)) < 0) { perror("public abstract X11 socket"); goto done; }
    setup_fd = listen_at(setup_path, true, NULL);
#else
    setup_fd = listen_at(setup_path, false, &setup_node);
#endif
    if (setup_fd < 0) { perror("private X11 setup socket"); goto done; }
    if (!remove_stale_listener(public_path, NULL) || (public_fd = listen_at(public_path, false, &public_node)) < 0) {
        perror(public_path); goto done;
    }
    if (!remove_owned(authority, S_IFREG) || !write_authority(authority, display, setup, &auth_node)) {
        perror(authority); goto done;
    }
    char public_arg[32], abstract_arg[32], setup_arg[32];
    snprintf(public_arg, sizeof public_arg, "%d", public_fd);
    snprintf(abstract_arg, sizeof abstract_arg, "%d", abstract_fd);
    snprintf(setup_arg, sizeof setup_arg, "%d", setup_fd);
    if (sigprocmask(SIG_BLOCK, &signals, &mask)) { perror("sigprocmask"); goto done; }
    pid_t pid = stop_signal ? -1 : fork();
    if (!pid) {
        struct sigaction def = {.sa_handler = SIG_DFL, .sa_mask = signals};
        sigaction(SIGTERM, &def, NULL); sigaction(SIGINT, &def, NULL); sigaction(SIGHUP, &def, NULL);
        sigprocmask(SIG_SETMASK, &mask, NULL);
        int pass[] = {public_fd, abstract_fd, setup_fd, (int)notify, (int)seat};
        for (size_t i = 0; i < sizeof pass / sizeof pass[0]; ++i) {
            if (pass[i] >= 0 && fcntl(pass[i], F_SETFD, 0)) { perror("KWin fd"); _exit(1); }
        }
        if (unsetenv("WAYLAND_DISPLAY") || unsetenv("DISPLAY") || unsetenv("XWAYLAND_DISPLAY") || unsetenv("XAUTHORITY")) {
            perror("KWin environment"); _exit(1);
        }
        char *args[20] = {"kwin_wayland", "--drm", "--libseat", "--socket", wayland, "--xwayland", "--xwayland-fd", public_arg};
        size_t i = 8;
        if (abstract_fd >= 0) { args[i++] = "--xwayland-fd"; args[i++] = abstract_arg; }
        args[i++] = "--xwayland-display"; args[i++] = display;
        args[i++] = "--xwayland-initfd"; args[i++] = setup_arg;
        args[i++] = "--xwayland-init-display"; args[i++] = setup;
        args[i++] = "--xwayland-xauthority"; args[i++] = authority;
        args[i] = NULL;
        execv(BIN "kwin_wayland", args);
        _exit(exec_error(BIN "kwin_wayland"));
    }
    if (pid < 0 && !stop_signal) perror("launch-kwin fork");
    if (pid > 0) { child_pid = (sig_atomic_t)pid; spawned = true; }
    sigprocmask(SIG_SETMASK, &mask, NULL);
    if (pid > 0) {
        close((int)notify); close((int)seat);
        close(public_fd); public_fd = -1;
        close(setup_fd); setup_fd = -1;
        if (abstract_fd >= 0) { close(abstract_fd); abstract_fd = -1; }
        result = child_status(pid);
        child_pid = 0;
    }
done:
    if (public_fd >= 0) close(public_fd);
    if (abstract_fd >= 0) close(abstract_fd);
    if (setup_fd >= 0) close(setup_fd);
    remove_created(&auth_node);
    if (public_node.path && !remove_stale_listener(public_node.path, &public_node.stat)) perror(public_node.path);
    if (setup_node.path && !remove_stale_listener(setup_node.path, &setup_node.stat)) perror(setup_node.path);
    release(setup);
    return !spawned && stop_signal ? 128 + stop_signal : result;
}
