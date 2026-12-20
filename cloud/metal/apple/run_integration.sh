#!/bin/bash
set -euo pipefail

if [[ $# != 3 || ! -x "$1" || -z "$2" || ! "$3" =~ ^[A-Z0-9]{10}$ ]]; then
    printf '%s\n' 'Supply the arm64 harness, a local Apple code-signing identity, and its 10-character Team ID.' >&2
    exit 1
fi

identity=$2
team=$3
user_id=$(id -u)
domain="gui/$user_id"
launchctl print "$domain" >/dev/null
work=$(mktemp -d "${TMPDIR:-/tmp}/steamvr-metal.XXXXXXXX")
service="org.steamvrcloud.metal-integration.$user_id.$$"
signing_id='org.steamvrcloud.metal-integration'
binary="$work/metal_ipc_smoke"
plist="$work/agent.plist"
server_log="$work/server.log"
bootstrapped=0

cleanup() {
    result=$?
    if [[ "$bootstrapped" == 1 ]]; then
        if ! launchctl bootout "$domain/$service"; then
            printf 'Could not unload %s. Retained the executable and plist at %s.\n' "$domain/$service" "$work" >&2
            printf 'Retry with: launchctl bootout %q\n' "$domain/$service" >&2
            exit 1
        fi
    fi
    if [[ "$result" != 0 && -f "$server_log" ]]; then
        cat "$server_log" >&2
    fi
    rm -r -- "$work"
    exit "$result"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

cp "$1" "$binary"
codesign --force --sign "$identity" --identifier "$signing_id" "$binary"
codesign --verify --strict "$binary"
actual_team=$(codesign --display --verbose=4 "$binary" 2>&1 | awk -F= '$1 == "TeamIdentifier" { print $2 }')
if [[ "$actual_team" != "$team" ]]; then
    printf '%s\n' 'The selected signing identity does not match the supplied Team ID.' >&2
    exit 1
fi

plutil -create xml1 "$plist"
plutil -insert Label -string "$service" "$plist"
plutil -insert MachServices -json "{\"$service\": true}" "$plist"
plutil -insert ProgramArguments -json '[]' "$plist"
plutil -insert ProgramArguments.0 -string "$binary" "$plist"
plutil -insert ProgramArguments.1 -string server "$plist"
plutil -insert ProgramArguments.2 -string "$service" "$plist"
plutil -insert ProgramArguments.3 -string "$team" "$plist"
plutil -insert ProgramArguments.4 -string "$signing_id" "$plist"
plutil -insert StandardErrorPath -string "$server_log" "$plist"
plutil -lint "$plist"

launchctl bootstrap "$domain" "$plist"
bootstrapped=1
"$binary" producer "$service" "$team" "$signing_id"
/usr/bin/grep -qx 'STEREO VERIFIED epoch=1 frame=1' "$server_log"
/usr/bin/grep -qx 'STEREO VERIFIED epoch=1 frame=2' "$server_log"
"$binary" producer "$service" "$team" "$signing_id" abandon

for attempt in {1..40}; do
    if /usr/bin/grep -qx 'QUARANTINED epoch=2' "$server_log"; then
        cat "$server_log"
        exit 0
    fi
    sleep 0.1
done
printf '%s\n' 'Timed out waiting for the compositor to quarantine the disconnected producer slot.' >&2
exit 1
