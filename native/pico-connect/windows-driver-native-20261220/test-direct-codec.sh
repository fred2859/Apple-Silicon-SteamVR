#!/bin/bash
set -eu
cd "$(dirname "$0")"
src=../openvr-nv12-five-minute-staging/source
m=../../../upstream/MetalVR
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags=(-O2)
if [[ ${1:-} == sanitized ]]; then flags=(-O1 -g -fsanitize=address,undefined); fi
xcrun clang++ -arch arm64 -std=c++20 -fobjc-arc -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers "${flags[@]}" -DDIRECT_CODEC_TEST -I. -framework VideoToolbox -framework CoreMedia -framework Foundation -framework IOSurface -framework Metal -framework MetalFX -framework CoreVideo -framework CoreGraphics -framework ImageIO -framework UniformTypeIdentifiers -framework CoreFoundation -isystem ../direct-mode-008-staging/sdk -I"$src" -I"$m/daemon" -I"$m/protocol" StereoLeases.mm DirectSwapSets.mm ../stream-resolution-20261221/CodecCheck.mm "$src/compositor.mm" "$m/daemon/foveation.cpp" -o "$tmp/composed"
"$tmp/composed" 1440 1600 1440 1600 hevc 144
"$tmp/composed" 2160 2160 2160 2160 avc 90
"$tmp/composed" 1536 1728 1440 1600 hevc 120
"$tmp/composed" 640 720 640 720 hevc 144
for fault in swap stale; do
 status=0
 DIRECT_CODEC_FAULT=$fault "$tmp/composed" 640 720 640 720 hevc 144 || status=$?
 [[ $status == 17 ]] || { echo "unexpected $fault $status"; exit 1; }
 echo "Rejected $fault (17)"
done
xcrun clang++ -arch arm64 -std=c++20 -fobjc-arc -Wall -Wextra "${flags[@]}" -framework VideoToolbox -framework Foundation -framework CoreMedia -framework CoreVideo -framework CoreFoundation -framework IOSurface DirectStereoEncoderTest.mm -o "$tmp/ordered"
"$tmp/ordered"
