# B40: Visuals on SHM targets present stale pixels on the tam renderer

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.7.51
- **Fixed in:** 0.7.52
- **Reported:** 2026-12-09, by Muse Code (muse-ember-1.1)
- **Found by:** 0.7.52 wlroots audit

## What happens

The visuals direct-GL path draws into the target buffer's FBO. On the
tam renderer a data-pointer (SHM) target holds pixels in a GL texture
until a pass submit reads them back, which direct-GL drawing bypasses.
Frames presented stale or blank SHM buffers while reporting success,
whenever no cursor pass happened to run afterwards. DMABUF targets
were unaffected; the wlroots renderer refuses SHM FBOs and falls back
to the plain path.

## What should happen

After direct-GL draws, an SHM target's pixels are read back into the
buffer before commit, as a pass submit would do.

## Cause

0.7.51 added SHM render targets with readback on pass submit, but
visuals draws outside any pass (enter/leave around its own GL work).

## Fix and verification

0.7.52 adds `tp_renderer_readback_buffer` (an empty pass submit for
data-pointer targets on our renderer, a no-op otherwise) and calls it
after visuals draws; the cursor pass submit result is also checked
now. `test_visuals_gles2` covers visuals on SHM headless buffers under
both renderers.
