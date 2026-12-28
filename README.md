# Desktop Environment Session Convention (DESC)

DESC is a specification/convention/contract. Its goal is to:
- Standartize the DE startup, runtime, shutdown, and discovery,
- Provide helpers and adaptors to make it all possible.

DESC is not a service manager, but it requires one. Reference implementation has Dinit backend.

DESC is not in conflict with Freedesktop specifications or Systemd. Ideally, I'd like:
- Freedesktop to adopt `SESSION_RUNTIME_DIR` as part of their `XDG_*` specification
- Systemd-logind to manage `SESSION_RUNTIME_DIR`
- DEs to adopt DESC as a way to launch their desktops

DESC is portable across Unix-like OS. I haven't tested this reference implementation outside Linux, but it should be portable.

# Problems that this convention solves

## 1. DE's own session managers

Most of DEs run their own desktop session managers. I think it's pointless for every DE to implement that. All of them run services, the same ones that normal service managers(e.g. Dinit or S6) can supervise.

## 2. Systemd --user and desktop lifetime

KDE and Gnome acknowledge problem 1, and they decided to opt-depend and hard-depend on `systemd --user` for desktop service supervision. This is bad, because:
1. There is only one user service manager for all same-user sessions. You cannot log in to your account on 2 seats and launch the same desktop at the same time.
2. DE devs have to maintain code that asks systemd to start/stop services, do some weird schlongabonga with env variables(because it doesn't inherit session env), clearing past fails, etc. [KDE example](https://invent.kde.org/plasma/plasma-workspace/-/blob/master/startkde/startplasma.cpp).
3. DE has to depend on systemd - opt-depend like KDE, or [hard-depend like Gnome](https://blogs.gnome.org/adrianvovk/2025/06/10/gnome-systemd-dependencies). 

All 3 problems are the result of a bad lifetime. You should run desktop session services in a session service manager, not user service manager.

## 3. `XDG_RUNTIME_DIR` is not enough

`XDG_RUNTIME_DIR` is per-user runtime dir. DESC specifies `SESSION_RUNTIME_DIR`, which is per-session runtime directory. 

These can use it:
- `XDG_RUNTIME_DIR/wayland-<N>` -> `SESSION_RUNTIME_DIR/wayland`
- `XDG_RUNTIME_DIR/pipewire-<N>` -> `SESSION_RUNTIME_DIR/pipewire-0`
- `XDG_RUNTIME_DIR/dinitctl` for `dinit --user` -> `SESSION_RUNTIME_DIR/dinitctl` for `dinit --session`


# DESC specification

- **Backend** - a foundation, that DEs rely on for handling the common logic, and adapting it to the service manager(e.g. Dinit).
- **Desktop** - desktop environment.

File structure:
```text
/usr/lib/desc/
└── {backend}/
    ├── run
    ├── finish             # optional
    └── {desktop}/
        ├── desktop.conf
        ├── run            # optional
        └── finish         # optional
```

There are 5 main things that different pieces of software must do in order to be DESC-compliant:

1. `SESSION_RUNTIME_DIR` must be set before launching DESC-compliant desktop. DESC backend must not manage this. In case of SGLogin, [Sessiond](https://github.com/shaitan-machine1/sessiond) creates it, sets env variable, and cleans it up when login session ends.
2. Before starting desktop services, backend must place an executable that triggers session termination at `$SESSION_RUNTIME_DIR/terminate-session`.
3. `run` - startup script for desktop. Backend-level `run` is the default one, and must be launched as `./{backend}/run {desktop}`. If desktop-level `run` is present, it is an override. Desktop must be launched as `./{backend}/{desktop}/run`. Greeter must choose the correct `run` script. The script typically does the desktop/backend-specific setup, and executes the service manager. `run` is mandatory at backend level, and optional at desktop-level.
4. `finish` - script that runs when desktop session ends. Backend must run it after service manager exits. Uses the same override logic: `./{backend}/finish {desktop}` by default, or `./{backend}/{desktop}/finish` if overriden. The script typically does the cleanup after desktop session. `finish` is optional at both levels.
5. Backend must allow users to define services, and enable them for specific desktops. For example, Pipewire, Noctalia.
6. Desktop must have a config at `{backend}/{desktop}/desktop.conf` with `Name=` and `Description=`. Greeter must interpret it.


# Reference implementation with Dinit backend

This is the file structure of Dinit backend:

```text
/usr/lib/desc/
├── wait-for-bus-name
├── xdisplay
└── dinit/
    ├── run
    ├── terminate-session
    ├── launch-bus
    ├── desktop-boot
    ├── user-boot
    ├── niri/
    │   ├── desktop.conf
    │   ├── run
    │   ├── finish
    │   ├── launch-niri
    │   └── services/
    │       ├── desktop-boot -> ../../desktop-boot
    │       ├── dbus
    │       ├── desktop-ready
    │       ├── niri
    │       └── boot.d/
    │           ├── dbus -> ../dbus
    │           ├── desktop-ready -> ../desktop-ready
    │           └── niri -> ../niri
    └── plasma/
        ├── desktop.conf
        ├── run
        ├── finish
        ├── launch-kwin
        ├── launch-ksmserver
        └── services/
            ├── desktop-boot -> ../../desktop-boot
            ├── dbus
            ├── desktop-ready
            ├── ksmserver
            ├── ksmserver-ready
            ├── kwin
            ├── plasma-polkit
            ├── plasma-powerdevil
            ├── plasmashell
            └── boot.d/
                ├── dbus              -> ../dbus
                ├── desktop-ready     -> ../desktop-ready
                ├── ksmserver         -> ../ksmserver
                ├── ksmserver-ready   -> ../ksmserver-ready
                ├── kwin              -> ../kwin
                ├── plasma-polkit     -> ../plasma-polkit
                ├── plasma-powerdevil -> ../plasma-powerdevil
                └── plasmashell       -> ../plasmashell

/usr/lib/dinit.d/session/
├── noctalia
├── pipewire
├── pipewire-pulse
└── wireplumber

/usr/share/wayland-sessions/
├── niri-desc.desktop
└── plasma-desc.desktop

~/.config/dinit.d/desc/
├── niri/
│   ├── boot            -> /usr/lib/desc/dinit/user-boot
│   └── boot.d/
│       └── noctalia    -> /usr/lib/dinit.d/session/noctalia
└── plasma/
    ├── boot            -> /usr/lib/desc/dinit/user-boot
    └── boot.d/

$SESSION_RUNTIME_DIR/
└── terminate-session   -> /usr/lib/desc/dinit/terminate-session
```

To make this implementation possible, I forked pretty much everything(except Pipewire):
- Dinit
- KDE Plasma's KSMServer
- KDE Plasma's plasma-shutdown
- KDE Plasma's KWin
- Niri
- Noctalia


## Why fork Dinit

A service manager doesn't have to be DESC-compliant, but Dinit needs session scope. It has `--system`, `--user` scopes, but not `--session`. That's why I forked Dinit and used it here. The reference implementation requires this fork of Dinit. I want to upstream these changes into Dinit after Freedesktop adopts `SESSION_RUNTIME_DIR`.

The main change is that `dinitctl --session` and `dinit --session` will use `$SESSION_RUNTIME_DIR/dinitctl` socket by default. And `--on-exit` launch arg, so that it can run `finish` script.

## Why fork Kwin, Niri, KSMServer

The main problem with running DE services in a normal service manager, is **env variable callback**.

Typically, compositors use that pattern to:
1. Choose wayland display and place the socket at `XDG_RUNTIME_DIR`.
2. Call back to session manager, to set this env variable for all other services: `WAYLAND_DISPLAY=wayland-1`.
3. Other services get `WAYLAND_DISPLAY` env variable. They use it to know what Wayland socket to connect to.

This is a bad pattern, because:
1. If the compositor crashes, all other services will have a stale wayland display. This can be avoided in dinit, but this still is an unnecessary complication.
2. Compositor has to know how to make a callback, and has to depend on the session manager.

It is much better to simply setup all the paths for Wayland, X11, KSMServer sockets, and other files **before** starting Dinit, keeping env variables immutable. That's what forks are needed for.

With [Plasma's `run` script](root/usr/lib/desc/dinit/plasma/run.c), the idea is that:
- Wayland socket, KSMServer socket, ICEAuthority, XAuthority can be preset under `SESSION_RUNTIME_DIR`, there won't be any competing sockets/files at the same path, because this directory is dedicated for this session, not for all sessions of this user.
- X11 display is under `/tmp/.X11-unix/`, which is shared among different users and session. So we need to place the lock under `/tmp/.X<N>-lock` with `run` script's PID.

Surprisingly, KWin doesn't nee a fork just for that, only a wrapper around it. I forked KWin to make it support Libseat, this is unrelated to this problem.

With [Niri's `run` script](root/usr/lib/desc/dinit/niri/run.c):
- Wayland and `NIRI_SOCKET` sockets are preset under `SESSION_RUNTIME_DIR`.
- X11 display are handled in the same way as KDE.

## Why fork Plasma-shutdown(and Niri)

To support [DESC specification #2](#desc-specification). Plasma-shutdown needs to make a callback to terminate desktop session, ideally without knowing about the exact service manager.

Same thing for Niri, it needs to know how to terminate session. 

## Why fork Noctalia

Noctalia socket is not controlled by env variable, but constructed as:
```sh
{$XDG_RUNTIME_DIR}/noctalia-{$WAYLAND_DISPLAY}.sock
```

That works when `WAYLAND_DISPLAY=wayland-0`. But with `WAYLAND_DISPLAY=/run/session/123/wayland`, it produces:

 ```text
/run/user/1000/noctalia-/run/session/123/wayland.sock
 ```

The fork instead takes the directory and basename of the Wayland socket separately, producing:

```text
/run/session/123/noctalia-wayland.sock
```

I think this is Noctalia's general problem, and should be solved in upstream. Although I'm not sure this exact solution is the best.

## User-enabled services

This is the feature that Dinit backend provides. It allows users to enable optional desktop services, e.g. Noctalia and Pipewire:

```sh
dinitctl --session enable pipewire
dinitctl --session enable pipewire-pulse
dinitctl --session enable wireplumber

dinitctl --session enable noctalia
```

This will enable these services for the desktop that you're running right now.

- **Why not use Niri's `spawn-at-startup` to run Noctalia?** Because Niri won't supervise Noctalia, but only spawn. DESC is made to standartize service supervision across DEs.
- **Why not enable them by default?** Because you want to run Noctalia with Niri, not with KDE.
- **Why run Pipewire inside session-specific service manager, not user service manager?** Because Pipewire is a desktop service, not the one that needs sharing between many login sessions. I want desktops to run a dedicated pipewire instance.

# How to run your desktop under DESC / Dinit

Adapt your DE. This is what I encountered with KDE, Niri, Noctalia:
- Don't rely on [env variable callback](#why-fork-kwin-niri-ksmserver)
- Support [absolute `WAYLAND_DISPLAY` socket path](#why-fork-noctalia)
- Use [`$SESSION_RUNTIME_DIR/terminate-session`](#why-fork-plasma-shutdownand-niri) to terminate your DE.

Let's say you're Cosmic developer, who wants to replace `cosmic-session` with DESC / Dinit. To start:
1. Create a `cosmic` directory under `dinit` backend.
2. Define `desktop.conf` under `cosmic`. Specify `Name=` and `Description=` of your desktop.

Scripts:
1. Create `run` script. Make it setup desktop-specific things. You will likely need to reserve X11 display lock, and setup env variables.
2. At the end of `run`, execute `/usr/lib/desc/dinit/run cosmic`. This will start dinit with services located under `services` directory and user's optional services.
3. Create `finish` script, if you need to cleanup something, that was created by `run`.

Services:
1. Create `services` directory, and define your Dinit services normally.
2. Create `services/boot.d` directory, and place symlinks from `services` here. This directory contains services enabled on startup.
3. Place a symlink `desktop-boot` -> `../../desktop-boot`. This will startup your services under boot.d and user-enabled services.

You don't need to handle Pipewire. [User is expected to enable it](#user-enabled-services).

Helpers:
- [xdisplay](root/usr/lib/desc/xdisplay.c) - you will likely need to use it in `run` and `finish` scripts to reserve/release X11 lock.
- [launch-bus](root/usr/lib/desc/dinit/launch-bus.c) - if you'll need dbus, this is the launcher, that interprets preset `DBUS_SESSION_BUS_ADDRESS` as "start D-Bus at this address".
- [wait-for-bus-name](root/usr/lib/desc/wait-for-bus-name.c) - typically used in `<srv-name>-ready` services, e.g. `ksmserver-ready`.

You will likely end up with something like this:

```text
/usr/lib/desc/
├── wait-for-bus-name
├── xdisplay
└── dinit/
    ├── run
    ├── terminate-session
    ├── launch-bus
    ├── desktop-boot
    ├── user-boot
    └── cosmic/
        ├── desktop.conf
        ├── run
        ├── finish
        ├── launch-comp
        └── services/
            ├── desktop-boot -> ../../desktop-boot
            ├── dbus
            ├── cosmic-comp
            ├── cosmic-settings-daemon
            ├── cosmic-panel
            ├── cosmic-notifications
            ├── cosmic-app-library
            ├── cosmic-launcher
            ├── cosmic-workspaces
            ├── cosmic-osd
            ├── cosmic-osk
            ├── cosmic-bg
            ├── cosmic-files-applet
            ├── cosmic-idle
            └── boot.d/
                ├── dbus                       -> ../dbus
                ├── cosmic-comp                -> ../cosmic-comp
                ├── cosmic-settings-daemon     -> ../cosmic-settings-daemon
                ├── cosmic-panel               -> ../cosmic-panel
                ├── cosmic-notifications       -> ../cosmic-notifications
                ├── cosmic-app-library         -> ../cosmic-app-library
                ├── cosmic-launcher            -> ../cosmic-launcher
                ├── cosmic-workspaces          -> ../cosmic-workspaces
                ├── cosmic-osd                 -> ../cosmic-osd
                ├── cosmic-osk                 -> ../cosmic-osk
                ├── cosmic-bg                  -> ../cosmic-bg
                ├── cosmic-files-applet        -> ../cosmic-files-applet
                └── cosmic-idle                -> ../cosmic-idle
```

# SGLogin

DESC is part of SGLogin suite. Nor DESC, nor Dinit backend know anything about other SGLogin components. However, this implementation's services of KDE, Niri, Noctalia, Pipewire, expect SGLogin. It is made to use the explicit seat access:

```text
User
└── greetd
    │   Receives authority from seat-contextd
    │   Passes that authority down
    ▼
    Selected desktop entry
    └── Session service manager
        │
        ├─ with-device ─ new connection ───► Compositor
        ├── with-power ─ new connection  ──► Desktop shell
        │
        └── without-seat ── no authority  ───► Settings services

        with-device: creates a seat-deviced connection, starts a service, service inherits the connection
        with-power : creates a seat-powerd  connection, starts a service, service inherits the connection
        
        without-seat: drops authority, starts service without a connection
```

The only difference between normal and SGLogin-specific services is the usage of `with-device`, `with-power`, `without-seat` wrappers.
