#!/usr/bin/env bash
# Assembles THIRD_PARTY_NOTICES.txt from the license files that ship with each
# vendored component, so the notices cannot drift from the code they describe.
# The result is committed, and is packaged into the app (see app/build.gradle.kts)
# where the About screen displays it.
#
# Run via `make third-party-notices` after adding, removing or updating a
# third-party component.  `make build` fails if the committed file is stale.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JNI="$ROOT/Consolation/app/src/main/jni"
OUT="${1:-$ROOT/THIRD_PARTY_NOTICES.txt}"
SOURCE_URL="https://github.com/centennial-oss/consolation-android"

RULE="================================================================================"

section() {  # title
	printf '\n%s\n%s\n%s\n\n' "$RULE" "$1" "$RULE"
}

need() {
	[ -f "$1" ] || { echo "missing license file: $1" >&2; exit 1; }
}

for f in "$ROOT/LICENSE" \
		"$JNI/UVCCamera/LICENSE" "$JNI/libuvc/LICENSE.txt" \
		"$JNI/libusb-1.0.30/COPYING" "$JNI/libusb-1.0.30/AUTHORS" \
		"$JNI/libjpeg-turbo-3.1.4.1/LICENSE.md" "$JNI/libjpeg-turbo-3.1.4.1/README.ijg" \
		"$JNI/libyuv/LICENSE" "$JNI/rapidjson/license.txt"; do
	need "$f"
done

{
	cat <<TXT
Consolation for Android: third-party notices

Consolation is licensed under the Apache License, Version 2.0. It includes the
third-party software listed below. Each component remains under its own
license, reproduced here. The complete source code of Consolation, including
every component below as built into the app and all modifications made to them,
is available at:

    $SOURCE_URL

Components:

    UVCCamera                    Apache License 2.0     (modified)
    libuvc                       BSD 3-Clause           (modified)
    libusb 1.0.30                GNU LGPL 2.1           (modified)
    libjpeg-turbo 3.1.4.1        IJG, BSD 3-Clause, zlib
    libyuv                       BSD 3-Clause
    RapidJSON                    MIT
    AndroidX, Jetpack Compose,
    Material Components, Kotlin  Apache License 2.0

This software is based in part on the work of the Independent JPEG Group.
TXT

	section "UVCCamera"
	cat <<TXT
https://github.com/saki4510t/UVCCamera
(via the fork at https://github.com/alexey-pelykh/UVCCamera)

Copyright (c) 2014-2017 saki t_saki@serenegiant.com

Licensed under the Apache License, Version 2.0; the license text is reproduced
at the end of this file. The copy in Consolation has been modified by The
Consolation Authors / Centennial OSS Inc.; see
Consolation/app/src/main/jni/UVCCamera/MODIFICATIONS.md in the source.
TXT

	section "libuvc"
	cat <<TXT
https://github.com/libuvc/libuvc

The copy in Consolation has been modified; see
Consolation/app/src/main/jni/libuvc/MODIFICATIONS.md in the source.

TXT
	cat "$JNI/libuvc/LICENSE.txt"

	section "libusb 1.0.30"
	cat <<TXT
https://libusb.info/

Consolation uses the libusb library, which is covered by the GNU Lesser General
Public License, version 2.1 (reproduced below). libusb is built as a separate
shared library (libusb1.so) that the app loads at run time.

The copy in Consolation has been modified (URB pre-allocation for streaming).
The modified source, the patch against libusb 1.0.30 (in patches/), and the
build scripts needed to rebuild the library are in the Consolation source at:

    $SOURCE_URL

libusb is copyrighted by its authors; see the AUTHORS file in
Consolation/app/src/main/jni/libusb-1.0.30/ in the source.

TXT
	cat "$JNI/libusb-1.0.30/COPYING"

	section "libjpeg-turbo 3.1.4.1"
	cat <<TXT
https://libjpeg-turbo.org/

This software is based in part on the work of the Independent JPEG Group.

TXT
	cat "$JNI/libjpeg-turbo-3.1.4.1/LICENSE.md"
	printf '\n\n--- From README.ijg (the IJG License) ---\n\n'
	awk '/^LEGAL ISSUES$/{f=1} /^REFERENCES$/{if(f)exit} f' \
		"$JNI/libjpeg-turbo-3.1.4.1/README.ijg"

	section "libyuv"
	printf 'https://chromium.googlesource.com/libyuv/libyuv/\n\n'
	cat "$JNI/libyuv/LICENSE"

	section "RapidJSON"
	printf 'https://github.com/Tencent/rapidjson\n\n'
	cat "$JNI/rapidjson/license.txt"

	section "AndroidX, Jetpack Compose, Material Components, Kotlin"
	cat <<TXT
The app is built with the following libraries, each licensed under the Apache
License, Version 2.0 (reproduced below):

    AndroidX Core, AppCompat, Activity, Lifecycle
        Copyright The Android Open Source Project
    Jetpack Compose (UI, Material 3)
        Copyright The Android Open Source Project
    Material Components for Android
        Copyright The Android Open Source Project
    Kotlin standard library and kotlinx.coroutines
        Copyright JetBrains s.r.o. and Kotlin Programming Language contributors
TXT

	section "Apache License, Version 2.0"
	cat "$ROOT/LICENSE"
	printf '\n'
} > "$OUT.tmp"

mv "$OUT.tmp" "$OUT"
