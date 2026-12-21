#!/bin/zsh
set -eu
D="${0:A:h}"; P="${D:h:h:h}"
A="$P/research/offline-reconciliation/20261208-bridge/vr_offline_bridge_reconcile_20261208"
cd "$D"
mkdir -p bin tests
xcrun clang++ -arch arm64 -std=c++20 -O2 -Wall -Wextra -Werror -fno-fast-math -ffp-contract=off -isystem "$P/native/external-driver-host/sdk" -I"$A/pico-driver/src" source/AbiContract.cpp -o bin/abi-contract
test "$(lipo -archs bin/abi-contract)" = arm64
codesign --verify --strict bin/abi-contract
bin/abi-contract | tee tests/contract.log
