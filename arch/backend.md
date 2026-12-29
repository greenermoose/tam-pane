# Native backends

The [overview](overview.md) maps current KMS transaction and recovery
code. The registry groups output transactions by backend. Headless,
nested and KMS outputs share the [native platform](platform.md) types.
The nested backend separates host dispatch, seat input, buffer imports
and output configuration across the four `nested*.c` files.

## Design history from 0.7.56

Decisions for the native `tp_backend`, `tp_output`, `tp_buffer`, and
`tp_input_device` interfaces that retire `wlr_multi_backend` and
`wlr_backend_autocreate`. Reference implementation: wlroots 0.20 at
`~/Code/wlroots` (0.20.0-rc4-221-g42c5c04d), read for
`backend/multi/backend.c`, `include/wlr/backend.h`,
`include/wlr/interfaces/wlr_output.h`, `include/wlr/types/wlr_output.h`,
`include/wlr/types/wlr_buffer.h`, and
`include/wlr/types/wlr_input_device.h`. Semantics we keep are stated
as wlroots semantics; everything else is ours. Slices: `(1/3)`
`tp_buffer`/`tp_output`, `(2/3)` registry and wiring, `(3/3)` this
record and gates. Tests: `tests/test_tp_backend.c` (71 checks).

## Backend registry (`include/tam-pane/tp_backend.h`)

- **Shape.** `struct tp_backend_registry` is a fixed array of at most
  `TP_BACKEND_MAX` (4) `struct tp_backend` entries embedded by value
  in `tp_server`. A DRM session registers two (KMS outputs, direct
  libinput); headless and nested register one. There is no heap
  object and no selector heuristic.
- **Why not the multi-backend.** wlroots' `wlr_multi_backend` heap-
  allocates a `subbackend_state` per child, re-emits `new_output` and
  `new_input` through its own signals, scans children linearly in
  `get_drm_fd`, and copies plus `qsort`s the state array on every
  grouped test/commit. Our registry caches `drm_fd` and `buffer_caps`
  once at registration, which removes the per-query scan.
- **Events.** Each entry holds one forwarder `wl_listener` per signal
  (backends still emit wlroots signals until 0.8.x) feeding a direct
  callback stored on the entry. Monitor and input modules set the
  callbacks (`on_new_output`, `on_new_input`); there is no server
  listener pair and no multi-backend re-emit layer. The registry
  stores the last callbacks set so entries added later inherit them.
- **Lifetime.** The registry must not be copied or moved after the
  first add, because forwarders point at entries. `tp_server` lives
  at one address for the session, so this holds by construction.
  Destroy removes every forwarder first, then destroys backends in
  reverse registration order.
- **Primary backend.** `tp_backend_registry_primary_wlr` returns the
  first entry with a cached DRM fd, else the first entry. Renderer,
  allocator, and presentation creation see that backend, which on DRM
  is KMS: exactly what the multi-backend scan returned.
- **Grouped test/commit.** `tp_backend_registry_test_or_commit`
  collects states per registered backend, in registry order, into a
  fixed stack array (`TP_BACKEND_STATES_MAX`, 16) and calls
  `wlr_backend_test`/`wlr_backend_commit` once per backend: one pass,
  zero heap. Groups run sequentially and the first failure stops the
  rest, matching `wlr_multi_backend` ordering by registration
  instead of pointer sort. Batches over 16 states, and states naming
  an unregistered backend, fall back to one-by-one calls against the
  owning backend, so correctness never depends on the cap. A state
  with no output or no backend is refused before anything commits.
- **Selection, no autocreate.** `create_backend` in `src/server.c`
  registers exactly one explicit choice: headless
  (`WLR_BACKENDS=headless`), nested (`WLR_BACKENDS=wayland` or unset
  with `WAYLAND_DISPLAY`), or KMS plus libinput (unset). Other
  `WLR_BACKENDS` values and `DISPLAY`-only X11 probing are refused
  with a diagnostic (smoke check 18). Retired selector values keep
  their existing rejections (`TAM_PANE_BACKEND=wlroots`,
  `WLR_BACKENDS=drm`, `TAM_PANE_INPUT=wlr`, and the rest).

## Output view (`include/tam-pane/tp_output.h`)

