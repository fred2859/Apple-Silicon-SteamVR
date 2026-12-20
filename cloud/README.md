# Cloud development and Mac handoff

These libraries and probes are independently importable. The shared C++20 types in [contracts.hpp](../include/steamvr_cloud/contracts.hpp) name routes, sessions, epochs, revisions and exact rates. They carry no authority to own a display or input device. The [master design](../docs/native-steamvr-pico-design.md) defines the integration and acceptance gates.

Run from the root of the checkout with GNU Make, a C++20 compiler and Python 3.

```sh
make -C cloud test
make -C cloud abi
```

The first command builds the portable libraries, exercises their interaction and runs the inherited 42 offline oracle tests. The second downloads only checksum-verified pinned public headers and runs selected API probes and OpenXR negotiation tests. Individual workstream READMEs describe interfaces and isolated checks.

| Workstream | Importable milestone | Required Mac evidence |
| --- | --- | --- |
| Core | [Wire codec, shared memory and lock-free handoff, lifecycle and leases, IOSurface rights adapter](core/README.md) and [public ABI checks and negotiation](abi/README.md) | Signed service and authenticated Mach/XPC integration, macOS atomic qualification and texture pools, actual shared-event and output retirement, existing loader and driver integrations |
| PICO | [Versioned evidence inventory, gated external-route and bounded channel handoff](pico/README.md) | Authorized matched 10.6.6 and separate 10.6.7 packages/captures, existing native PICO/driver host, verified pose ingress/decoded output, transport, audio/video and physical feedback |
| Settings and cadence | [Revisioned collision timing and neutral settings model](settings/README.md), [rational scheduling and trace audit](timing/README.md) | Existing game and UI host integrations, supported storage and callbacks, authorized reference appearance/behavior, real timing and presentation traces |

The branch starts with the offline oracle commit `3791d7513384c05f361881787288c44891801107`, whose ancestor on `main` is `4ae3470e8ed55a19d359f4c7e7d7dab71f074a27`. Both original branches retain their separate roles. Mac integration should compare these libraries with the existing implementation, connect only the required contracts to existing owners, and execute the hardware and loader checks from the design before making compatibility or performance claims.
