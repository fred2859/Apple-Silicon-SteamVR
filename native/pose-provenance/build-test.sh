#!/bin/zsh
set -eu
D="${0:A:h}"; P="${D:h:h}"
cd "$D"
mkdir -p bin tests
xcrun clang++ -arch arm64 -std=c++20 -O2 -fno-fast-math -ffp-contract=off -I"$P/native/external-driver-host/sdk" -I"$P/upstream/MetalVR/protocol" source/PoseContract.cpp -o bin/pose-contract
test "$(lipo -archs bin/pose-contract)" = arm64
codesign --verify --strict bin/pose-contract
bin/pose-contract | tee tests/contract.log
