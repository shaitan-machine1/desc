/* SPDX-License-Identifier: GPL-3.0-only */
#include "desktop-run.h"

int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1) return 2;
    char runtime[PATH_MAX];
    if (!format(runtime, sizeof runtime, "%s", env("SESSION_RUNTIME_DIR")) || !runtime_ok(runtime)) {
        fputs("plasma-desc: expected an absolute SESSION_RUNTIME_DIR directory\n", stderr);
        return 1;
    }
    char socket[PATH_MAX], host[256], config[PATH_MAX], config_dirs[PATH_MAX];
    char address[PATH_MAX], authority[PATH_MAX], xauthority[PATH_MAX], uid[32];
    if (!config_home(config, sizeof config)) return 1;
    if (!hostname(host, sizeof host)) { fputs("plasma-desc: invalid hostname for ICE\n", stderr); return 1; }
    const char *dirs = env("XDG_CONFIG_DIRS");
    if (!format(socket, sizeof socket, "%s/ksmserver.sock", runtime) || !socket_path_ok(socket) ||
        !format(address, sizeof address, "unix/%s:%s", host, socket) ||
        !format(authority, sizeof authority, "%s/ICEauthority", runtime) ||
        !format(xauthority, sizeof xauthority, "%s/Xauthority", runtime) ||
        !format(config_dirs, sizeof config_dirs, "%s/kdedefaults:%s", config, *dirs ? dirs : "/etc/xdg")) return 1;
    snprintf(uid, sizeof uid, "%lu", (unsigned long)geteuid());
    if (setenv("KDE_FULL_SESSION", "true", 1) || setenv("KDE_SESSION_VERSION", "6", 1) ||
        setenv("KDE_SESSION_UID", uid, 1) || setenv("XDG_MENU_PREFIX", "plasma-", 1) ||
        setenv("XDG_CONFIG_DIRS", config_dirs, 1) || setenv("XAUTHORITY", xauthority, 1) ||
        setenv("SESSION_MANAGER", address, 1) || setenv("ICEAUTHORITY", authority, 1)) {
        perror("Plasma environment"); return 1;
    }
    return start_desktop("plasma", "KDE", runtime);
}
