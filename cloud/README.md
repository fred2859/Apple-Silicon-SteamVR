# Cloud development and Mac handoff

These libraries and probes are independently importable. The shared C++20 types in [contracts.hpp](../include/steamvr_cloud/contracts.hpp) name routes, sessions, epochs, revisions and exact rates. They carry no authority to own a display or input device. The [master design](../docs/native-steamvr-pico-design.md) defines the integration and acceptance gates.

Run from the root of the checkout with GNU Make, a C++20 compiler and Python 3.

```sh
make -C cloud test
make -C cloud abi
make -C cloud frontends
make -C cloud loader
```

The first command builds the portable libraries, exercises their interaction and runs the inherited 42 offline oracle tests. The ABI and front-end targets use checksum-verified public headers. The final command runs the OpenXR runtime through the installed Khronos loader with a process-scoped manifest.

| Workstream | Importable milestone | Required Mac evidence |
| --- | --- | --- |
| Core | [Wire codec, shared memory, lifecycle and leases](core/README.md), [authenticated Darwin control and object handoff](darwin-ipc/README.md), and [public ABI checks](abi/README.md) | Integrating the login agent and signed host identities, authenticating route grants, macOS atomic qualification and native handle-transfer tests |
| PICO | [Versioned evidence inventory, gated external-route and bounded channel handoff](pico/README.md) | Authorized matched 10.6.6 and separate 10.6.7 packages/captures, existing native PICO/driver host, verified pose ingress/decoded output, transport, audio/video and physical feedback |
| Metal | [Device-matched stereo surfaces and completion-based retirement](metal/README.md) | Signed two-process Mac qualification, integration with the existing compositor, and downstream display evidence |
| Settings and cadence | [Route-aware desktop and overlay settings](settings-ui/README.md), [IOSurface overlay rendering](settings-overlay/README.md), [revisioned collision timing](settings/README.md), and [rational scheduling and trace audit](timing/README.md) | Live settings owner, overlay composition and input, supported game callbacks, and real timing and presentation traces |
| VR front ends | [OpenVR client library and OpenXR development runtime](frontends/README.md) | Signed arm64 exports, real native loader discovery, and device-backed host implementations |

## macOS qualification

Run these targets from the checkout on Apple silicon with the macOS SDK. Use macOS 14 or newer for the signed XPC adapters. Keep each smoke test scoped to the local development environment.

```sh
make -C cloud/darwin-ipc apple-test
make -C cloud/metal apple
make -C cloud/settings-ui mac-app
make -C cloud/settings-ui mac-run
make -C cloud/settings-overlay apple-test
make -C cloud/frontends fetch
make -C cloud/frontends CXX="$(xcrun --sdk macosx --find clang++)" test
```

The Metal README gives the signing and launchd commands for the two-process offscreen test. With an arm64 OpenXR loader available, repeat the loader check on macOS using `make -C cloud/frontends loader-test OPENXR_LOADER=/absolute/path/libopenxr_loader.dylib`.

The branch starts with the offline oracle commit `3791d7513384c05f361881787288c44891801107`, whose ancestor on `main` is `4ae3470e8ed55a19d359f4c7e7d7dab71f074a27`. Both original branches retain their separate roles. Mac integration should compare these libraries with the existing implementation, connect only the required contracts to existing owners, and execute the hardware and loader checks from the design before making compatibility or performance claims.
