#!/usr/bin/env python3
"""Run packaged graphs on session-capable Dinit, private /tmp and bus, with fixture desktops.

Invocation: unshare --user --map-root-user --mount --net --propagation private \
    python3 test-graph.py STAGED_PACKAGE_ROOT DINIT_BIN_DIR WITHOUT_SEAT

Stage the six DESC package archives in the same *disposable* root (or use `make install DESTDIR=...`). Use
--keep-tmp to keep an explicit input directory visible in the private /tmp.
Requires Python dbus/GLib bindings, mount, and the real without-seat binary.
The fixture uses a socketpair, not a live broker, DRM/input, PAM, or power.
"""
import contextlib
import json
import os
import re
import shutil
import signal
import socket
import stat
import struct
import subprocess as sp
import sys
import tempfile
import time
from pathlib import Path


def actor(role):
    import dbus
    import dbus.service
    from dbus.mainloop.glib import DBusGMainLoop
    from gi.repository import GLib

    root = Path(os.environ['SESSION_RUNTIME_DIR'])
    assert os.environ['XDG_RUNTIME_DIR'] != str(root)
    assert os.environ['PIPEWIRE_RUNTIME_DIR'] == str(root)
    assert os.environ['PULSE_RUNTIME_PATH'] == str(root / 'pulse')
    assert 'PULSE_SERVER' not in os.environ and 'PIPEWIRE_REMOTE' not in os.environ
    assert 'SEAT_CONTEXTD_AUTHORITY_FD' not in os.environ
    assert not any(name.startswith('SGLOGIN_XLOCK_') for name in os.environ)
    cookie = os.environ.get('FIXTURE_AUTHORITY_ID')
    if cookie:
        for fd in Path('/proc/self/fd').iterdir():
            try:
                assert os.readlink(fd) != cookie, f'authority leaked to {role}'
            except FileNotFoundError:
                pass
    if role == 'kded':
        with (root / 'lazy-kded').open('a') as out:
            out.write(f'{os.getpid()}\n')
    if role == 'activation':
        assert 'NOTIFY_FD' not in os.environ, 'bus readiness marker leaked to activation'
        values = {k: os.environ.get(k) for k in ['DISPLAY', 'XWAYLAND_DISPLAY', 'WAYLAND_DISPLAY',
                                                'XAUTHORITY', 'DBUS_SESSION_BUS_ADDRESS', 'SESSION_RUNTIME_DIR',
                                                'XDG_RUNTIME_DIR', 'PIPEWIRE_RUNTIME_DIR', 'PULSE_RUNTIME_PATH',
                                                'XDG_CURRENT_DESKTOP', 'XDG_SESSION_DESKTOP', 'XDG_CONFIG_DIRS',
                                                'NIRI_SOCKET', 'KDE_FULL_SESSION', 'SESSION_MANAGER', 'ICEAUTHORITY',
                                                'DESKTOP_STARTUP_ID']}
        (root / 'activation.json').write_text(json.dumps(values))
    if role in ('niri', 'kwin'):
        assert os.environ['LIBSEAT_BACKEND'] == 'seatd'
        with socket.socket(fileno=int(os.environ['SEATD_FD'])) as seat:
            assert seat.recv(32) == b'fixture-seatd'
        args = sys.argv[3:]
        if role == 'niri':
            flags = ['--session', '--no-environment-import', '--wayland-socket', '--ipc-socket', '--x11-display']
            assert all(flag in args for flag in flags), args
            assert 'XAUTHORITY' not in os.environ and 'NIRI_END_SESSION' not in os.environ
            assert os.environ['DISPLAY'] in args and os.environ['WAYLAND_DISPLAY'] in args, args
            assert '--terminate-session' not in args
        else:
            flags = ['--libseat', '--drm', '--socket', '--xwayland', '--xwayland-display', '--xwayland-xauthority']
            assert all(flag in args for flag in flags), args
            for name in ('DISPLAY', 'XWAYLAND_DISPLAY', 'WAYLAND_DISPLAY', 'XAUTHORITY'):
                assert name not in os.environ
            assert os.environ['SESSION_MANAGER'].endswith(f':{root}/ksmserver.sock')
            assert os.environ['ICEAUTHORITY'] == str(root / 'ICEauthority')
            verify_x_handoff(root, args)
        assert 'DINIT_SOCKET_PATH' not in os.environ
        with (root / 'compositor-starts').open('a') as out:
            out.write(str(os.getpid()) + '\n')
        if (root / 'fail-compositor').exists():
            return 42
        fd = int(os.environ['NOTIFY_FD'])
        if (root / 'gate-readiness').exists():
            while (root / 'gate-readiness').exists():
                time.sleep(.05)
        os.write(fd, b'\n')
        os.close(fd)
    elif role == 'ksmserver':
        assert sys.argv[3:] == ['--ice-address', f'unix/{socket.gethostname()}:{root}/ksmserver.sock',
                                '--ice-authority', str(root / 'ICEauthority')]
        assert 'SESSION_MANAGER' not in os.environ and 'ICEAUTHORITY' not in os.environ
        with (root / 'ksmserver-starts').open('a') as out:
            out.write(f'{os.getpid()}\n')
    elif role in ('powerdevil', 'polkit'):
        with (root / f'{role}-starts').open('a') as out:
            out.write(f'{os.getpid()}\n')
    elif role == 'noctalia':
        return 19
    names = {'activation': ['org.sglogin.Fixture'], 'kded': ['org.kde.kded6'],
             'ksmserver': ['org.kde.ksmserver'],
             'plasmashell': ['org.kde.plasmashell', 'org.kde.ActivityManager']}
    if role in names:
        DBusGMainLoop(set_as_default=True)
        bus = dbus.SessionBus()
        if (root / 'wait-for-dinit-on-bus-loss').exists():
            # In the bus-loss case, let Dinit stop dependents. Otherwise the
            # fixture clients can race Dinit by exiting on disconnect first.
            bus.set_exit_on_disconnect(False)
        # Retain name objects through the dispatch loop.
        registered = [dbus.service.BusName(name, bus=bus, do_not_queue=True) for name in names[role]]
        assert len(registered) == len(names[role])
        GLib.MainLoop().run()
    else:
        signal.pause()
    return 0


