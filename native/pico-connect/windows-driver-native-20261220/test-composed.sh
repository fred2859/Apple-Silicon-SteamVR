#!/bin/bash
set -eu
cd "$(dirname "$0")"
src=../openvr-nv12-five-minute-staging/source
m=../../../upstream/MetalVR
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags=(-O2)
if [[ ${1:-} == sanitized ]]; then flags=(-O1 -g -fsanitize=address,undefined); fi
xcrun clang++ -arch arm64 -std=c++20 -fobjc-arc -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers "${flags[@]}" -DDIRECT_COMPOSE_TEST -framework Foundation -framework IOSurface -framework Metal -framework MetalFX -framework CoreVideo -framework CoreGraphics -framework ImageIO -framework UniformTypeIdentifiers -framework CoreFoundation -isystem ../direct-mode-008-staging/sdk -I"$src" -I"$m/daemon" -I"$m/protocol" StereoLeases.mm DirectSwapSets.mm DirectSwapSetsTest.mm "$src/compositor.mm" "$m/daemon/foveation.cpp" -o "$tmp/composed"
"$tmp/composed"