- **Snapshot.** `tp_output_snapshot` walks `wlr_output.modes` once
  into a fixed array (`TP_OUTPUT_MAX_MODES`, 32) of values plus the
  `wlr_output_mode` pointer, copies the name into a fixed buffer, and
  records the preferred index. Past the cap it keeps the first
  entries in backend order and flags `truncated`; it never allocates.
  Real backends expose at most a handful of modes, and headless and
  nested expose none.
- **Queries.** Preferred mode keeps wlroots
  `wlr_output_preferred_mode` semantics (first flagged-preferred,
  else first mode, else NULL) in O(1). Mode match keeps the monitor
  semantics: exact size, highest refresh for `refresh_mhz <= 0`,
  closest refresh otherwise; the caller applies its tolerance
  (`tp_monitor_set_mode` refuses over 10 mHz). Consumers:
  `tp_monitor_set_mode` and the monitor-rule path in `src/monitor.c`.
- **Left for 0.8.x.** `struct wlr_output` remains the protocol object
  (`wl_output` global, damage and state machine) until the 0.8.4
  cutover. Since 0.8.13, [native damage regions](region.md) cross a
  compatibility adapter into `wlr_output_state` for commits.

## Buffer view (`include/tam-pane/buffer.h`)

- **Resolve once.** `tp_buffer_resolve` calls `wlr_buffer_get_dmabuf`
  and `wlr_buffer_get_shm` once into a stack value. Buffer attributes
  are immutable for a buffer's lifetime (wlroots contract), so the
  cached copy cannot go stale. Hot consumers now read fields instead
  of virtual getters per use: EGL buffer creation and texture import
  (`egl_renderer.c`, `egl_texture.c`), KMS framebuffer import
  (`kms_state.c`), nested SHM upload (`nested.c`). The nested path
  previously called `get_shm` twice per new buffer; it now resolves
  once per test and once for the size checks.
- **Caps.** `caps` records only what the getters proved (DMABUF,
  SHM). Data-pointer access is never probed during resolve because
  probing maps memory; callers keep using `begin_data_ptr_access`.
- **Locking.** `tp_buffer_lock`/`unlock`/`drop` forward to the wlroots
  lock discipline (swapchain slots use them). Lifetime ownership
  stays with `struct wlr_buffer` on the existing desktop path. Native
  client buffers use [separate storage and use lifetimes](wire-surfaces.md)
  for the server cutover.
- **Rejected: typed cache slots on the buffer.** Storing the EGL and
  KMS cache pointers directly on `struct wlr_buffer` is impossible
  for client buffers, whose storage wlroots owns; the existing
  `wlr_addon` lookup walks at most the two addons a buffer carries in
  practice. The 0.8.3 native server has its own client-buffer type.

## Input devices (`include/tam-pane/input.h`)

- **Snapshot.** `struct tp_input_device` gains a native `kind`
  (`enum tp_input_device_kind`) and a fixed `name[128]`, both copied
  at track time in `track_input_device`. Consumers stop dereferencing
  the wlroots device for type or name: the `devices` IPC reply reads
  kind and name from the snapshot, and `on_new_input` switches on
  kind.
- **Translation.** `tp_input_device_kind_from_wlr` in
  `src/backend/tp_backend.c` is the one place wlroots device types
  become native kinds; `tp_input_device_type_name` is kept as a
  wrapper over it for existing callers.
- **Left for 0.8.x.** Keyboard and pointer payloads stay
  `wlr_keyboard`/`wlr_pointer` adapter objects because wlroots' seat
  owns those types until the 0.8.4 seat cutover. Backend event
  dispatch was verified already O(1): libinput events reach their
  slot through `libinput_device_get_user_data`, so no lookup change
  was needed or made.

## Correctness and cost evidence

- Gates: `make test-retirement` rejects `wlr_multi_backend_*` and
  `wlr_backend_autocreate` in `nm -u build/tam-pane`. Other
  `wlr_backend_*` symbols (start, destroy, test, commit, get_drm_fd)
  remain because our backends still implement wlroots' backend
  interface until 0.8.14; `readelf -d` still lists wlroots.
- Tests: `test_tp_backend` covers the empty registry, resolve and
  lock wrappers over the SHM allocator, snapshot mode selection,
  kind translation, registry callbacks over the headless backend,
  interleaved two-backend grouped commit, and the registration cap.
  Existing suites (`test_egl_renderer`, `test_kms_backend`,
  `test_swapchain`, `test_nested_backend`, headless smoke, input
  headless) cover the migrated callers.
