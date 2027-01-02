# Wayland protocols

Every Wayland global `tam-pane` advertises must be listed here with its
reason and its classification (`unprivileged` or `privileged`), and must
be classified in `src/security_policy.c`. Unclassified globals fail closed
(treated as privileged), and `tests/ih_run_shell.c` fails if the
compositor advertises any unclassified global.

Whenever a new global lands — including any capture-source companion
(`ext_*_image_capture_source_manager_v1`) or replacement clipboard
protocol (`ext_data_control_manager_v1`) — add its explicit
classification here and in `src/security_policy.c` in the same commit.

## Native wire tables (0.8.1)

The XML inventory tracks the extensions needed by the 0.8.2–0.8.12
ports. The eight existing extensions under `protocols/` retain their
provenance and versions. The 19 additions are verbatim XML from
wayland-protocols 1.49 with their original notices. The inventory was
checked against wlroots 0.20.2 (`d7835334`), especially its
`protocol/meson.build` mappings and the interface versions used by
its protocol implementations.

| Port | Table source |
| --- | --- |
| 0.8.2, server core | libtam's `wayland.xml` (including `wl_fixes`) and local `security-context-v1.xml` |
| 0.8.3, buffers and surfaces | Core tables, libtam's viewporter and fractional-scale tables, and local `linux-dmabuf-v1.xml` and `presentation-time.xml` |
| 0.8.4, output and seat | Core tables and local xdg-output, cursor-shape, and tablet-v2 XML |
| 0.8.5–0.8.6, window and layer shell | libtam's xdg-shell tables and local xdg-decoration, xdg-activation, and wlr-layer-shell XML |
| 0.8.7–0.8.9, clipboard, desktop shell, and lock | Core tables and local primary-selection, wlr/ext-data-control, wlr-foreign-toplevel-management, ext-foreign-toplevel-list, ext-workspace, ext-session-lock, ext-idle-notify, idle-inhibit, and keyboard-shortcuts-inhibit XML |
| 0.8.10–0.8.12, output control, capture, and IME | Local wlr-output-management, wlr-output-power-management, wlr-gamma-control, wlr-screencopy, ext-image-capture-source, ext-image-copy-capture, text-input-v3, and input-method-v2 XML |

libtam-wire owns the shared core and the three extensions already used by
the nested client: xdg-shell, viewporter, and fractional scale. Each other
XML has a generated C/header pair in `src/wire/` and
`include/tam-pane/wire/`. Cross-protocol references use the canonical
descriptor of their target. For example, layer-shell refers to libtam's
`xdg_popup`, cursor-shape refers to `zwp_tablet_tool_v2`, and capture
sessions refer to the image source and foreign-toplevel handle types.
Tablet-v2 supplies a type dependency. The roadmap retires legacy
`wl_drm` and defers native syncobj support unless a client requires it.

An interface's XML version describes the message table ceiling.
The compositor advertises the version its handlers implement. In
particular, layer-shell stays at v4, and a table for a capture companion
does not enable its global. The tables describe wire messages. Object
lifetime, enum and state validation, and global-access checks belong in
the protocol handlers and registry. Consult wlroots and the XML when
porting lifecycle behavior such as the foreign-toplevel manager's
`finished` event.

`make regen-protocols` uses libtam's scanner and repo-relative XML paths.
`make check-protocols` verifies the checked-in files, links every
descriptor, and compares extension names, versions, opcode order,
signatures, and typed arguments to `wayland-scanner` output. Transitional
scanner rules for the local extensions use the same pinned XML. Ordinary
compositor builds use the existing runtime handlers.

The const tables let libtam-wire look up messages by opcode without
loading or parsing XML at runtime. 0.8.1 exercises these tables in the
parity test. When the native server runs compositor workloads, compare
its CPU time and frame latency with the wlroots-backed 0.7.59 baseline
on the same hardware, with the same outputs, renderer, and clients.

## Native server core (0.8.2)

The native display, registry, `wl_fixes`, and security-context server use
the tables above. Both servers share the global classification and role
rules. See [wire-server.md](wire-server.md) for resource lifetimes, access
checks, and how to run the interop suite.

## Native surfaces and buffers (0.8.3)

The native surface group handles SHM, DMA-BUF, surfaces, subsurfaces,
viewporter, fractional scale, and presentation on libtam-wire.
[Surface and buffer architecture](wire-surfaces.md) describes commit,
storage, and feedback lifetimes.

## Native output and seat (0.8.4)

Outputs, xdg-output, pointer, keyboard, and cursor shapes use the native
display resources. See [wire-output-seat.md](wire-output-seat.md) for
event ordering, surface membership, and the host interface.

## Native window shell (0.8.5)

Xdg-shell, decoration, and activation run over the native display.
See [wire-window-shell.md](wire-window-shell.md) for the configure
transaction, popup placement, and activation policy.