def verify_x_handoff(root, args):
    def option(name):
        return args[args.index(name) + 1]

    display = int(option('--xwayland-display')[1:])
    setup = int(option('--xwayland-init-display')[1:])
    assert 99 <= setup <= 120 and setup != display
    public_lock, setup_lock = (Path(f'/tmp/.X{n}-lock') for n in (display, setup))
    parent = os.getppid()
    assert setup_lock.read_text() == f'{parent:10d}\n'
    assert public_lock.read_text() != setup_lock.read_text()
    assert not public_lock.samefile(setup_lock)
    assert option('--socket') == str(root / 'wayland')
    fds = [int(args[i + 1]) for i, arg in enumerate(args) if arg == '--xwayland-fd']
    fds.append(int(option('--xwayland-initfd')))
    names = []
    for fd in fds:
        with socket.socket(fileno=os.dup(fd)) as sock:
            assert sock.getsockopt(socket.SOL_SOCKET, socket.SO_ACCEPTCONN) == 1
            names.append(sock.getsockname())
    assert names == [f'/tmp/.X11-unix/X{display}', f'\0/tmp/.X11-unix/X{display}'.encode(),
                     f'\0/tmp/.X11-unix/X{setup}'.encode()], names
    file = Path(option('--xwayland-xauthority'))
    assert file == root / 'Xauthority' and stat.S_IMODE(file.stat().st_mode) == 0o600
    data = file.read_bytes()
    cookies = set()
    for family, expected_display in [(256, display), (65535, display), (256, setup), (65535, setup)]:
        assert struct.unpack_from('!H', data)[0] == family
        data = data[2:]
        fields = []
        for _ in range(4):
            size = struct.unpack_from('!H', data)[0]
            fields.append(data[2:2 + size])
            data = data[2 + size:]
        assert fields[1] == str(expected_display).encode()
        assert fields[2] == b'MIT-MAGIC-COOKIE-1' and len(fields[3]) == 16
        cookies.add(fields[3])
    assert not data and len(cookies) == 1
    with (root / 'kwin-setups').open('a') as out:
        out.write(f'{setup}\n')

    if (root / 'hold-x11').exists() and not (root / 'x11-holder').exists():
        # Model an Xwayland descendant still holding the abstract listener.
        # It gets no other listener, authority or readiness FD.
        holder = sp.Popen([sys.executable, '-c', 'import signal; signal.pause()'],
                          stdin=sp.DEVNULL, stdout=sp.DEVNULL, stderr=sp.DEVNULL,
                          pass_fds=(fds[1],), start_new_session=True)
        (root / 'x11-holder').write_text(str(holder.pid))


def wait_for(test, label, timeout=12):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if test():
            return
        time.sleep(.05)
    raise AssertionError(f'timed out waiting for {label}')


