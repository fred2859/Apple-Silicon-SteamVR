#!/bin/zsh
set -eu
cd "${0:A:h}"
mkdir -p bin tests
xcrun clang++ -arch arm64 -std=c++20 -O2 source/contract.cpp -o bin/contract
bin/contract | tee tests/contract.log
xcrun clang++ -arch arm64 -std=c++20 -O2 -fobjc-arc source/probe.mm -framework Foundation -framework CoreGraphics -framework IOKit -o bin/display-probe
codesign --verify --strict bin/display-probe
test "$(lipo -archs bin/display-probe)" = arm64
