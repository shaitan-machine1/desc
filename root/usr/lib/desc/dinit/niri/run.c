/* SPDX-License-Identifier: GPL-3.0-only */
#include "desktop-run.h"

int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1) return 2;
    char runtime[PATH_MAX], socket[PATH_MAX];
    if (!format(runtime, sizeof runtime, "%s", env("SESSION_RUNTIME_DIR")) || !runtime_ok(runtime)) {
        fputs("niri-desc: expected an absolute SESSION_RUNTIME_DIR directory\n", stderr);
        return 1;
    }
    if (!format(socket, sizeof socket, "%s/niri.sock", runtime) || !socket_path_ok(socket)) return 1;
    if (setenv("NIRI_SOCKET", socket, 1)) { perror("NIRI_SOCKET"); return 1; }
    return start_desktop("niri", "niri", runtime);
}
