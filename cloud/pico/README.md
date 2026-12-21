# PICO external-route contract

Both live routes are blocked for PICO Connect 10.6.6 and 10.6.7. The available repository material covers synthetic settings and cadence. The cloud library exercises a separately named synthetic session and a bounded host-side handoff. The existing route manager must issue the session ID, epoch, revision and route. It retains discovery, device ownership, real resource leases, settings writes and presentation. [Integration design](../../docs/native-steamvr-pico-design.md)

## Build and import

```sh
make -C cloud/pico test
```

This compiles a C++20 static library and tests with the standard library and threads. Run `make -C cloud/pico` to build `.build/libsteamvr_pico.a` on its own. Use `cloud/pico/include` and the repository's `include` directory on the include path. Import `steamvr_cloud/pico/session.hpp` for the session, `steamvr_cloud/pico/inventory.hpp` for the build review, and `steamvr_cloud/pico/apple_video.hpp` for the local Apple codec query. The macOS build links VideoToolbox and CoreMedia through the platform SDK.

## Session and handoff

1. Use `review_live(route, build)` to check the inventory without changing any state. `discover_live` also checks the supplied route binding and applies the transition. It returns the missing prerequisite mask for each blocked build and creates no active session. A fully reviewed inventory would still require a live adapter.
2. A test calls `discover_synthetic(binding, "synthetic:fixture")`, then `pair_synthetic(binding)`. A synthetic fixture has an explicit `synthetic:` label and carries no PICO Connect build identity. There is no active session before discovery. Advancing the epoch revokes the previous scope immediately. A failed discovery for that newer scope leaves the session idle and consumes the epoch.
3. Call `negotiate_synthetic` with an offer and an effective readback. Declare units for encode and decode separately, a list of actually compatible pairs, and the effective rates emitted by the fixture. The selected pair needs an exact match and the selected rate needs an exact rational match. The oracle defines settings preferences and UI visibility, including the hidden Index selector for physical PICO. The synthetic contract freezes the effective readback in each epoch independently of preferences. [Offline oracle behavior](../../tools/README.md)
4. Call `start_synthetic`. `enqueue` accepts opaque bytes for negotiated channels and records the caller's per-channel sequence and optional host-clock sample and target timestamps. Producers start at sequence 1 or later and strictly increase it per channel. The caller projects timestamps into the shared host clock before enqueueing. Transport bytes are synthetic fixture data. The contract defines channel and direction, with no vendor serialization. The physical route requires tracking toward the host and video toward the endpoint. The external Index fixture requires tracking and video toward the endpoint plus a decoded-output channel back to the host. Control, clock, audio, haptics and presentation channels are individually negotiated.
5. `acquire` transfers the oldest pending packet with a terminal ticket. Call `complete` once after terminal handling. That operation only releases the local reservation. There is one in-flight packet per channel and the ticket is scoped to its queue instance, binding, channel and sequence. An accepted packet counts against the packet and byte budgets through completion. Full queues return `backpressure` without advancing the sequence or removing data. The producer can retry after space becomes available. Consume acquired bytes through the existing host outside the session mutex. When the scope is revoked, bytes already handed out remain the host's responsibility until it cancels or retires them. A later completion cannot affect the replacement scope.
6. `begin_drain` stops enqueues and acquires, removes pending packets and clears the effective rate. Complete outstanding tickets before `finish_drain`. Call `revoke` on detach, loss or an immediate switch, including a switch back to native Index. It invalidates the binding, clears all pending work and discards synthetic state. The host handles physical cancellation and quarantine. Old bindings remain stale and future sessions need a strictly newer owner-issued epoch.

The bounds in `session.hpp` apply to synthetic host handoff. Review actual PICO limits against each authorized build. The portable harness copies payloads and may allocate. Keep it off real-time compositor threads. Device presentation requires independent downstream evidence.

## Evidence inventory

The executable inventory is grouped by `BuildInventory::version` and keyed by `(build, route, prerequisite)`. Each row records the state, source reference, precise locator, observation and UTC review date. `missing` records the outstanding prerequisite. `offline_reference` points to repository models available in this checkout. `reviewed` requires a source reference, locator, observation and review date. Duplicate or invalid prerequisite rows fail closed. Neither offline references nor missing rows satisfy any live prerequisite. [Executable inventory](src/inventory.cpp)

