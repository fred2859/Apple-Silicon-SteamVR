#!/bin/zsh
set -eu
cd "$(dirname "$0")"
app="${MVR_STATUS_STAGE:-$HOME/Library/Caches/MacOS27SteamVR/SteamVR Native Status.app}"
mkdir -p "$app/Contents/MacOS"
obj=$(mktemp -d)
trap 'rm -f "$obj/panel.o" "$obj/runtime-video.o"; rmdir "$obj"' EXIT
xcrun clang++ -std=c++17 -fobjc-arc -DHUD_PANEL -target arm64-apple-macos13.0 -O2 -c IndexPanel.mm -o "$obj/panel.o"
xcrun clang++ -std=c++20 -target arm64-apple-macos13.0 -O2 -c RuntimeVideoNative.cpp -o "$obj/runtime-video.o"
xcrun swiftc -swift-version 5 -O -target arm64-apple-macos13.0 Status.swift ApplicationVideoSettings.swift DirectDisplay.swift WindowsMenu.swift VideoSettingsBridge.swift LocalSettingsHost.swift RuntimeVideoAuthority.swift NativeApplicationCatalog.swift -import-objc-header NativeBridge.h "$obj/panel.o" "$obj/runtime-video.o" -lc++ -framework IOKit -framework CoreGraphics -o "$app/Contents/MacOS/SteamVRNativeStatus" -framework AppKit -framework WebKit
cat > "$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>CFBundleExecutable</key><string>SteamVRNativeStatus</string><key>CFBundleIdentifier</key><string>local.mvr.status</string><key>CFBundleName</key><string>SteamVR Native Status</string><key>CFBundlePackageType</key><string>APPL</string><key>CFBundleShortVersionString</key><string>0.1</string><key>NSHighResolutionCapable</key><true/></dict></plist>
PLIST
mkdir -p "$app/Contents/Resources"
cp local-settings-server.py local-settings.js live-settings-shim.js video-rows.js integrated-video.js "$app/Contents/Resources/"
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
test "$(lipo -archs "$app/Contents/MacOS/SteamVRNativeStatus")" = arm64
if [[ -n "${MVR_STATUS_STAGE:-}" ]]; then exit 0; fi
open -a "$app"
echo "PASS signed ARM64 diagnostic HUD launched at $app"
