#!/bin/sh
set -eu

source_dir="$(cd "$(dirname "$0")" && pwd)"
target_dir="${1:?Pass the destination header directory}"
mkdir -p "$target_dir"
cd "$target_dir"

if command -v sha256sum >/dev/null; then
    check_digest() { sha256sum -c; }
else
    check_digest() { shasum -a 256 -c; }
fi

staged=
trap 'if [ -n "$staged" ]; then rm -f "$staged"; fi' EXIT
while read -r digest path; do
    case "$path" in
        openvr-1.14.15/ivrclientcore.h)
            source="ValveSoftware/openvr/0eb70325a4ea3edca2a0ff8aefa631f2529e6eb7/src/ivrclientcore.h"
            ;;
        openvr-1.14.15/*)
            source="ValveSoftware/openvr/0eb70325a4ea3edca2a0ff8aefa631f2529e6eb7/headers/${path##*/}"
            ;;
        openvr-1.26.7/*)
            source="ValveSoftware/openvr/751538d6cbde9d060e5906c1d45c8cedeaf0ee18/headers/${path##*/}"
            ;;
        openxr-1.1.46/openxr/*)
            source="KhronosGroup/OpenXR-SDK/7f9285bce1ce8b69bb75554bf788666579d0c35e/include/openxr/${path##*/}"
            ;;
        *)
            printf 'Unknown header path: %s\n' "$path" >&2
            exit 1
            ;;
    esac

    if [ -f "$path" ]; then
        printf '%s  %s\n' "$digest" "$path" | check_digest
        continue
    fi

    mkdir -p "$(dirname "$path")"
    staged="$(mktemp "${path}.XXXXXX")"
    curl --fail --silent --show-error --location --proto '=https' --proto-redir '=https' \
        --max-time 30 "https://raw.githubusercontent.com/$source" -o "$staged"
    printf '%s  %s\n' "$digest" "$staged" | check_digest
    mv "$staged" "$path"
    staged=
done < "$source_dir/headers.sha256"
