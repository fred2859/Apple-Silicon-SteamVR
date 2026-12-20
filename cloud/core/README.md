# Cloud core

Build and run the offline C++20 tests with `make -C cloud/core test`. The static
library is `cloud/core/.build/libsteamvr_cloud_core.a`. Include
`<steamvr_cloud/core/wire.hpp>`, `<steamvr_cloud/core/pose_ring.hpp>`, or
`<steamvr_cloud/core/service.hpp>`, add
`cloud/core/include` and `include` to the include path, and link the library
and platform thread support. Set `BUILD_DIR` to place build output elsewhere.

## Pose framing

The codec reads and writes little-endian bytes explicitly. The v1.0 pose
message has a 48-byte header and an 88-byte payload. The header length includes
both. Offsets in the payload table are relative to the start of the payload.

| Header offset | Type | Field |
| ---: | --- | --- |
| 0 | u32 | `SVRC` magic |
| 4, 6 | u16 each | Major and minor version |
| 8, 10 | u16 each | Kind and flags |
| 12 | u32 | Total length in bytes |
| 16, 24, 32, 40 | u64 each | Session ID, epoch, sequence, host nanoseconds |

| Payload offset | Type | Field |
| ---: | --- | --- |
| 0, 4, 8, 12 | u32 each | Device, space, validity, origin revision |
| 16, 24 | u64 each | Sample nanoseconds and target nanoseconds |
| 32 | f32[3] | Position |
| 44 | f32[4] | Orientation in XYZW order |
| 60 | f32[3] | Linear velocity |
| 72 | f32[3] | Angular velocity |
| 84 | u32 | Reserved |

V1.0 uses pose kind 1, zero flags, zero reserved, and finite IEEE 754 binary32
values. Device, space, validity and origin revision are transported as supplied.
Decoding checks the supplied buffer against the declared length. Passing an
explicit `MinorVersionPolicy{negotiated_minor}` lets the decoder accept that
specific later major-1 minor with a complete known prefix and skip its tail.
The service queue accepts exact v1.0 only. Tests verify a complete literal byte
fixture and malformed objects, including an unaligned input buffer.

## Lock-free pose handoff

The fixed-record ring uses lock-free 64-bit release/acquire cursors with a
128-byte alignment and size. Give each endpoint writable access to its own
cursor page and read access to the peer's page. Only the producer can write the
slot region. Initialize both cursors to zero before admitting endpoints in a
new epoch. Bind one thread-confined writer and one reader and keep these
mappings alive until both endpoints stop. Keep reliable buttons and haptics on
their acknowledged channels.

`push` returns `full` without overwriting pending records. `pop` snapshots
the bytes before retiring the slot. Decode the local snapshot with the pose
codec and enforce the current session, epoch and device at the receiving
boundary. Backward peer sequences, impossible distances and producer sequence
exhaustion produce errors. The tests move 50,000 records between threads and
share separate cursor pages with read-only peer mappings between Linux
processes.

`SharedRegion::create` prepares a page-aligned, quota-checked POSIX region
using a random exclusive name and mode 0600. It opens the read-only handle,
unlinks the name and sizes the object. `SharedMapping::map` checks descriptor
size against the negotiated size and quota and uses a shared mapping with the
requested access. Give write descriptors only to authorized owners. The owner
must keep the object size fixed once handed off. The tests verify shared
visibility, true read-only descriptor permissions and mapping lifetime. Use
separate regions for each cursor and the slot array. The existing native
service owns authentication, descriptor transfer, mapping revocation and
macOS atomic qualification.

## Service and stereo leases

Use one `Service` per coordinator. Start with a positive session ID and an
epoch greater than all previous epochs on that service. Call
`begin_negotiation`, `mark_devices_ready`, `mark_display_ready`, then `run`.
Discovery returns a copy of the device IDs from DevicesReady onward, before a
display or route grant is available. A Running grant admits records for its
session and epoch into a bounded FIFO. Enqueue takes a byte snapshot and
accepts strictly increasing positive sequence numbers. A full queue reports
backpressure and allows retry of the same record.

Reserve, submit and complete a producer before claiming reader leases. Each
submission declares its fanout. A reader can complete into output ownership
and release later, or discard after its access ends. Completions and discards
are acknowledgements that the corresponding GPU or external access has ended.
An exact receipt ends its own access once. A duplicate receipt returns
`invalid_lease` and leaves the slot unchanged. The slot becomes available after
all of its rights are retired, including independent readers of the same slot.
The latest submission can supersede an older unclaimed slot. If that producer
is still pending, the retired slot stays quarantined until its exact receipt.

On stop, route switch, crash, sleep or device loss, call `begin_drain` for the
current epoch. It closes admission. A holder of the current grant can still
dequeue. `finish_drain` drops remaining queued records, retires slots and
revokes the grant. Retired slots with outstanding access remain quarantined
across epochs until their exact terminal receipts arrive. A new service
instance has no knowledge of old allocations, so the coordinator must keep its
retirement state while those allocations are in use. The mutex gives queue
operations and lifecycle transitions a single ordering.

Slots account for access to a logical stereo resource. Surface registration
and validation of eye pairing, frame identity, provenance, and GPU timeline
values require integration with the producer and consumers.

## Apple adapter

On macOS, `make -C cloud/core apple` builds the optional
`iosurface_right.o`. Link it with `-framework IOSurface`. It exports an
IOSurface as a scoped Mach send right and can adopt an owned local send right.
Use `release()` to explicitly transfer ownership out of the wrapper. A receiver
can import via `lookup_surface()`, validate the resulting surface, and release
its separately owned reference with `CFRelease`. The caller chooses transport
and message disposition and supplies actual producer and consumer completion
signals. The adapter requires the Apple SDK and is unverified in the Linux tests.
