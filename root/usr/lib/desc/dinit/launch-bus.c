/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"

int main(int argc, char **argv)
{
    (void)argv;
    const char *address = env("DBUS_SESSION_BUS_ADDRESS");
    char notify[64];
    long fd;
    if (argc != 1 || !*address || !number(env("NOTIFY_FD"), INT_MAX, &fd) || fd <= STDERR_FILENO ||
        !format(notify, sizeof notify, "--print-address=%ld", fd)) {
        fputs("launch-bus: invalid private bus environment\n", stderr);
        return 1;
    }
    if (unsetenv("NOTIFY_FD")) { perror("NOTIFY_FD"); return 1; }
    execl(BIN "dbus-daemon", "dbus-daemon", "--session", "--nofork", "--nopidfile",
          "--address", address, notify, (char *)NULL);
    return exec_error(BIN "dbus-daemon");
}
