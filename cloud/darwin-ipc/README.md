# Darwin control and native handles

`make -C cloud/darwin-ipc test` runs the portable wire and ownership tests.
On Apple silicon with the macOS SDK installed, run
`make -C cloud/darwin-ipc apple` to build the arm64 Objective-C++ adapter and
the signed smoke test. The target uses `xcrun --sdk macosx clang++`, C++20,
ARC, and the macOS 14.0 deployment target. It links Foundation, IOSurface,
and Metal. Use `make -C cloud/darwin-ipc apple-test` to test a locally scoped
anonymous connection, reject a mismatched code identity, exchange IOSurface
and shared-event objects, and check disconnect cleanup. The test uses an
ad hoc signature with its exact code-directory hash and requires a Metal device.

The SDK build, Apple smoke test, and two-process registration remain
unverified in the Linux workspace.

## Named service

Configure the existing launchd job to advertise its app-specific
`MachServices` name. The server creates
`serverWithMachService:clientIdentity:route:handler:error:` and calls
`resume`. The client connects to the same service name with
`clientWithMachService:serverIdentity:error:`. Use the expected peer's
Apple Team ID and exact signing identifier to construct each identity.
Both sides set the code-signing requirement before resuming the connection.
A signing mismatch is delivered as an XPC disconnection or transport failure.
The server factory for anonymous endpoints pins an exact CDHash and admits
requests from its own process only.

Import `<steamvr_cloud/darwin_ipc/control.h>` from Objective-C or Objective-C++.
Add `cloud/darwin-ipc/include` to the include path and link
`cloud/darwin-ipc/.build/libsteamvr_cloud_darwin_control.a` with
`-framework Foundation -framework IOSurface -framework Metal`.
Use the route manager's session and epoch in `openSession:epoch:route:reply:`.
The server handler must authorize the route, including its session and
generation, before returning success. The route selector is 1 for Index
native, 2 for physical PICO, and 3 for Index through an external PICO route.

The client permits one outstanding request. Completion can arrive on an XPC
queue or inline for local validation and backpressure. If the caller's
deadline expires, invalidate the client. Reopen on a new connection with
a greater epoch. Server callbacks run serially. The handler receives close
as a control request and receives a disconnect callback for an open session
on interruption or invalidation. It must stop admission immediately and
keep resource references through actual GPU completion or quarantine. Call
`invalidate` on the server before disposing of its handler.

## Request and ownership

Requests reuse the 48-byte little-endian SVRC header with exact v1.0, zero
flags, and total byte length. Kinds 2–6 identify open, register slot, submit,
release and close. A u32 selector identifies the route on open and the slot
on registration, submission, and release, and is zero on close. Application
metadata on slot commands is bounded to 1024 bytes. An authenticated
connection owns at most one active session on the selected route. Accepted
epochs increase across connections for the server lifetime, sequences
increase within each epoch, and a slot must be registered by the owning
connection before submission or release.

Registration carries two IOSurface objects in eye order and two
`MTLSharedEventHandle` objects in ready and retired order, directly through
the system’s secure XPC coders and narrowly scoped class allowlists. The
adapter checks separate nonplanar BGRA surfaces with matching dimensions
and strides and bounds the allocations. The handler validates metadata,
Metal device and timeline identity, frame pairing, and GPU leases. It can
return `SVRCControlBusy` or `SVRCControlWrongPhase` for a retry. A successful
release request does not change the slot's registration or authorize reuse
without the handler's retirement validation. Use XPC for the native handle
objects and the byte buffer for scalar metadata.

The dispatcher commits a request sequence and any ownership change after the
handler returns `SVRCControlOK`. A retryable or rejected result must leave no
admitted work, resource ownership changes, or timeline side effects.

[Apple code-signing requirements](https://developer.apple.com/documentation/foundation/nsxpcconnection/setcodesigningrequirement%28_%3A%29) · [Metal shared event handles](https://developer.apple.com/documentation/metal/mtlsharedeventhandle) · [IOSurface](https://developer.apple.com/documentation/iosurface/iosurface)
