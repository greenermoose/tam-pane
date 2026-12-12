# Native platform layer (0.8.29)

The platform layer holds the object types that wlroots used to supply:
outputs and their pending state, buffers and allocators, DRM format
sets, input devices, keyboards and keyboard groups, and the lists and
signals that connect them. With it, the production compositor links no
wlroots, libwayland-server, Pixman or xkbcommon
([dependencies.md](dependencies.md)).

    include/tam-pane/platform/events.h   lists and signals
    include/tam-pane/platform/storage.h  buffers, allocators, format sets, addons
    include/tam-pane/platform/render.h   render pass and texture options
    include/tam-pane/platform/output.h   outputs, modes, state, transactions
    include/tam-pane/platform/input.h    devices, pointers, keyboards, groups
    include/tam-pane/platform/native.h   umbrella header for production code
    src/platform/{events,storage,output,input}.c

About 1,250 lines replace the parts of wlroots tam-pane still used. The
types keep wlroots' field names where a reader who knows wlroots
benefits from them (`committed`, `buffer_caps`, `events.frame`). The
`tp_hw_` prefix marks them as the hardware-facing layer under the scene.

## Ownership rules

**Signals.** `tp_signal_emit_mutable` puts a cursor marker before the
next listener and an end marker after the last one. A listener may
remove itself or any later listener. Listeners added during emission
run on the next emit. Nested emission skips both markers. This keeps
libwayland's contract without its separate `wl_priv_signal` type.

**Buffers.** A buffer has a lock count and a `dropped` flag. The producer
drops it once; every consumer (scene node, texture cache, scanout state,
capture) holds a lock. The buffer is destroyed when it is dropped and
unlocked. Release listeners run with a temporary lock held, so a
listener can relock the buffer or drop it without freeing it under the
caller. `begin_data_ptr_access` refuses a second mapping and the buffer
cannot be finished while mapped. Opaqueness comes from the DMA-BUF or SHM
format, not from a flag the producer could set wrongly.

**Format sets** are small arrays of formats, each with a modifier array,
grown by doubling with an overflow check. Lookups are linear: an output
or renderer offers tens of formats, too few for hashing to pay.

**Addons** attach per-owner data (texture caches, scene state) to a
buffer or output without the owner type knowing about them. They are
destroyed when the host object is finished.

## Output transactions

A caller builds a `tp_hw_output_state`, setting only the fields it means
to change, and tests or commits it.

1. `prepare` validates a copy of the state. It drops an adaptive-sync
   request that matches the current status, so a backend never sees a
   no-op change it might reject. Mode size, scale and transform are
   checked, and a supplied buffer must match the resulting size.
2. When an output is enabled or changes mode or render format without a
   buffer, `prepare` renders a black frame from a temporary swapchain.
   Only this slow modeset path allocates.
3. The backend's `test` or `commit` runs on the prepared copy.
4. Only after a successful commit does `apply` copy the new mode, scale,
   transform and enabled state into the output and emit `commit`. A
   rejected commit leaves the output exactly as it was.
5. Any buffer `prepare` added is unlocked on every path.

Grouped commits (`tp_hw_backend_commit`) prepare every output first and
pass the batch to the backend's atomic path, so KMS applies all outputs
or none. A backend without a group path (headless, nested) falls back to
testing every output and then committing each in turn. That fallback is
not atomic across outputs, as in wlroots; those backends cannot fail
after a successful test in practice.

The output records `commit_seq` for each commit. Presentation events
carry the sequence they answer, so a page flip that arrives after a
newer commit or after output removal is ignored
([native-cutover.md](native-cutover.md)).

## Input

Pointers and keyboards are thin device records that emit events to the
cursor and seat. A keyboard keeps an unordered array of the codes it
holds (at most `KEY_CNT`, each once). Press and release scan only the
held keys, and focus changes and nested leave enumerate them directly.
Modifier masks are published once per real change. A keyboard group
counts holders for each evdev code, so a key held on two keyboards
stays down until both release it. Unplugging a keyboard reports its
held keys through the group's `leave` signal instead of as releases,
so a disconnect cannot trigger release bindings. Group LED changes go
to every member. Keymaps, keysyms and modifier state come from
libtam-keymap.

## Alternatives considered

- **Keep linking wlroots for outputs and buffers only.** This was the
  0.8.28 state. The library still loaded its whole renderer, backend and
  XWayland dependency tree, and two object models had to agree on
  buffer locks and output state.
- **Fork wlroots' types wholesale.** They carry generality tam-pane does
  not need (Vulkan and Pixman renderers, multi-GPU, X11 and DRM-lease
  backends), and their lifetimes depend on `wl_resource` destruction,
  which no longer exists here.
- **Rename every `tp_hw_` type to the scene's names at once.** Deferred.
  The scene, renderer and backends already use these types, and a
  rename would hide behaviour changes in a very large diff.

## Testing

`make test-platform` runs `tests/test_platform_output.c` and
`tests/test_platform_input.c`. They cover state validation, the
adaptive-sync no-op, rollback after a rejected test or commit, buffer
release ordering, effective resolution, keyboard group holders, leave on
unplug, modifier publication and pointer button frames.

Grouped commits run through `tp_backend_registry_test_or_commit` from
output management and the native scene. The headless output-client
checks apply and reject configurations through it, and
`tests/test_kms_backend.c` checks the KMS atomic path against a fake
device. The modeset black frame is exercised by every headless
compositor test that enables an output. All of these also run under
ASan and UBSan (`make SANITIZE=1 test`).