class Session:
    def __init__(self, root, env, desktop, sid, *, failure=False, gate=False, hold=False, bus_loss=False):
        self.desktop = desktop
        # Neither entry assumes Neosession's runtime basename convention.
        self.root = (root / 'login-alias' if (root / 'login-alias').is_symlink() else root) / f'login.{sid}'
        if sid == 1 and (root / 'logins').is_dir():
            target = root / 'logins/actual.first'
            target.mkdir(mode=0o700)
            self.root.symlink_to(target, target_is_directory=True)
        else:
            self.root.mkdir(mode=0o700)
        if failure:
            (self.root / 'fail-compositor').touch()
        if gate:
            (self.root / 'gate-readiness').touch()
        if hold:
            (self.root / 'hold-x11').touch()
        if bus_loss:
            (self.root / 'wait-for-dinit-on-bus-loss').touch()
        self.env = env | {'SESSION_RUNTIME_DIR': str(self.root)}
        self.socket = self.root / 'dinitctl'
        self.log = self.root / 'dinit.log'
        with socket.socketpair()[0] as authority, self.log.open('w') as output:
            self.env['SEAT_CONTEXTD_AUTHORITY_FD'] = str(authority.fileno())
            self.env['FIXTURE_AUTHORITY_ID'] = os.readlink(f'/proc/self/fd/{authority.fileno()}')
            self.proc = sp.Popen([root / 'usr/lib/desc/dinit' / desktop / 'run'], env=self.env,
                                 stdin=sp.DEVNULL, stdout=output, stderr=sp.STDOUT,
                                 pass_fds=(authority.fileno(),))

    def ctl(self, *command, check=True):
        return sp.run(['dinitctl', '--session', *command],
                      env=self.env, capture_output=True, text=True, timeout=12, check=check)

    def alive(self):
        assert self.proc.poll() is None, self.log.read_text()

    def display(self):
        locks = list(Path('/tmp').glob('.X*-lock'))
        owned = [lock for lock in locks if int(lock.name[2:-5]) <= 120
                 and lock.read_text().strip() == str(self.proc.pid)]
        assert len(owned) == 1, (owned, self.log.read_text())
        return owned[0]

    def ready(self):
        self.alive()
        return self.ctl('is-started', 'desktop-ready', check=False).returncode == 0

    def end(self):
        sp.run([self.root / 'terminate-session'], env=self.env, stdout=sp.DEVNULL, check=True, timeout=12)
        self.proc.wait(timeout=12)

    def stop_holder(self):
        holder = self.root / 'x11-holder'
        if holder.exists():
            with contextlib.suppress(ProcessLookupError):
                os.kill(int(holder.read_text()), signal.SIGKILL)
            holder.unlink()

    def cleanup(self):
        self.stop_holder()
        if self.proc.poll() is None:
            try:
                self.end()
            except (OSError, sp.SubprocessError):
                self.proc.terminate()
                self.proc.wait(timeout=12)


def verify_staged_layout(source):
    backend = source / 'usr/lib/desc/dinit'
    assert (backend / 'desktop-boot').is_file() and (backend / 'user-boot').is_file()
    assert os.access(backend / 'terminate-session', os.X_OK)
    for desktop in ('niri', 'plasma'):
        base = backend / desktop
        assert (base / 'desktop.conf').read_text().startswith('Name=')
        entry = source / f'usr/share/wayland-sessions/{desktop}-desc.desktop'
        assert f'Exec=/usr/lib/desc/dinit/{desktop}/run' in entry.read_text().splitlines()
        services = base / 'services'
        assert (services / 'desktop-boot').readlink() == Path('../../desktop-boot')
        definitions = {p.name for p in services.iterdir() if p.is_file() and not p.is_symlink()}
        assert 'dbus' in definitions and 'private-bus' not in definitions
        links = {p.name: p.readlink() for p in (services / 'boot.d').iterdir()}
        assert links == {name: Path('..', name) for name in definitions}, links


def staged_files(source, root):
    # Rewrite only regular service files. The fixture install provides the
    # same selection symlinks and separate, test-prefix executables.
    for directory in ('usr/lib/desc/dinit/niri/services', 'usr/lib/desc/dinit/plasma/services',
                      'usr/lib/dinit.d/session'):
        for path in (source / directory).rglob('*'):
            if path.is_symlink() or not path.is_file():
                continue
            file = root / path.relative_to(source)
            file.parent.mkdir(parents=True, exist_ok=True)
            yield file, path.read_text().replace('/usr/lib/desc/', f'{root}/usr/lib/desc/')


def compile_fixture(root):
    source = Path(__file__).resolve().parents[1]
    cppflags = f'-DDESC_PREFIX=\\"{root}\\" -DDESC_BIN=\\"{root}/executables/\\"'
    sp.run(['make', '-C', source, f'BUILD_DIR={root}/build', f'DESTDIR={root}', 'install'],
           env=os.environ | {'CPPFLAGS': cppflags}, check=True, timeout=90)


