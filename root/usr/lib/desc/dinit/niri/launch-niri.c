/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"

int main(int argc, char **argv)
{
    (void)argv;
    const char *runtime = env("SESSION_RUNTIME_DIR"), *ipc = env("NIRI_SOCKET");
    size_t n = strlen(runtime);
    char wayland[PATH_MAX];
    if (argc != 1 || !runtime_ok(runtime) || !same_display() ||
        !format(wayland, sizeof wayland, "%s/wayland", runtime) || strcmp(wayland, env("WAYLAND_DISPLAY")) ||
        strncmp(ipc, runtime, n) || ipc[n] != '/' || !ipc[n+1] || ipc[n+1] == '.') goto invalid;
    for (const char *p = ipc + n + 1; *p; ++p) if (!token_char((unsigned char)*p)) goto invalid;
    if (!socket_path_ok(ipc)) return 1;
    execl(BIN "with-device", "with-device", "--", BIN "niri", "--session", "--no-environment-import",
          "--wayland-socket", wayland, "--ipc-socket", ipc, "--x11-display", env("DISPLAY"), (char *)NULL);
    return exec_error(BIN "with-device");
invalid:
    fputs("launch-niri: invalid compositor endpoint configuration\n", stderr);
    return 1;
}