- Cost: grouped commit drops one `malloc`, one `qsort`, and one
  array copy per output-management apply; DRM-fd queries drop a
  child scan; buffer imports drop repeated virtual getter calls.
  No steady-state heap allocation was added on commit, present,
  lock, or input paths. Timings live in `perf/PR03-*.md`.

## R4 hardening and atomic-only KMS decision (0.7.57)

- **Child backend self-destruction.** `tp_backend_registry_add`
  attaches a `destroy_fwd` listener to `wlr->events.destroy` so a
  self-destructing child backend (such as a disconnected nested
  backend) unlinks its forwarders and clears `wlr = NULL` before
  `tp_backend_registry_destroy` runs.
- **Atomic-only KMS (`libtam-kms.a`).** Decision (2026-12-09, R4):
  keep `libtam-kms.a` atomic-only rather than maintaining a parallel
  legacy `drmModeSetCrtc`/`drmModePageFlip` backend. Because Tamlinux
  ships the latest Linux kernel and Mesa on every machine, all
  2008–2018 Intel (`i915` Gen4–Gen9), NVIDIA (`nouveau` NV50+), and
  AMD GCN (`amdgpu`, 2012–2018) laptop GPUs support atomic KMS; only
  pre-GCN AMD TeraScale (`radeon` HD 4xxx–6xxx) remains non-atomic.
  Avoids ~700 lines of duplicate legacy KMS state machine while
  retaining the compact atomic-compatible hardware guards real
  2008–2018 GPUs need: probing `DRM_CAP_ADDFB2_MODIFIERS`, falling
  back to `DRM_IOCTL_MODE_GETPLANE` `format_type_ptr` when
  `IN_FORMATS` is absent, substituting opaque primary-plane formats
  (`ARGB8888 → XRGB8888`, etc.) on primary planes that reject alpha,
  and falling back to `drmModeGetCrtc()->gamma_size`.
- **VT-switch resume and DRM hangup.** `attempt_resume_restore`
  defers `wlr_output_send_frame` via `schedule_idle_frame` to prevent
  recursive `tp_kms_test_or_commit`, retries on transient `EBUSY`
  alongside `EACCES`, and `on_drm_readable` disarms `drm_event` on
  `WL_EVENT_ERROR`/`WL_EVENT_HANGUP` or `ENODEV`.

## Zero-alloc KMS pageflip, hardware cursor plane & backend trims (0.7.59)

- **Zero-allocation KMS pageflip:** `tp_kms_backend` owns one reusable
  `scratch_req` (`struct tam_kms_request`), and `libtam-kms.a`'s
  `tam_kms_apply_with` uses stack arrays (`APPLY_STACK_PROPS = 128`,
  ~2.7 KiB < 4 KiB frame limit) with an O(N) run-length pass over
  pre-grouped `obj_id` entries (falling back to heap only past 128
  properties). Steady-state pageflips do zero heap allocations vs
  wlroots/libdrm's per-flip `malloc` + `qsort`.
- **Atomic hardware cursor plane (`kms_state.c`, `kms_output.c`, `cursor.c`):**
  `tp_kms_output` records `cursor_plane_id` from `tam_kms_solve_routing`
  and implements `output_set_cursor` / `output_move_cursor` via
  nonblocking atomic cursor-plane commits (deferring `EBUSY` moves
  during an in-flight primary flip to `tp_kms_on_flip`). `tp_cursor`
  prefers the hardware plane whenever `software_cursor_locks == 0`,
  transform is `NORMAL`, and buffer size matches 1:1, eliminating GPU
  wakeups and full-screen compositing on pointer motion (keeping
  2008–2018 iGPUs in RC6 sleep).
- **Negative FB poison cache (`kms_state.c`):** Failed `fb_import_dmabuf`
  attaches a `tp_kms_poison_fb` addon so repeat direct-scanout probes
  reject in O(1) with zero syscalls.
- **Backend trims:** `tp_backend_registry_test_or_commit` forwards
  single-backend batches directly with zero stack copies;
  `TP_OUTPUT_MAX_MODES` rises to 64 and preserves the preferred mode
  even on truncation.
