# Who owns the session

**Status:** open decision. This document describes the contract and the
choices; it does not make the choice.

`tam-pane` is a compositor. A login also needs a session owner: something
that sets the environment, starts the shell and portals, gives launched
apps the same environment, and tears it all down at logout. Tamlinux
currently uses UWSM for that. The owner could stay UWSM, move to a
systemd user target, or move into `tam-pane` itself.

## What `tam-pane` provides today

- A `startup` hook that fires once, after the Wayland and IPC sockets
  are up. Tamlinux uses it for autostart, `uwsm finalize`, and the
  portal grant.
- `tp.spawn`, which starts a program as a child with `WAYLAND_SOCKET`.
  It does not create a systemd scope or export variables to the user
  manager.
- `tp.capture`, which starts one authorized client with the raw capture
  globals. Tamlinux uses it for `xdg-desktop-portal-wlr`.
- `tp.lock`, which grants `ext-session-lock-v1` to one client
  (`tam-hide`).
- Reserved VT-switch and emergency-quit chords in C, when `tam-pane`
  runs on the hardware session. The VT half is still unproven on real
  hardware (`bugs/B5-no-vt-switch-or-lua-independent-quit.md`).
- IPC queries and dispatchers for windows, tags, monitors and focus.
  There is no session-environment query or logout dispatcher.
- `SIGHUP` reloads the config. It does not end a session.

## What an owner provides

- Environment for the user's systemd manager and D-Bus activation, so
  the shell service and spawned apps see `WAYLAND_DISPLAY`,
  `TAM_PANE_SOCKET` and the desktop variables.
- Session scope for launched apps, so they stay in the graphical
  session and survive the launcher exiting.
- Session activation for portals and user services.
- A logout path that stops the session, not just the compositor.
- A way to leave the session and return to a text VT.

The current Tamlinux wiring does this with `uwsm start` in the display
manager entry, `uwsm-env` for the variables, `uwsm finalize` from the
Lua startup hook, `uwsm-app` around app launches, and `uwsm stop` for
logout.

## The three options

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

## Recommendation, not a decision

Take option 3 now and prepare option 2. Swapping the owner means
changing `uwsm-app` in 26 Tamlinux files, plus the environment and
logout paths; that is a Tamlinux-wide command change, not a compositor
patch. Keep the session on UWSM until the app-scope, environment and
logout replacements have been proved on a test host. When implementing
option 2, keep `tam-pane`'s side narrow: activate a target from the
startup hook and leave app scopes and logout to systemd and small
Tamlinux helpers. That keeps a later move to option 1 from requiring a
rewrite.

## Open points

- Which of the three owners Fred chooses.
- Whether `tam-pane` should ever own app scopes, or only advertise a
  session to systemd.
- Whether VT handoff belongs in session ownership or stays a
  compositor primitive (`bugs/B5-no-vt-switch-or-lua-independent-quit.md`).
