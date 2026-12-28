/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"

static bool audio_runtime(const char *runtime)
{
    char path[PATH_MAX];
    const char *sockets[] = {"dinitctl", "pipewire-0", "pipewire-0-manager", "pulse/native", NULL};
    for (size_t i = 0; sockets[i]; ++i) {
        if (!format(path, sizeof path, "%s/%s", runtime, sockets[i]) || !socket_path_ok(path)) return false;
    }
    if (!format(path, sizeof path, "%s/pulse", runtime) || mkdir(path, 0700) ||
        setenv("PIPEWIRE_RUNTIME_DIR", runtime, 1) || setenv("PULSE_RUNTIME_PATH", path, 1)) {
        perror("cannot create login-local Pulse runtime");
        return false;
    }
    return true;
}

static int start_desktop(const char *desktop, const char *identity, const char *runtime)
{
    char wayland[PATH_MAX], bus[PATH_MAX], address[PATH_MAX], display[5];
    if (!format(wayland, sizeof wayland, "%s/wayland", runtime) || !socket_path_ok(wayland) ||
        !format(bus, sizeof bus, "%s/bus", runtime) || !socket_path_ok(bus) ||
        !format(address, sizeof address, "unix:path=%s", bus)) return 1;
    if (setenv("XDG_CURRENT_DESKTOP", identity, 1) || setenv("XDG_SESSION_DESKTOP", identity, 1) ||
        setenv("XDG_SESSION_TYPE", "wayland", 1) || setenv("WAYLAND_DISPLAY", wayland, 1) ||
        setenv("DBUS_SESSION_BUS_ADDRESS", address, 1)) { perror("desktop environment"); return 1; }
    if (!audio_runtime(runtime) || !reserve(display)) return 1;
    if (setenv("DISPLAY", display, 1) || setenv("XWAYLAND_DISPLAY", display, 1)) {
        perror("display environment");
        release(display);
        return 1;
    }
    execl(BACKEND "/run", "run", desktop, (char *)NULL);
    int status = exec_error(BACKEND "/run");
    char finish[PATH_MAX];
    if (desktop_finish_path(finish, sizeof finish, desktop) && *finish) {
        char *args[] = {finish, NULL};
        run_wait(finish, args);
    }
    return status;
}