## Native layer shell (0.8.6)

Layer-shell v4 runs over the native display. See
[wire-layer-shell.md](wire-layer-shell.md) for output arrangement,
keyboard arbitration, and layer popup parents.

## Native clipboard and drag-and-drop (0.8.7)

The native display handles the core data device, primary selection, and
both data-control protocols. See [wire-data-device.md](wire-data-device.md)
for selection ownership, descriptor forwarding, and drag lifetime.

## Native text input and input methods (0.8.12)

The text-input and input-method managers advertise interface version 1.
See [wire-ime.md](wire-ime.md) for composition, keyboard grabs, popup
placement, and lock handling on the native display.

## Access policy

- **Unprivileged globals:** offered to every client.
- **Privileged globals (0.1.18):** denied via `wl_display_set_global_filter`
  to any client with a `wp_security_context_v1` sandbox context and to
  any client whose peer UID differs from the compositor's own UID.
  Direct same-UID clients are allowed (no executable-path allowlist).
- **Exclusive OVERLAY keyboard focus:** allowed for direct same-UID,
  non-sandboxed clients (matching `TOP` + `EXCLUSIVE` and
  `zwlr_layer_shell_v1`). Sandboxed (`wp_security_context_v1`) and
  cross-UID clients are denied both at the global filter and at the focus
  check; `ext_session_lock_v1` stays above `OVERLAY` on `TP_LAYER_LOCK`
  and strictly gated to `locker_client`.
- **Panels that ask for the keyboard on demand (0.9.7):** a `TOP` or
  `OVERLAY` surface that had the keyboard exclusively and then asks for it on
  demand keeps it. It loses it to a press on a window or the empty desktop,
  which does nothing else (0.9.8, as with a popup), a
  command that focuses a window, another surface that asks for it
  exclusively, and the lock. A press on a bar that takes no keyboard leaves
  it. While the panel has it, focus does not follow the pointer. A surface
  that only ever asked on demand gets the keyboard when it is pressed.
- **Per-role grants:**
  - **Session lock (0.2.0)** (`ext_session_lock_manager_v1`): granted
    exclusively to the locker connection launched by `tam-pane` via
    `tp.lock(...)` / `tp_session_lock_launch*` (pre-created `socketpair`
    + `wl_client_create` + `WAYLAND_SOCKET`, tracked on
    `tp_server.locker_client`). Hidden from all other clients, including
    direct same-UID connections.
  - **Raw capture (0.2.1)** (`zwlr_screencopy_manager_v1`,
    `ext_image_copy_capture_manager_v1`,
    `ext_output_image_capture_source_manager_v1`,
    `ext_foreign_toplevel_image_capture_source_manager_v1`): granted only
    to connections authorized via `tp.capture(...)` / `tp_capture_launch*`
    (pre-created `socketpair` + `wl_client_create` + `WAYLAND_SOCKET`,
    tracked in `tp_server.capture_clients`, automatically revoked on
    disconnect) — e.g. a portal backend started in `startup` plus
    explicitly launched screenshot tools (`grim`). Hidden from all other
    clients, including direct same-UID connections.
The private native display implements both foreign-toplevel protocols and
ext-workspace as of 0.8.8. The registry exposes them to direct same-UID
connections and filters them from security-context clients. See
[Native desktop shell](wire-desktop-shell.md).

## Native session lock and idle (0.8.9)

The private server handles session lock, idle notifier v2, idle inhibition,
and keyboard shortcut inhibition. See [wire-lock-idle.md](wire-lock-idle.md)
for the physical presentation contract and idle policy.

## Native output control (0.8.10)

The native server implements output management v4, output power v1,
and gamma control v1. All three use the existing privileged global
filter. See [wire-output-control.md](wire-output-control.md) for host
transactions, output lifetimes, and the native client.

## Active globals

