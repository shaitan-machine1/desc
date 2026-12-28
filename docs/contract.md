# Desktop Environment Session Convention (DESC)

DESC is a convention for launching and ending a desktop login, not a service manager. Dinit is the reference backend. It supervises services; DESC does not specify a service graph or a restart policy.

## Login runtime and logout

The login provider supplies `SESSION_RUNTIME_DIR`: an absolute path to an existing directory private to one login, even for two logins of the same user. It may be reached through a symlink. The provider owns the directory's lifetime. A launcher does not create it or substitute the per-user `XDG_RUNTIME_DIR`.

The backend publishes `$SESSION_RUNTIME_DIR/terminate-session` before desktop clients start. On committed logout, the desktop invokes that executable without arguments. Absence permits native logout; a broken link or failed invocation is an error. A successful invocation means the request was handed off, not that shutdown was accepted or completed. The handler requests shutdown only for this login, never the shared user manager. Dinit publishes the endpoint as a symlink to its handler.

## Discovery

A picker looks for `/usr/lib/desc/<backend>/<desktop>/desktop.conf`. The two directory names form the selection ID. `desktop.conf` is UTF-8 with one `key=value` pair per line and no section header:

```ini
Name=Plasma (Dinit)
Description=Plasma Wayland session supervised by Dinit
```

The unlocalized `Name` is required and nonempty. `Description` is optional. `Name[locale]` and `Description[locale]` may override the label and description, with unlocalized fallbacks. There are no command, argument, environment or session-type fields. Display labels do not identify the desktop to applications or tell the login provider what type of session to create.

If the desktop has a `run`, check that it is executable and launch it with no arguments. Otherwise launch `/usr/lib/desc/<backend>/run <desktop>`. Both launches use the authenticated user's normal login flow. DESC does not require `/usr/share/wayland-sessions`. The reference integrations ship `.desktop` compatibility entries that point directly to their desktop launchers.

## Launcher and backend

`/usr/lib/desc/` contains shared helpers. `/usr/lib/desc/<backend>/` contains a backend's helpers, and `/usr/lib/desc/<backend>/<desktop>/` contains the corresponding desktop integration. The desktop's `run` configures its environment and resources, then execs the selected backend's `run <desktop>`. It picks the backend explicitly; there is no backend discovery at this stage.

An optional desktop `finish` takes no arguments and cleans up resources acquired by the launcher. A backend may provide a default `finish <desktop>` for desktops with no hook. The Dinit backend provides no default hook. The launcher owns cleanup until the backend exec succeeds; the backend then owns cleanup and arranges the selected hook, if any, after desktop services have stopped. A stage that fails before handing off cleanup cleans up what it already owns. `finish` does not request logout. Cleanup cannot be guaranteed after `SIGKILL`.
