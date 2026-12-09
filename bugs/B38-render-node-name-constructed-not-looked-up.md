# B38: Render node name is constructed, not looked up (card1 becomes render1)

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.7.51
- **Fixed in:** 0.7.52
- **Reported:** 2026-12-09, by Muse Code (muse-ember-1.1)
- **Found by:** 0.7.52 wlroots audit

## What happens

The GBM fallback and `tp_egl_dup_drm_fd` built the render node path by
string surgery: `/dev/dri/card1` became `/dev/dri/render1`, which never
exists. Real render nodes are `renderD128` and up, with unrelated
numbering. EGL device matching also compared only the primary path, so
a render-node backend fd never matched the device platform.

## What should happen

Primary and render nodes of one device are found by enumeration, as
wlroots does through libdrm (`drmGetDevice` available nodes). Matching
accepts any node of the device.

## Cause

0.7.51 avoided linking libdrm by reimplementing device enumeration
with string operations. Names alone cannot recover the
card-to-render correspondence; both failures degraded silently into
fallbacks (`dup` of the primary fd, GBM platform) that usually work on
Mesa but break when the device platform is unavailable or the device
lacks `EGL_EXT_device_drm_render_node`.

## Fix and verification

0.7.52 enumerates `/sys/class/drm/<node>/device/drm/` siblings instead,
with no new dependency: device matching accepts primary or render
names, the GBM branch opens the real render node, and
`tp_egl_dup_drm_fd` resolves through the same lookup. A failed
device-platform attempt now resets device and format-set state before
the GBM retry. `test_egl_renderer` covers the sibling lookup against a
fixture sysfs tree.
