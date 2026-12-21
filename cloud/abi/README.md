# Public API probes and OpenXR negotiation

Run with a C11 compiler, a C++20 compiler, GNU Make, curl and a SHA-256 checksum tool.

```sh
make -C cloud/abi fetch
make -C cloud/abi test
```

`fetch` downloads the pinned public headers into the ignored `.build/headers` directory. It checks the digest before retaining a download and validates existing files before reuse. To use an existing copy, pass `PINNED_HEADERS=/absolute/path` to `test` with the same directory layout. The tests recheck every header.

- The OpenVR client C++ probe verifies the five version strings, selected member signatures, tracking and event layouts, and an initialization error value. The independent C probe verifies selected function-table slot offsets and prototypes against the C header. [Valve OpenVR 1.14.15](https://github.com/ValveSoftware/openvr/tree/0eb70325a4ea3edca2a0ff8aefa631f2529e6eb7/headers)
- The Direct008 probe verifies the two-eye array signature, present signature and layout of selected texture and pose fields. [Valve OpenVR 1.26.7](https://github.com/ValveSoftware/openvr/blob/751538d6cbde9d060e5906c1d45c8cedeaf0ee18/headers/openvr_driver.h)
- The OpenXR check compiles against the loader runtime and layer signatures. It tests the negotiation helper with a local dispatch fixture, struct tags/versions/sizes, incompatible API and interface versions, and unchanged output on failure. [Khronos OpenXR SDK 1.1.46](https://github.com/KhronosGroup/OpenXR-SDK/tree/7f9285bce1ce8b69bb75554bf788666579d0c35e/include/openxr)

Compile `openxr_negotiation.cpp` into the existing runtime and call `negotiate_runtime` from its exported entry point. Pass the implemented inclusive API range for a single major version and the runtime's actual `xrGetInstanceProcAddr` function. The helper chooses the highest API version in the intersection and publishes dispatch on success. Loader discovery, the library manifest and graphics negotiation belong to the runtime.

These probes cover selected POSIX declarations. Native arm64 caller/callee vtable checks, signed dylib exports, the real OpenXR loader, Metal sessions and additional historical interfaces require the Mac checkout and SDK.
