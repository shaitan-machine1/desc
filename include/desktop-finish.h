/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"

/* Build a separate finish executable for each reference integration. */
int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1 || display_number(env("DISPLAY")) < 0) return 2;
    execl(DESC "/xdisplay", "xdisplay", "release", env("DISPLAY"), (char *)NULL);
    return exec_error(DESC "/xdisplay");
}