def stage(source, root, dinit, without):
    fake = root / 'executables'
    fake.mkdir()
    actor_cmd = f'{sys.executable} {Path(__file__).resolve()} --actor'
    for exe, role in [('niri', 'niri'), ('kwin_wayland', 'kwin'), ('ksmserver', 'ksmserver'),
                      ('kded6', 'kded'), ('plasmashell', 'plasmashell'), ('noctalia', 'noctalia'),
                      ('pipewire', 'pipewire'), ('wireplumber', 'wireplumber'), ('pipewire-pulse', 'pulse'),
                      ('org_kde_powerdevil', 'powerdevil'), ('polkit-kde-authentication-agent-1', 'polkit')]:
        path = fake / exe
        path.write_text(f'#!/bin/sh\nexec {actor_cmd} {role} "$@"\n')
        path.chmod(0o755)
    path = fake / 'with-device'
    path.write_text(f'''#!{sys.executable}
import os, socket, stat, sys
assert sys.argv[1] == '--'
assert stat.S_ISFIFO(os.fstat(int(os.environ['NOTIFY_FD'])).st_mode)
assert stat.S_ISSOCK(os.fstat(int(os.environ['SEAT_CONTEXTD_AUTHORITY_FD'])).st_mode)
stream, peer = socket.socketpair()
peer.sendall(b'fixture-seatd')
peer.close()
stream.set_inheritable(True)
os.environ.update(LIBSEAT_BACKEND='seatd', SEATD_FD=str(stream.fileno()))
os.execv({str(without)!r}, [{str(without)!r}, '--', *sys.argv[2:]])
''')
    path.chmod(0o755)
    (fake / 'dinit').symlink_to(dinit / 'dinit')
    (fake / 'dinitctl').symlink_to(dinit / 'dinitctl')
    (fake / 'dbus-daemon').symlink_to('/usr/bin/dbus-daemon')
    compile_fixture(root)
    probe = fake / 'check-home'
    probe.write_text('''#!/usr/bin/bash
set -eu
[[ . -ef $HOME ]] || { printf '%s started in %s, not %s\\n' "$1" "$PWD" "$HOME" >&2; exit 78; }
: > "$SESSION_RUNTIME_DIR/$1"
shift
exec "$@"
''')
    probe.chmod(0o755)
    for file, text in staged_files(source, root):
        # Probe the service cwd before the command can change it. Include
        # scripted stop commands and optional services, but not Plasma.
        relative = file.relative_to(root)
        if 'niri' in relative.parts or 'dinit.d' in relative.parts:
            text = re.sub(r'^(command|stop-command) = ',
                          lambda match: f'{match[0]}{probe} cwd-{file.name}-{match[1]} ',
                          text, flags=re.M)
        text = text.replace('/usr/bin/without-seat', str(without))
        for exe in fake.iterdir():
            for prefix in ('/usr/bin', '/usr/lib'):
                # Replace only test service commands.
                text = re.sub(rf'{prefix}/{re.escape(exe.name)}(?=[\s\x22\x27])', str(exe), text)
        file.write_text(text)
    config = root / 'data/dbus-1/services'
    config.mkdir(parents=True)
    for name, role in [('org.sglogin.Fixture', 'activation'), ('org.kde.kded6', 'kded')]:
        (config / f'{name}.service').write_text(f'[D-BUS Service]\nName={name}\nExec={actor_cmd} {role}\n')


def verify_activation(session, lock):
    address = f'unix:path={session.root}/bus'
    sp.run(['dbus-send', f'--bus={address}', '--print-reply', '--reply-timeout=5000',
            '--dest=org.sglogin.Fixture', '/', 'org.freedesktop.DBus.Peer.Ping'],
           check=True, stdout=sp.DEVNULL, timeout=7)
    values = json.loads((session.root / 'activation.json').read_text())
    display = ':' + lock.name[2:-5]
    assert values['DBUS_SESSION_BUS_ADDRESS'].split(',guid=')[0] == address, values
    plasma = session.desktop == 'plasma'
    desktop = 'KDE' if plasma else 'niri'
    config_dirs = session.env['XDG_CONFIG_DIRS']
    if plasma:
        config_dirs = f"{session.env['XDG_CONFIG_HOME']}/kdedefaults:{config_dirs}"
    assert {k: v for k, v in values.items() if k != 'DBUS_SESSION_BUS_ADDRESS'} == {
        'DISPLAY': display, 'XWAYLAND_DISPLAY': display, 'WAYLAND_DISPLAY': str(session.root / 'wayland'),
        'XAUTHORITY': str(session.root / 'Xauthority') if plasma else None, 'SESSION_RUNTIME_DIR': str(session.root),
        'XDG_RUNTIME_DIR': session.env['XDG_RUNTIME_DIR'],
        'PIPEWIRE_RUNTIME_DIR': str(session.root), 'PULSE_RUNTIME_PATH': str(session.root / 'pulse'),
        'XDG_CURRENT_DESKTOP': desktop, 'XDG_SESSION_DESKTOP': desktop, 'XDG_CONFIG_DIRS': config_dirs,
        'NIRI_SOCKET': None if plasma else str(session.root / 'niri.sock'),
        'KDE_FULL_SESSION': 'true' if plasma else None,
        'SESSION_MANAGER': f'unix/{socket.gethostname()}:{session.root}/ksmserver.sock' if plasma else None,
        'ICEAUTHORITY': str(session.root / 'ICEauthority') if plasma else None,
        'DESKTOP_STARTUP_ID': session.env['DESKTOP_STARTUP_ID']}, values


