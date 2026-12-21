#!/bin/zsh
set -eu
cd "${0:A:h}"
R="$HOME/Library/Application Support/MacOS27SteamVR"
APP="$R/LighthousePower.app"
mkdir -p "$APP/Contents/MacOS"
cat > "$APP/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>local.macvr.lighthousepower</string>
<key>CFBundleExecutable</key><string>LighthousePower</string>
<key>CFBundleName</key><string>LighthousePower</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleVersion</key><string>1</string>
<key>NSBluetoothAlwaysUsageDescription</key><string>Control the two configured VR base stations.</string>
</dict></plist>
PLIST
xcrun swiftc -target arm64-apple-macos15.0 LighthousePower.swift -o "$APP/Contents/MacOS/LighthousePower" -framework CoreBluetooth
xattr -cr "$APP"
codesign --force --sign - "$APP"
file "$APP/Contents/MacOS/LighthousePower"
