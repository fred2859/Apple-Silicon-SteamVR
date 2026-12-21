# Metal stereo handoff

The pool binds validated stereo IOSurfaces and Metal timelines to existing `core::Service` route grants and producer/reader leases. The operating system view is an arm64 macOS Objective-C++ adapter. The portable state machine uses C++20 and has a Linux test. Display, compositor policy, tracking, and route-control ownership stay with the existing Mac integration. [Design](../../docs/native-steamvr-pico-design.md)

## Build

```sh
make -C cloud/metal test
```

The portable archive is `cloud/metal/.build/libsteamvr_cloud_metal.a`. Add `cloud/metal/include`, `cloud/core/include`, and the repository `include` directory to the include path. Link the core and Metal contract archives and the platform thread library. Import `steamvr_cloud/metal/stereo_pool.hpp` for the pool. On Apple silicon, `make -C cloud/metal apple` also builds the Objective-C++ adapter and the `metal_ipc_smoke` executable. Import `steamvr_cloud/metal/apple_stereo.h` and link the built `apple_stereo.o` with Foundation, IOSurface, and Metal. The native harness additionally uses [authenticated Darwin IPC](../darwin-ipc/README.md).

## Scope and lifetime

1. Construct the pool with the current `RouteGrant`, session and epoch, a pool revision, the exact `MTLDevice.registryID`, and the number of stereo slots configured on the core service. Register every slot before admission. Each registration describes the exact left and right surfaces and their shared BGRA8 layout, actual allocation bytes, and two event baselines. Registrations are immutable and bounded to 16 slots, 128 MiB per eye and 512 MiB total. A surface ID can appear in only one eye of the pool.
2. The producer adapter creates two packed IOSurfaces and separate `MTLSharedEvent` objects per slot. The importer resolves the negotiated GPU by registry ID and validates the native IOSurface objects before creating views on that device. Native handles are transported as checked NSXPC objects. Each event starts at an exclusive baseline determined by slot and direction. Registration requires exact values, which exposes a swapped or aliased timeline during import. Both sides validate geometry and the compositor independently samples the imported events.
3. Reserve a producer lease with an increasing frame ID, a target on the host clock, and the existing pose sample sequence. The returned frame binds both eyes to the pool, slot and timeline values. `submit` checks that the previous ready and retirement values are still current. The producer writes both views in one command buffer. The adapter encodes a wait on the already-met prior retire value, records the supplied commands and signals the new ready value at the end.
4. A producer `Completed` command status plus the exact ready event admits a reader. A signaled event by itself leaves the lease pending. The compositor obtains a reader lease, encodes a wait for the already-met ready value, records both-eye consumption, and signals the retire event in its command buffer. The compositor checks completion status and both timeline values before the lease enters output ownership. Production encode blocks are responsible for encoding both eyes and returning before commit. They should leave commit and event signals to the adapter.
5. Call `release_output` after the final output consumer has finished accessing the slot. The slot becomes reusable only after that acknowledgment and another check of the same frame's event values. An older epoch, pool revision, slot or sequence cannot retire a new frame. The adapter uses completion handlers and already-satisfied GPU fences; the harness bounds its CPU control and GPU completion waits separately.
6. The existing route owner invalidates the pool and its native slots on route loss, disconnect, timeout, event mismatch, or GPU error. It drains the service and keeps quarantined allocations alive across route changes. The pool remains closed to new work and an exact, subsequently verified callback may retire only the access attached to its old receipt. Unverified access remains quarantined. A replacement pool requires fresh IOSurfaces and events. Device removal is reported separately from other command errors.

The portable tests drive both timely and reordered slot completions, failed gates, pre-signaled events without GPU completion, device loss, quarantine through epoch replacement and exact late retirement. They use fixture handles and GPU results. macOS command execution and IPC handle import require the native check below.

## Two-process arm64 integration

Run on Apple silicon with macOS 14 or later, the macOS SDK, a logged-in GUI user, and an Apple-issued signing identity present in that user's keychain. Both subprocesses use the same exact signing identifier and Apple Team ID for mutual XPC validation. To see locally installed code-signing identities, run `security find-identity -v -p codesigning`.

```sh
make -C cloud/metal apple
STEAMVR_METAL_SIGN_IDENTITY='Apple Development: Name (CERTIFICATE_TEAM)' \
STEAMVR_METAL_TEAM_ID='TEAMID1234' \
make -C cloud/metal mac-integration
```

Replace the example identity and Team ID with the authorized pair. The runner signs a temporary copy of the executable and verifies the Team ID. It loads one uniquely named per-user LaunchAgent for a Mach service and runs the producer as a separate process. The first session sends two offscreen frames through a single reused stereo slot. The compositor uses its imported texture views to blit one pixel from each eye and checks two different ordered color pairs before returning retirement. The second session disconnects a producer after submit and before GPU completion. The runner requires the compositor's `QUARANTINED epoch=2` result. IPC and GPU completion waits have deadlines. On exit the runner unloads the exact temporary service and removes its files. If unloading fails, it retains the service files and prints the command to retry. Other failures surface the compositor log.

An Apple silicon execution of this harness qualifies only the offscreen Metal/IOSurface path it exercised. Device-loss and route-replacement scenarios are covered by the Linux ledger fixtures. This workspace has verified Linux behavior; native compilation and a macOS run are pending.