def check_direct_backend(root, dinit, env):
    # A desktop that needs no launcher or finish can use the backend directly.
    # In particular, its bus need not depend on X11 or be named 'bus'.
    backend = root / 'usr/lib/desc/dinit'
    desktop = backend / 'direct'
    services = desktop / 'services'
    (services / 'boot.d').mkdir(parents=True)
    (desktop / 'desktop.conf').write_text('Name=Direct\n')
    (services / 'desktop-boot').symlink_to('../../desktop-boot')
    shutil.copyfile(backend / 'niri/services/dbus', services / 'dbus')
    (services / 'boot.d/dbus').symlink_to('../dbus')
    runtime = root / 'direct-runtime'
    runtime.mkdir(mode=0o700)
    address = f'unix:path={runtime}/custom-bus'
    env = env | {'SESSION_RUNTIME_DIR': str(runtime), 'DBUS_SESSION_BUS_ADDRESS': address}
    for key in ('DISPLAY', 'XWAYLAND_DISPLAY', 'WAYLAND_DISPLAY'):
        env.pop(key, None)
    helper = runtime / 'terminate-session'
    log = runtime / 'dinit.log'
    with log.open('w') as output, sp.Popen([backend / 'run', 'direct'], env=env,
                                          stdout=output, stderr=sp.STDOUT) as proc:
        try:
            def bus_ready():
                assert proc.poll() is None, log.read_text()
                return sp.run([dinit / 'dinitctl', '--session', 'is-started', 'dbus'], env=env,
                              capture_output=True, timeout=5).returncode == 0

            wait_for(bus_ready, 'direct backend D-Bus readiness')
            sp.run(['dbus-send', f'--bus={address}', '--dest=org.freedesktop.DBus', '--print-reply',
                    '/org/freedesktop/DBus', 'org.freedesktop.DBus.GetId'],
                   check=True, stdout=sp.DEVNULL, timeout=5)
            assert helper.readlink() == backend / 'terminate-session'
            sp.run([helper], env=env, check=True, timeout=5)
            assert proc.wait(timeout=5) == 0, log.read_text()
            assert not (runtime / 'dinitctl').exists() and '--on-exit' not in log.read_text()
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=5)