| Interface | Class | Why it is here |
| --- | --- | --- |
| `wl_compositor` | unprivileged | Surfaces and regions (core Wayland) |
| `wl_subcompositor` | unprivileged | Subsurfaces (core Wayland) |
| `wl_shm` | unprivileged | Shared-memory buffers (core Wayland) |
| `wl_drm` | unprivileged | wlroots GPU buffer sharing |
| `zwp_linux_dmabuf_v1` | unprivileged | GPU dma-buf buffers |
| `wp_linux_drm_syncobj_manager_v1` | unprivileged | Explicit GPU sync (wlroots 0.20) |
| `wl_fixes` | unprivileged | libwayland display lifecycle fixes |
| `wl_data_device_manager` | unprivileged | Clipboard and drag-and-drop for focused clients |
| `wl_output` | unprivileged | Monitor geometry and scale |
| `wl_seat` | unprivileged | Keyboard and pointer input |
| `xdg_wm_base` | unprivileged | Application toplevels and popups |
| `wp_viewporter` | unprivileged | Surface cropping and scaling |
| `wp_fractional_scale_manager_v1` | unprivileged | HiDPI fractional scale reporting |
| `wp_presentation` | unprivileged | Frame presentation timing (GTK 4 nested, B6) |
| `zwp_idle_inhibit_manager_v1` | unprivileged | Visibility-gated idle inhibition for media players and browsers (ignored while locked) |
| `wp_cursor_shape_manager_v1` | unprivileged | Named pointer cursor shapes on the focused pointer seat |
| `zxdg_output_manager_v1` | unprivileged | Logical output geometry and names (`grim`, `slurp`, fractional-scale clients) |
| `zwp_text_input_manager_v3` | unprivileged | Text input state and preedit/commit delivery for focused clients (cleared while locked) |
| `xdg_activation_v1` | unprivileged | Token-based window activation across tags/monitors (ignored while locked) |
| `zwp_primary_selection_device_manager_v1` | unprivileged | Middle-click primary selection for focused clients |
| `zxdg_decoration_manager_v1` | unprivileged | CSD/SSD negotiation (server-side enforced on tiled windows) |
| `wp_security_context_manager_v1` | privileged | Sandbox engines register restricted listen sockets; hidden from sandboxed clients per spec |
| `zwlr_layer_shell_v1` | privileged | Panels, bars, wallpapers, launchers, and polkit prompts; direct same-UID non-sandboxed clients allowed (including exclusive OVERLAY focus) |
| `tam_panel_hover_v1` | privileged | Keep the pointer on a control when a focused panel resizes. The hint applies to one commit and cannot target another surface. |
| `tam_pointer_warp_v1` | privileged | Allow a keyboard-focused client surface to move the seat pointer to surface-local logical coordinates. |
| `zwlr_foreign_toplevel_manager_v1` | privileged | Window list and activation/fullscreen/close control for bars and shells |
| `ext_foreign_toplevel_list_v1` | privileged | Standard read-only window list |
| `ext_workspace_manager_v1` | privileged | Per-monitor tag groups exposed as workspaces (`1`..`9`) |
| `ext_session_lock_manager_v1` | privileged | Granted exclusively to the locker launched by `tam-pane` via `WAYLAND_SOCKET` |
| `ext_idle_notifier_v1` | privileged | Idle notifications for lock/power daemons |
| `zwlr_output_power_manager_v1` | privileged | DPMS output power control |
| `zwlr_screencopy_manager_v1` | privileged | Raw output capture; granted only to `tp.capture` connections |
| `ext_image_copy_capture_manager_v1` | privileged | Standard frame capture; granted only to `tp.capture` connections |
| `ext_output_image_capture_source_manager_v1` | privileged | Output capture-source companion; granted only to `tp.capture` connections |
| `zwlr_output_manager_v1` | privileged | Runtime monitor layout, mode, scale, and transform configuration |
| `zwlr_gamma_control_manager_v1` | privileged | Night light / per-output gamma ramps (applied in present via `wlr_gamma_control_v1_apply`) |
| `zwlr_data_control_manager_v1` | privileged | Unfocused clipboard and primary-selection access (`wl-clipboard`) |
| `ext_data_control_manager_v1` | privileged | Standard replacement clipboard protocol |
| `zwp_input_method_manager_v2` | privileged | Input method daemon (`fcitx5`); deactivated and keyboard grabs bypassed while locked |
| `zwp_virtual_keyboard_manager_v1` | privileged | Only the active input method may return grabbed keys to the unlocked editor. XML from IBus 1.5.35, client/wayland. |
| `zwp_keyboard_shortcuts_inhibit_manager_v1` | privileged | Focused-surface shortcut inhibition for Keybinding Explorer, VMs, and remote desktop clients; deactivated on focus loss or session lock; hard-wired VT/emergency-quit keys are never inhibited |

`ext_foreign_toplevel_image_capture_source_manager_v1` is classified
as privileged in `src/security_policy.c` and reserved for `tp.capture`
connections. The private display implements the window source in
[0.8.11](wire-capture.md). The live display picks it up at the cutover.

### tam_guide_v1

Privileged. A client enables Guide requests on its own surfaces. The
compositor sends a show event only to the current keyboard surface when
unlocked. No key or other client's identity is sent.

### tam_pointer_warp_v1

Privileged. Allows a direct same-UID, non-sandboxed client surface with
active keyboard focus to reposition the seat pointer to surface-local
logical coordinates inside its own visible input region. Each map allows
one request in the first two seconds, ending sooner on keyboard leave.
Repainting or binding another manager cannot renew the allowance.
The compositor ignores placement while locked, dragging, holding a button
or grabbing the pointer, and rejects points covered by another surface.
