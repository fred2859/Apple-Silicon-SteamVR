# Native OpenVR and OpenXR front ends

Build from the repository root. The SDK headers are checksum-pinned and cached outside the tracked source.

```sh
make -C cloud/frontends fetch
make -C cloud/frontends test
```

On arm64 macOS with the command-line tools and Python 3, use the native compiler explicitly.

```sh
make -C cloud/frontends fetch
make -C cloud/frontends CXX="$(xcrun --sdk macosx --find clang++)" test
```

On Linux, `make -C cloud/frontends loader-test` uses the installed Khronos loader `libopenxr_loader.so.1`. On arm64 macOS with a compatible loader, use `make -C cloud/frontends CXX="$(xcrun --sdk macosx --find clang++)" loader-test OPENXR_LOADER=/absolute/path/libopenxr_loader.dylib`. This test supplies a scoped `XR_RUNTIME_JSON` with a relative library path. It leaves runtime discovery settings alone. The smoke test requests the unavailable Metal extension once to verify the loader rejects it.

## OpenVR

The native build emits `libopenvr_api.dylib` with install name `@rpath/libopenvr_api.dylib`. It exports legacy and current init entry points, shutdown, init token, interface lookup, runtime path, presence, and error text. `VRClientCoreFactory` accepts exact `IVRClientCore_003`. For integration, the existing Mac client installs its in-process `IVRClientCore_003` instance with `ASVR_InstallOpenVRBackend` before initialization. Keep that instance and all callbacks alive for the library lifetime. Callbacks are serialized and may not reenter the bridge. Backend interface and FnTable identifiers are exact and independent. A backend that implements a C++ interface alone must reject the corresponding FnTable name. Failed initialization keeps the token inactive. Cleanup revokes the token before calling the backend.

The dynamic-library test covers symbols, the versioned C++ factory, a C FnTable call through public declarations, runtime path sizing, failed initialization, shutdown, and stale lookup. It supplies a local fixture with an explicit synthetic function table. The shipping Mac client must supply actual versioned implementations, signed distribution, runtime discovery, and connection lifecycle.

## OpenXR

The native build emits `libasvr_openxr.dylib` and `asvr_openxr.json`. With standalone defaults, negotiation exposes OpenXR 1.0 instance and path handling, event polling, result and type names, and a no-device system query. The application receives explicit errors for an unavailable HMD, unknown extension, system ID, or child handle. The default runtime advertises no display or graphics binding.

An existing native OpenXR runtime can register its `xrGetInstanceProcAddr` using `ASVR_InstallOpenXRBackend` before the first lookup or successful loader negotiation. Supply its implemented inclusive API range and keep the dispatch alive for the library lifetime. After registration, all commands are delegated to that dispatch without any standalone fallback. The host owns graphics extension advertisement, Metal device and image lifetimes, sessions, action and swapchain handling, frame scheduling, and graphics integration. The standalone smoke executable tests loader discovery and the explicit no-device path. A separate ABI test uses a fixture dispatch to verify configuration freeze and dispatch failure propagation.

Linux validated the shared library entry points and the local Khronos loader for the standalone runtime. Apple SDK compilation, native loader discovery, device-backed dispatch and platform signing still need Mac qualification.