def check_graphs(root, dinit, source, without):
    verify_staged_layout(source)
    stage(source, root, dinit, without)
    (root / 'home').mkdir(mode=0o700)
    (root / 'logins').mkdir(mode=0o700)
    (root / 'login-alias').symlink_to(root / 'logins', target_is_directory=True)
    shared = root / 'shared'
    shared.mkdir(mode=0o700)
    (shared / 'user-service').write_text('type = internal\n')
    env = {'PATH': f'{dinit}:{os.environ["PATH"]}', 'LANG': 'C.UTF-8', 'HOME': str(root / 'home'),
           'XDG_RUNTIME_DIR': str(shared), 'XDG_CONFIG_HOME': str(root / 'config'),
           'XDG_DATA_DIRS': str(root / 'data'), 'XDG_CONFIG_DIRS': str(root / 'config-defaults'),
           'DBUS_SYSTEM_BUS_ADDRESS': f'unix:path={root}/nonexistent-system-bus',
           'DESKTOP_STARTUP_ID': 'fixture-startup-id', 'DISPLAY': ':8', 'WAYLAND_DISPLAY': 'stale',
           'XDG_CURRENT_DESKTOP': 'stale', 'XDG_SESSION_DESKTOP': 'stale', 'HOSTNAME': 'stale'}
    check_direct_backend(root, dinit, env)
    manager = sp.Popen([dinit / 'dinit', '--user', '--services-dir', shared, 'user-service'], env=env)

    def user_status():
        return sp.run([dinit / 'dinitctl', '--user', 'is-started', 'user-service'], env=env,
                      capture_output=True, timeout=5).returncode == 0

    sessions = []

    def start(desktop, *, overrides=None, **kw):
        session = Session(root, env | (overrides or {}), desktop, len(sessions) + 1, **kw)
        sessions.append(session)
        return session

    foreign_lock = Path('/tmp/.X99-lock')
    foreign_lock.write_text('unrelated X lock\n')
    unrelated = (socket.socket(socket.AF_UNIX), socket.socket(socket.AF_UNIX))
    unrelated[0].bind('/tmp/.X11-unix/X100')
    unrelated[1].bind('\0/tmp/.X11-unix/X101')
    for endpoint in unrelated:
        endpoint.listen()
    try:
        wait_for(user_status, 'per-user manager')
        # Hit the 108-byte limit at a socket below the runtime, not at the directory itself.
        sid_length = 108 - len(os.fsencode(root / 'login-alias' / 'login.')) - len('/pipewire-0-manager')
        for desktop in ('niri', 'plasma'):
            long_path = Session(root, env, desktop, desktop[0] * sid_length)
            sessions.append(long_path)
            assert long_path.proc.wait(timeout=5) == 1 and 'Unix socket path too long' in long_path.log.read_text()
            assert not (long_path.root / 'pulse').exists()
        assert list(Path('/tmp').glob('.X*-lock')) == [foreign_lock]

        a = start('niri', gate=True)
        wait_for(lambda: (a.root / 'compositor-starts').exists(), 'initial compositor exec')
        assert not a.ready(), a.log.read_text()
        (a.root / 'gate-readiness').unlink()
        wait_for(a.ready, 'initial compositor readiness')
        lock_a = a.display()
        assert lock_a.name == '.X102-lock' and stat.S_IMODE(lock_a.stat().st_mode) == 0o444
        verify_activation(a, lock_a)
        a.ctl('enable', 'wireplumber')
        a.ctl('enable', 'pipewire-pulse')
        a.ctl('enable', 'noctalia', check=False)
        for service in ('niri', 'dbus', 'noctalia', 'pipewire', 'pipewire-pulse', 'wireplumber'):
            marker = a.root / f'cwd-{service}-command'
            wait_for(marker.exists, f'{service} starting in HOME')
        assert a.ready(), a.log.read_text()
        b = start('niri')
        wait_for(b.ready, 'second compositor readiness')
        lock_b = b.display()
        assert lock_b != lock_a
        verify_activation(b, lock_b)
        wait_for(lambda: b.ctl('is-started', 'wireplumber', check=False).returncode == 0,
                 'persisted optional audio selection')
        c = start('niri', failure=True)
        c.proc.wait(timeout=12)
        assert '[FAILED] niri' in c.log.read_text(), c.log.read_text()
        assert a.ready() and b.ready() and user_status()
        assert set(Path('/tmp').glob('.X*-lock')) == {foreign_lock, lock_a, lock_b}
        a.end()
        assert user_status() and not a.socket.exists()
        assert not lock_a.exists() and lock_b.exists() and b.ready()
        b.ctl('disable', 'wireplumber')
        b.ctl('enable', 'wireplumber')
        b.ctl('stop', '--force', '--no-wait', 'niri')
        b.proc.wait(timeout=12)
        assert not lock_b.exists(), b.log.read_text()
        assert list(Path('/tmp').glob('.X*-lock')) == [foreign_lock]

        recovering = start('niri')
        wait_for(recovering.ready, 'Niri before compositor crash')
        crash_lock = recovering.display()
        starts = recovering.root / 'compositor-starts'
        recovering.ctl('signal', 'KILL', 'niri')
        wait_for(lambda: len(starts.read_text().splitlines()) == 2 and recovering.ready(), 'Niri recovery')
        assert recovering.display() == crash_lock and user_status()
        recovering.end()
        assert not crash_lock.exists(), recovering.log.read_text()

        # The desktop entry still owns cleanup if it cannot exec the adapter.
        niri_launcher = root / 'usr/lib/desc/dinit/run'
        mode = stat.S_IMODE(niri_launcher.stat().st_mode)
        niri_launcher.chmod(0o644)
        try:
            failed_handoff = start('niri')
            assert failed_handoff.proc.wait(timeout=12) == 126, failed_handoff.log.read_text()
            assert not failed_handoff.socket.exists()
            assert list(Path('/tmp').glob('.X*-lock')) == [foreign_lock]
        finally:
            niri_launcher.chmod(mode)

        # The adapter owns cleanup if the manager cannot be executed.
        manager_path = root / 'executables/dinit'
        manager_path.unlink()
        try:
            failed_reservation = start('plasma')
            assert failed_reservation.proc.wait(timeout=12) == 127, failed_reservation.log.read_text()
            assert not failed_reservation.socket.exists()
            assert list(Path('/tmp').glob('.X*-lock')) == [foreign_lock]
            assert not list(Path('/tmp').glob('.sglogin-xlock.*'))
        finally:
            manager_path.symlink_to(dinit / 'dinit')

        user = Path(env['XDG_CONFIG_HOME']) / 'dinit.d/desc/niri'
        (user / 'niri').write_text('type = internal\n')
        shadowed = start('niri')
        assert shadowed.proc.wait(timeout=5) == 1 and 'ambiguous definition: niri' in shadowed.log.read_text()
        assert list(Path('/tmp').glob('.X*-lock')) == [foreign_lock]
        (user / 'niri').unlink()

        # A compositor exec failure must release both reservations and leave no sockets.
        kwin = root / 'executables/kwin_wayland'
        mode = stat.S_IMODE(kwin.stat().st_mode)
        kwin.chmod(0o644)
        try:
            failed_kwin = start('plasma')
            failed_kwin.proc.wait(timeout=12)
            assert 'Permission denied' in (failed_kwin.root / 'kwin.log').read_text()
            assert '[FAILED] kwin' in failed_kwin.log.read_text(), failed_kwin.log.read_text()
            assert set(Path('/tmp').glob('.X*-lock')) == {foreign_lock}
            assert not (failed_kwin.root / 'Xauthority').exists()
            assert set(Path('/tmp/.X11-unix').iterdir()) == {Path('/tmp/.X11-unix/X100')}
        finally:
            kwin.chmod(mode)

        p = start('plasma', gate=True)
        wait_for(lambda: (p.root / 'compositor-starts').exists(), 'Plasma compositor exec')
        assert not p.ready(), p.log.read_text()
        (p.root / 'gate-readiness').unlink()
        wait_for(p.ready, 'Plasma core readiness')
        assert not (p.root / 'lazy-kded').exists()
        for _ in range(2):
            sp.run(['dbus-send', f'--bus=unix:path={p.root}/bus', '--print-reply',
                    '--reply-timeout=8000', '--dest=org.kde.kded6', '/',
                    'org.freedesktop.DBus.Peer.Ping'], stdout=sp.DEVNULL, check=True, timeout=10)
        assert len((p.root / 'lazy-kded').read_text().splitlines()) == 1
        lock_p = p.display()
        verify_activation(p, lock_p)
        bus_stat = (p.root / 'bus').stat()
        starts = p.root / 'compositor-starts'
        setups = p.root / 'kwin-setups'
        first_setup = Path(f'/tmp/.X{setups.read_text().strip()}-lock')
        public_inode = lock_p.stat().st_ino
        with first_setup.open() as old_setup:
            # Kill KWin itself, not its Dinit-managed cleanup wrapper.
            os.kill(int(starts.read_text().strip()), signal.SIGKILL)
            wait_for(lambda: len(starts.read_text().splitlines()) >= 2 and p.ready(), 'Plasma core recovery')
            assert os.fstat(old_setup.fileno()).st_nlink == 0
        assert p.display() == lock_p and lock_p.stat().st_ino == public_inode
        assert (p.root / 'bus').stat().st_ino == bus_stat.st_ino
        for name in ('polkit', 'powerdevil'):
            wait_for(lambda: len((p.root / f'{name}-starts').read_text().splitlines()) >= 2, f'{name} relaunched')
        ksm_starts = p.root / 'ksmserver-starts'
        count = len(ksm_starts.read_text().splitlines())
        p.ctl('signal', 'KILL', 'ksmserver')
        wait_for(lambda: len(ksm_starts.read_text().splitlines()) > count and p.ready(), 'KSMServer crash recovery')
        p.end()
        services = root / 'usr/lib/desc/dinit/plasma/services'
        offline_dirs = (services, root / 'usr/lib/dinit.d/session', user.parent / 'plasma')
        offline = [dinit / 'dinitctl', '--user', '--offline']
        for directory in offline_dirs:
            offline.extend(['--services-dir', directory])
        sp.run([*offline, 'enable', 'wireplumber'], env=env, check=True, timeout=7)
        assert (user.parent / 'plasma/boot.d/wireplumber').is_symlink()
        assert (user / 'boot.d/wireplumber').is_symlink() and user_status()
        sp.run([*offline, 'disable', 'wireplumber'], env=env, check=True, timeout=7)
        assert not (user.parent / 'plasma/boot.d/wireplumber').is_symlink()
        assert (user / 'boot.d/wireplumber').is_symlink() and user_status()
        assert not lock_p.exists(), p.log.read_text()
        num = int(lock_p.name[2:-5])
        assert not Path(f'/tmp/.X11-unix/X{num}').exists()
        assert not (p.root / 'Xauthority').exists()
        assert set(Path('/tmp').glob('.X*-lock')) == {foreign_lock}

        # A SIGKILL cannot run the hook. Stop the fixture service children first
        # so no orphan survives the disposable fixture; freeze the manager while
        # killing its graph and prove it never gets a chance to run the hook.
        survivor = start('niri')
        victim = start('niri')
        wait_for(survivor.ready, 'surviving login')
        wait_for(victim.ready, 'login before Dinit kill')
        abandoned = victim.display()
        child_pids = Path(f'/proc/{victim.proc.pid}/task/{victim.proc.pid}/children')
        victim.proc.send_signal(signal.SIGSTOP)
        try:
            for child in child_pids.read_text().split():
                with contextlib.suppress(ProcessLookupError):
                    os.kill(int(child), signal.SIGKILL)
        finally:
            victim.proc.kill()
            victim.proc.wait(timeout=12)
        assert abandoned.exists() and victim.socket.is_socket()
        assert survivor.ready() and user_status()
        abandoned.unlink()  # fixture owns the isolated leftover
        survivor.end()

        collision = start('plasma', hold=True)
        wait_for(collision.ready, 'ready before abstract collision')
        collision_lock = collision.display()
        collision_num = int(collision_lock.name[2:-5])
        assert (collision.root / 'x11-holder').exists()
        os.kill(int((collision.root / 'compositor-starts').read_text().strip()), signal.SIGKILL)
        collision.proc.wait(timeout=12)
        kwin_log = (collision.root / 'kwin.log').read_text()
        assert 'Address already in use' in kwin_log, kwin_log
        assert '[FAILED] kwin' in collision.log.read_text()
        assert set(Path('/tmp').glob('.X*-lock')) == {foreign_lock, collision_lock}
        assert not Path(f'/tmp/.X11-unix/X{collision_num}').exists()
        collision.stop_holder()
        sp.run([root / 'usr/lib/desc/xdisplay', 'release', f':{collision_num}'], check=True, timeout=4)
        assert not collision_lock.exists()
        with socket.socket(socket.AF_UNIX) as check_bus:
            assert check_bus.connect_ex(str(collision.root / 'bus')) != 0
        lost_bus = start('plasma', bus_loss=True)
        wait_for(lost_bus.ready, 'desktop before bus loss')
        bus_lock = lost_bus.display()
        address = f'unix:path={lost_bus.root}/bus'
        def bus_id():
            return sp.run(['dbus-send', f'--bus={address}', '--print-reply', '--reply-timeout=600',
                           '--dest=org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus.GetId'],
                          text=True, capture_output=True, timeout=2).stdout.partition('string ')[2].strip()
        old_id = bus_id()
        assert old_id
        lost_bus.ctl('signal', 'KILL', 'dbus')

        def bus_loss_completed():
            if lost_bus.proc.poll() is not None:
                return not bus_lock.exists()
            replacement = bus_id()
            return replacement and replacement != old_id and lost_bus.ready()

        wait_for(bus_loss_completed, 'session ended or recovered on a fresh private bus')
        assert foreign_lock.read_text() == 'unrelated X lock\n'
        assert Path('/tmp/.X11-unix/X100').is_socket()
        for address in ('/tmp/.X11-unix/X100', '\0/tmp/.X11-unix/X101'):
            with socket.socket(socket.AF_UNIX) as client:
                client.connect(address)
    except BaseException:
        for session in sessions:
            print(session.log.read_text(), file=sys.stderr)
            kwin_log = session.root / 'kwin.log'
            if kwin_log.is_file():
                print(kwin_log.read_text(), file=sys.stderr)
            if session.proc.poll() is None and session.socket.exists():
                print(session.ctl('list', check=False).stdout, file=sys.stderr)
        raise
    finally:
        for session in reversed(sessions):
            session.cleanup()
        for endpoint in unrelated:
            endpoint.close()
        manager.terminate()
        manager.wait(timeout=10)


