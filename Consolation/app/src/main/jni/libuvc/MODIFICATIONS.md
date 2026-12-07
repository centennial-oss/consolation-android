# Modifications to libuvc

This directory is a modified copy of [libuvc](https://github.com/libuvc/libuvc)
(BSD 3-clause, see [LICENSE.txt](LICENSE.txt)). It reached this repository by
way of the UVCCamera project (saki4510t/UVCCamera, then
alexey-pelykh/UVCCamera), which carried its own Android changes to libuvc 0.0.4.

**The files here have been changed** from both of those sources by The
Consolation Authors / Centennial OSS Inc., starting in 2026. The changes are
distributed under the same BSD 3-clause license as the original, so the
directory remains under a single license.

Summary of what changed (the repository's git history is the full record):

- Streaming split into separate isochronous, bulk, MJPEG and diagnostics
  sources (`stream_iso.c`, `stream_bulk.c`, `stream_mjpeg.c`, `stream_diag.c`).
- Reference-counted frame pool in place of per-frame copies; optional
  `AHardwareBuffer` backing.
- MJPEG frame validation, publish-on-EOI, and dropping of frames that carry
  transport errors.
- USB-thread publish and assembly-progress callbacks, and an incremental
  MJPEG-to-planar decoder (`frame-mjpeg.c`).
- Additional pixel formats and NEON/libyuv converters (`frame.c`).
- Bounds-checked descriptor parsing, UVC 1.5 probe/commit fields, tolerance
  of UVC 1.5 encoding units.
- Stall recovery, unplug-safe teardown, and status-transfer shutdown fixes.
- Removal of vendor-specific camera workarounds.
- Use of libusb's `libusb_wrap_sys_device()` and of pre-allocated URBs
  (see `patches/` at the repository root).
