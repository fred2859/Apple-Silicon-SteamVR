#!/bin/bash
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for mode in -O2 -fsanitize=address,undefined; do
 xcrun clang++ -std=c++20 -fobjc-arc -Wall -Wextra -Werror "$mode" -framework Foundation wake-test.mm -o "$tmp/wake"
 "$tmp/wake"
done