@contextlib.contextmanager
def private_tmp(keep):
    # Save descriptors before mounting the private tmpfs. Only explicitly
    # selected scratch directories are made visible in the test namespace.
    # In particular, never expose host X11 sockets or locks.
    with contextlib.ExitStack() as resources:
        inputs = {}
        for path in keep:
            path = path.resolve(strict=True)
            assert path.parent == Path('/tmp') and not path.name.startswith('.'), path
            if path in inputs:
                continue
            fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
            resources.callback(os.close, fd)
            inputs[path] = fd
        sp.run(['mount', '-t', 'tmpfs', '-o', 'mode=1777,size=256m', 'tmpfs', '/tmp'], check=True)
        resources.callback(sp.run, ['umount', '/tmp'], check=True)
        for path, fd in inputs.items():
            path.mkdir()
            sp.run(['mount', '--no-canonicalize', '--bind', f'/proc/self/fd/{fd}', path],
                   pass_fds=(fd,), check=True)
            resources.callback(sp.run, ['umount', path], check=True)
        Path('/tmp/.X11-unix').mkdir()
        Path('/tmp/.X11-unix').chmod(0o1777)
        yield


def main():
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('source', 'dinit', 'without'):
        parser.add_argument(name, type=lambda p: Path(p).resolve(strict=True))
    parser.add_argument('--keep-tmp', action='append', type=Path, default=[],
                        help='direct child directory of /tmp to retain as test input (repeatable)')
    args = parser.parse_args()
    # Refuse to obscure host /tmp without a distinct mount+network namespace.
    # The documented unshare invocation supplies this; the PID 1 namespace's
    # descriptors are intentionally not touched (and may be unreadable).
    uid_map = Path('/proc/self/uid_map').read_text().split()
    assert os.getuid() == 0 and len(uid_map) == 3 and uid_map[0] == '0' and int(uid_map[1]) > 0 and uid_map[2] == '1'
    assert {name for _, name in socket.if_nameindex()} == {'lo'}, 'unshare the network namespace first'
    with private_tmp(args.keep_tmp), tempfile.TemporaryDirectory(prefix='desc-', dir='/tmp') as work:
        check_graphs(Path(work), args.dinit, args.source, args.without)
    print('Private Dinit graphs, activation, reservation, failure and recovery passed')


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--actor':
        sys.exit(actor(sys.argv[2]))
    main()
