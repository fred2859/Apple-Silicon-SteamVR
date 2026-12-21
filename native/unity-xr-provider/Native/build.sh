#!/bin/zsh
set -eu
X="${0:A:h:h}"
P="${X:h:h}"
S="$P/upstream/MetalVR"
D="$P/research/reference/displayxr-unity/native~/unity_pluginapi"
OUT="$X/Assets/Plugins/macOS"
mkdir -p "$OUT"
cp "$S/build/native-loader/src/loader/libopenxr_loader.dylib" "$OUT/"
xcrun clang++ -arch arm64 -std=c++20 -O2 -fobjc-arc -dynamiclib -fvisibility=hidden \
 -I"/Applications/Unity/Unity-6000.2.9f1/Unity.app/Contents/PluginAPI" -I"$X/Native/headers" -I"$S/external/OpenXR-SDK/include" \
 -L"$OUT" -lopenxr_loader -Wl,-rpath,@loader_path -framework Foundation -framework Metal -framework CoreGraphics -framework ImageIO \
 "$X/Native/provider.mm" -o "$OUT/libMVRXRProvider.dylib"
codesign --force --sign - "$OUT/libMVRXRProvider.dylib"
file "$OUT/libMVRXRProvider.dylib"
