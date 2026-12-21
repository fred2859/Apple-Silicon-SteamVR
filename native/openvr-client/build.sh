#!/bin/zsh
set -eu
D="${0:A:h}";R="${D:h:h}"
mkdir -p "$D/build"
cp "$R/upstream/MetalVR/build/native-loader/src/loader/libopenxr_loader.dylib" "$D/build/"
xcrun clang++ -arch arm64 -std=c++20 -O2 -fobjc-arc -fvisibility=hidden -dynamiclib -I"$D/sdk" -I"$R/upstream/MetalVR/external/OpenXR-SDK/include" -I"$R/upstream/MetalVR/protocol" "$D/client.mm" -L"$D/build" -lopenxr_loader -Wl,-rpath,@loader_path -framework Metal -framework Foundation -framework CoreGraphics -framework CoreText -Wl,-install_name,@rpath/libopenvr_api.dylib -o "$D/build/libopenvr_api.dylib"
codesign --force --sign - "$D/build/libopenvr_api.dylib"
file "$D/build/libopenvr_api.dylib"
