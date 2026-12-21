#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."

sdk008=../pico-connect/direct-mode-008-staging/sdk
output=build/direct-mode-test

shasum -a 256 -c sdk/sha256.txt
printf '%s  %s\n' 2d0f91ea9bfe0ef1a60d0010f7a8fb8b4ce8bed759803c135ce4f185bdf4a9ab "$sdk008/openvr_driver.h" | shasum -a 256 -c -

flags=(-arch arm64 -std=c++20 -O2 -fvisibility=hidden)
if [[ ${1:-} == --sanitize ]]; then
    flags+=(-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all)
    output+=-sanitized
fi

for mode in 008 009; do
    sdk=sdk
    extra=()
    if [[ $mode == 008 ]]; then
        sdk=$sdk008
        extra=(-DMVR_HOST_DIRECT008)
    fi
    echo "Full host SDK $mode"
    package="$output/standard$mode/mvr_fixture"
    mkdir -p "$package/bin/osxarm64" "$package/resources"
    cp -p source/package/driver.vrdrivermanifest "$package/"
    cp -p source/package/resources/test.txt "$package/resources/"
    clang++ "${flags[@]}" ${extra[@]+"${extra[@]}"} -I"$sdk" source/host.cpp -o "$output/standard$mode/host"
    clang++ "${flags[@]}" -I"$sdk" -dynamiclib source/fixture.cpp -o "$package/bin/osxarm64/driver_mvr_fixture.dylib"
    "$output/standard$mode/host" "$package"
    clang++ "${flags[@]}" -I"$sdk" tests/DirectModeHost.cpp -o "$output/host$mode"
    clang++ "${flags[@]}" -I"$sdk" -dynamiclib tests/DirectModeProvider.cpp -o "$output/provider$mode.dylib"
    "$output/host$mode" "$output/provider$mode.dylib"
done

"$output/host008" "$output/provider009.dylib" --different-sdk
"$output/host009" "$output/provider008.dylib" --different-sdk
