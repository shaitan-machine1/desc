/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"

int main(int argc, char **argv)
{
    (void)argv;
    const char *runtime = env("SESSION_RUNTIME_DIR");
    char host[256], address[PATH_MAX], authority[PATH_MAX];
    if (argc != 1 || !runtime_ok(runtime) || !hostname(host, sizeof host) ||
        !format(address, sizeof address, "unix/%s:%s/ksmserver.sock", host, runtime) ||
        !format(authority, sizeof authority, "%s/ICEauthority", runtime) ||
        strcmp(address, env("SESSION_MANAGER")) || strcmp(authority, env("ICEAUTHORITY"))) {
        fputs("launch-ksmserver: invalid ICE endpoint configuration\n", stderr);
        return 1;
    }
    if (unsetenv("SESSION_MANAGER") || unsetenv("ICEAUTHORITY")) { perror("ICE environment"); return 1; }
    execl(BIN "ksmserver", "ksmserver", "--ice-address", address, "--ice-authority", authority, (char *)NULL);
    return exec_error(BIN "ksmserver");
}
