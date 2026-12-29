# Who owns the session

The graphical login starts `tam-pane-session` from tam-twig. Its session
owner runs the compositor, coordinates the session environment and
services, and handles teardown. The desktop entry and session scripts
live in tam-twig under `src/desktop/session/`. UWSM is retired.

## Compositor boundary

- `tp_server_start` starts the backend registry, opens the native listener,
  sets `WAYLAND_DISPLAY`, starts IPC and then queues the startup event.
  Programs launched by a startup hook can reach both sockets.
- `tp.spawn` launches a program. `tp.capture` and `tp.lock` grant the
  corresponding protocol roles to the launched peer. See [access
  policy](protocols.md) and [launch frames](launch.md).
- The compositor handles VT switching and emergency quit in C.
  `SIGINT`, `SIGTERM` and **`SIGHUP` shut down the compositor**.
  Use `tam-pane msg reload` or `tp.dsp.reload()` to reload configuration.
- Session logout, environment publication and service restart belong to
  the session owner. Compositor shutdown cancels its own jobs and
  releases clients, devices and rendering resources.

## Historical alternatives

The following options document the earlier design discussion. The
session scripts above describe the running system.

### 1. `tam-pane` owns the session

- **`tam-pane` changes:** new primitives to export the environment to
  the user manager and D-Bus, to launch an app into a session scope,
  and to end the session on logout. The startup hook and `tp.capture`
  already cover autostart and portals.
- **Tamlinux changes:** replace `uwsm-app` in launchers and the menu,
  replace `uwsm finalize` in the session config, and replace
  `uwsm stop` in the logout command.
- **Proof:** a real login, then portal screenshots, a launched app in
  the expected scope, a shell service with the exported variables,
  logout, and a return to the text VT.
- **Retires:** UWSM and its app wrapper entirely.
- **Risk:** the largest change; it puts session policy in the
  compositor, and the VT and logout paths need real-hardware proof.

### 2. A systemd user target owns the session

- **`tam-pane` changes:** activate the target at startup and let
  systemd own app scopes. The environment still needs an explicit
  export from the session entry or a small helper.
- **Tamlinux changes:** ship the target, replace `uwsm-app` with
  `systemd-run --user --scope` helpers, replace `uwsm finalize` with
  the environment export, and make logout stop the target.
- **Proof:** the same real-login checks as option 1.
- **Retires:** UWSM, while keeping systemd's existing session scope.
- **Risk:** smaller than option 1, but the launch wrappers are spread
  across many Tamlinux commands.

### 3. UWSM stays temporarily

- **`tam-pane` changes:** none. Keep the startup-hook contract and
  `tp.capture` grant as they are.
- **Tamlinux changes:** none, beyond recording which UWSM behaviour
  must eventually be replaced.
- **Proof:** the current 0.7 desktop already exercises the contract
  on the fleet.
- **Retires:** nothing yet; UWSM stays as a declared dependency.
- **Risk:** the dependency remains until the replacements are proven.
