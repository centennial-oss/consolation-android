# Modifications to UVCCamera

This directory, together with the Java sources in
`Consolation/app/src/main/java/org/centennialoss/consolation/uvc/`, is a
modified copy of [UVCCamera](https://github.com/saki4510t/UVCCamera)
(Copyright (c) 2014-2017 saki t_saki@serenegiant.com), taken from the fork at
<https://github.com/alexey-pelykh/UVCCamera>. UVCCamera is licensed under the
Apache License, Version 2.0; see [LICENSE](LICENSE).

**The files here have been changed** by The Consolation Authors / Centennial
OSS Inc., starting in 2026. This notice is given under section 4(b) of the
Apache License. The changes are licensed under the Apache License, Version 2.0.

Summary of what changed (the repository's git history is the full record):

- Java package renamed from `com.serenegiant.usb` to
  `org.centennialoss.consolation.uvc`; JNI registration updated to match.
- Preview pipeline rewritten: asynchronous MJPEG decode worker, zero-copy
  decode into GPU planar buffers, a GLES renderer (`UVCGpuPreviewRenderer`),
  decode-ahead of frames still arriving, and CPU performance hints.
- Support for H.264, NV12, YU12 (I420), BGR3 and P010 input formats, and an
  input pixel-format probe.
- Latency and throughput telemetry.
