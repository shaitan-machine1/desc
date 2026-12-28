/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"

int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1 || *env("SESSION_RUNTIME_DIR") != '/') {
        fputs("terminate-session: expected no arguments and an absolute SESSION_RUNTIME_DIR\n", stderr);
        return 1;
    }
    if (unsetenv("DINIT_SOCKET_PATH") || access(BIN "dinitctl", X_OK)) { perror("terminate-session"); return 1; }
    pid_t pid = fork();
    if (pid < 0) { perror("terminate-session fork"); return 1; }
    if (pid) return 0;
    int input;
    if (setsid() < 0 || (input = open("/dev/null", O_RDONLY)) < 0 ||
        dup2(input, STDIN_FILENO) < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
        perror("terminate-session detach"); _exit(1);
    }
    if (input != STDIN_FILENO && input != STDOUT_FILENO) close(input);
    execl(BIN "dinitctl", "dinitctl", "--session", "shutdown", (char *)NULL);
    _exit(exec_error(BIN "dinitctl"));
}
