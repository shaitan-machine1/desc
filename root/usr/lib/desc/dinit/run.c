/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"
#include <dirent.h>

#define OPTIONAL DESC_PREFIX "/usr/lib/dinit.d/session"

static bool mkdirs(char *path)
{
    for (char *p = path + 1; ; ++p) {
        if (*p != '/' && *p) continue;
        char saved = *p;
        *p = 0;
        bool ok = !mkdir(path, 0777);
        if (!ok && errno == EEXIST) {
            struct stat st;
            ok = !stat(path, &st) && S_ISDIR(st.st_mode);
            if (!ok) errno = ENOTDIR;
        }
        if (!ok) perror(path);
        *p = saved;
        if (!ok || !saved) return ok;
    }
}

static bool initialize_boot(const char *user)
{
    char path[PATH_MAX], temp[PATH_MAX];
    if (!format(path, sizeof path, "%s/boot.d", user) || !mkdirs(path) ||
        !format(path, sizeof path, "%s/boot", user)) return false;
    struct stat st;
    if (lstat(path, &st)) {
        if (errno != ENOENT || !format(temp, sizeof temp, "%s/.boot.XXXXXXXX", user)) return false;
        int src = open(BACKEND "/user-boot", O_RDONLY);
        if (src < 0) { perror(BACKEND "/user-boot"); return false; }
        int dst = mkstemp(temp);
        if (dst < 0) { perror(temp); close(src); return false; }
        bool ok = true;
        char buf[4096];
        for (;;) {
            ssize_t n = read(src, buf, sizeof buf);
            if (n < 0 && errno == EINTR) continue;
            if (!n) break;
            if (n < 0 || !write_all(dst, buf, (size_t)n)) { perror(temp); ok = false; break; }
        }
        close(src);
        if (close(dst)) { perror(temp); ok = false; }
        if (ok && link(temp, path) && errno != EEXIST) { perror(path); ok = false; }
        unlink(temp);
        if (!ok) return false;
    }
    return !stat(path, &st) && S_ISREG(st.st_mode) && !access(path, R_OK);
}

/* Names in separate search directories must not shadow each other. */
static bool unique_services(char *const dirs[])
{
    for (size_t i = 0; dirs[i]; ++i) {
        DIR *dir = opendir(dirs[i]);
        if (!dir) { perror(dirs[i]); return false; }
        bool ok = true;
        for (;;) {
            errno = 0;
            struct dirent *ent = readdir(dir);
            if (!ent) { if (errno) { perror(dirs[i]); ok = false; } break; }
            if (ent->d_name[0] == '.') continue;
            char path[PATH_MAX];
            struct stat st;
            if (!format(path, sizeof path, "%s/%s", dirs[i], ent->d_name) || lstat(path, &st)) {
                perror(dirs[i]); ok = false; break;
            }
            if (S_ISDIR(st.st_mode)) continue;
            for (size_t j = 0; j < i; ++j) {
                if (!format(path, sizeof path, "%s/%s", dirs[j], ent->d_name)) { ok = false; break; }
                if (!lstat(path, &st)) {
                    if (S_ISDIR(st.st_mode)) continue;
                    fprintf(stderr, "ambiguous definition: %s (%s and %s)\n", ent->d_name, dirs[j], dirs[i]);
                    ok = false; break;
                }
                if (errno != ENOENT) { perror(path); ok = false; break; }
            }
            if (!ok) break;
        }
        closedir(dir);
        if (!ok) return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    const char *desktop = argc == 2 ? argv[1] : "";
    if (*desktop < 'a' || *desktop > 'z' || strspn(desktop, "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(desktop)) {
        fputs("usage: run DESKTOP\n", stderr);
        return 2;
    }
    char finish[PATH_MAX], services[PATH_MAX], root[PATH_MAX];
    char config[PATH_MAX], user[PATH_MAX], linkpath[PATH_MAX];
    if (!desktop_finish_path(finish, sizeof finish, desktop)) return 1;
    int status = 1;
    const char *runtime = env("SESSION_RUNTIME_DIR");
    if (!runtime_ok(runtime)) { fputs("DESC backend: invalid SESSION_RUNTIME_DIR\n", stderr); goto failed; }
    if (!config_home(config, sizeof config) || !format(user, sizeof user, "%s/dinit.d/desc/%s", config, desktop) ||
        !format(services, sizeof services, BACKEND "/%s/services", desktop) ||
        !format(root, sizeof root, "%s/desktop-boot", services) ||
        !format(linkpath, sizeof linkpath, "%s/terminate-session", runtime)) goto failed;
    struct stat st;
    if (stat(root, &st) || !S_ISREG(st.st_mode)) { fputs("DESC backend: missing desktop-boot\n", stderr); goto failed; }
    if (!initialize_boot(user)) { fputs("DESC backend: cannot initialize readable user boot\n", stderr); goto failed; }
    char *dirs[] = {services, OPTIONAL, user, NULL};
    if (!unique_services(dirs)) goto failed;
    if (symlink(BACKEND "/terminate-session", linkpath)) { perror("cannot install login-local terminate-session"); goto failed; }
    char *args[6 + 2 * (sizeof dirs / sizeof *dirs - 1)] = {"dinit", "--session"};
    size_t n = 2;
    if (*finish) {
        args[n++] = "--on-exit";
        args[n++] = finish;
    }
    for (size_t i = 0; dirs[i]; ++i) {
        args[n++] = "--services-dir";
        args[n++] = dirs[i];
    }
    args[n++] = "desktop-boot";
    args[n] = NULL;
    execv(BIN "dinit", args);
    status = exec_error(BIN "dinit");
    if (unlink(linkpath)) perror(linkpath);
failed:
    if (*finish) run_wait(finish, (char *[]){finish, NULL});
    return status;
}