For a future authorized artifact, maintain one audit record per examined component and build. Use a redacted, stable source reference and keep the underlying authorized artifact or capture in its approved store.

| Field | Value to record |
| --- | --- |
| `id`, `referenceBuild`, `route`, `prerequisite` | Stable record ID, exact build, affected route and gate row |
| `artifactIdentity`, `architecture`, `sourceOrSymbol`, `owningModule` | Approved artifact reference and digest, architecture, versioned source location or symbol, and module name |
| `condition`, `inputs`, `sideEffects`, `outputs`, `failure` | Observed activation, interface contract, mutations, results and errors |
| `macLocation`, `evidence`, `test` | Mac integration location or explicit unknown, redacted source/capture locator and observation, independent regression check |
| `status`, `blocker`, `reviewedAtUtc` | Missing, mapped, implemented, component-tested, device-verified or blocked, outstanding dependency and date of authorized review |

Record release provenance, architecture, bundles, modules, exports, dependencies, helpers, entitlements and resources separately for Windows and Mac when the artifacts are available. Map them by behavior and record unknowns. The exact authorized Windows and Mac release artifacts and source for 10.6.6 and 10.6.7 are unavailable here. No module inventory, hashes, exports, binaries, protocol captures, device identifiers or source-line counts are recorded.

| Route | Build | Live status | Available basis |
| --- | --- | --- | --- |
| Physical PICO | 10.6.6 | Blocked | Repository settings and session timing oracles with synthetic inputs |
| External Index through PICO | 10.6.6 | Blocked | Repository settings and session timing oracles with synthetic inputs |
| Physical PICO | 10.6.7 | Blocked | Repository settings and session timing oracles with synthetic inputs |
| External Index through PICO | 10.6.7 | Blocked | Repository settings and session timing oracles with synthetic inputs |

The records are independent by build and route. Each requires the following evidence before live integration.

| Prerequisite | Missing qualification |
| --- | --- |
| Authorized build and Mac modules | Exact release artifacts, signatures and architecture, Mac executable/module/helper inventory and entitlements. Obtain the existing `pico-connect`, external-driver-host and Direct Display integration sources and compare the authorized Windows `driver_pico.dll` and `ps_steamvr_driver_sdk.dll` interfaces and callbacks against the Mac modules. |
| Endpoint and ownership | Supported physical USB/wireless discovery and pairing, PICO OS display ownership and detach events. For external Index, establish a supported PICO endpoint, preserve the actual Index identity, prove driver handoff ownership and obtain decoded output for existing Direct Display. |
| Effective settings and clock | Record per-route write/readback and rollback for supported settings, session-locked modes, actual display rates, and readback revision consistency. Measure clock conversion and prediction stages through both paths, including reconnect and discontinuities. |
| Pose | Establish authorized pose ingress, head/hand spaces and identity, sample and predicted timestamps, input edges, and delivery through the intended driver path. |
| Audio | Establish game audio and microphone endpoints, formats, direction, timestamps, resampling, mute, synchronization and echo behavior. |
| Video and decoder | Establish real display handoff, compatible encode/decode sizes and units, codecs and profiles, framing, color/range/layout, ordering, keyframes, loss behavior and timing. Verify physical headset decode and presentation or returned external Index decode, correction and scanout through the existing owner. |
| Driver and haptics | Verify exact build entry points, capabilities, submission/presentation and shutdown lifecycle, annotated resource ownership and controller targets, timing and reverse haptic delivery. |

## Local Apple query

On macOS 10.13 or later with a compatible SDK, `query_hardware_decode` calls `VTIsHardwareDecodeSupported` for H.264 or HEVC. The result is local codec-level hardware availability. A real PICO route additionally requires evidence for codec profile and format, dimensions, decode output access, negotiated transport and downstream presentation. Linux tests cover the `unavailable` fallback. macOS compilation and runtime checks are pending. [VideoToolbox API](https://developer.apple.com/documentation/videotoolbox/vtishardwaredecodesupported%28_%3A%29)
