# Route Console settings surfaces

Route Console is an original AppKit preview and an embeddable in-VR form model.
It uses the existing route, PICO capability, and collision settings types. The
portable controller supplies the same controls and confirmed state to desktop
and overlay hosts.

## Build and run

From the repository root on Linux with GNU Make and g++ 14:

```sh
make -C cloud/settings-ui test
```

On macOS 13 or newer with Apple Silicon and Xcode Command Line Tools:

```sh
make -C cloud/settings-ui mac-app
make -C cloud/settings-ui mac-run
```

The build produces `cloud/settings-ui/.build/RouteConsole.app` for arm64. The
preview starts on AppKit's main thread. Use the route menu to try Native Index,
PICO headset, external Index, or a locked external Index. The Per-app Video tab
has the Advanced Gorilla Tag physics control. PICO Connect exposes the profile,
independent encode and decode size controls, and typed dimensions under Custom.
Overlay preview displays the same interactive scene inside the desktop app.
Preview preference files live in `~/Library/Application Support/Route Console Preview`.

The standalone preview uses synthetic capabilities and simulated settings
acknowledgments. Building the AppKit bundle and operating the app on macOS still
require host verification. The Linux test covers the shared controller,
interactive overlay scene, simulated settings owner, durable preference file
operations, request codec and scoped callback handling.

## Owner integration

Supply a `Snapshot` from the existing settings owner. Populate the proven mode
choices, stream pairs, units and application fields from authoritative readback.
A new attachment has a nonzero session, a nonzero epoch strictly greater than
previous attachments in the same controller, and its own revision stream. Native
SteamVR can show a native Index refresh selector. The external Index selector
appears under PICO Connect. Physical PICO presents confirmed refresh text. On a
locked route, the new preference is visible under After restart while the current
rate and dependent physics still use the active readback.

The controller applies a form action by returning an optional `Request`. The
host forwards it through an authenticated transport, then delivers its reply on
the same UI thread using `receive_reply(Peer::owner, …)`. Scope, endpoint, active
app, request ID, version, expected revision and resulting readback are checked.
On disconnection, tell the controller `transport_unavailable(receipt)` or
`detach(Peer::owner, scope)`. Use an authenticated `receive_snapshot` before
retrying an operation with an ambiguous result.

Use `encode_request`, `encode_reply`, `encode_snapshot` and their paired decoders
for the 4 KiB little-endian settings messages. Each packet starts with a four-byte
magic (`SCRQ`, `SCRP`, or `SCRN`) and two 16-bit version fields. A request carries
a scoped receipt, page and typed patch. An accepted reply carries its receipt,
outcome and effective snapshot. The host supplies the peer role from the signed
connection and calls `dispatch_wire` or dispatches the validated typed request
with `dispatch`. The existing owner implements `Owner::current` and
`Owner::apply`. It rechecks the scope and revision at commit time and completes
its callback after actual apply, restart deferral, or rejection. Stage physics
through `settings::Settings` and complete it at the lifecycle owner's simulation
boundary. Signed service registration and live transport are the host's scope.

`FilePreferences` stores route and endpoint records independently, with one
stream pair per profile and the active saved profile. Its complete-record
compare-and-replace uses an advisory file lock and an atomic same-directory
rename. A separate record fulfills the collision divisor store interface. A
failed or stale commit preserves the old saved record. The preview uses these
files for refresh, stream pairs and physics. Preview app render scale and FOV
are in-session owner fixtures. The live settings owner supplies its own durable
writes and reset behavior. [Settings and collision policy](../settings/README.md)

## Overlay input and display

The existing overlay host creates `Overlay(controller)`, calls `frame(width)`
on its UI thread, and draws each item in pixel coordinates. At pointer release,
map the intersection into that same coordinate space and call `click(width, x,
y)`. Normalize the host surface and pointer to the width returned by the frame.
For focused Custom dimensions, send the keyboard's complete text through
`replace_text`, then call `blur()` when focus leaves. Send requests returned by
buttons or selectors through the same authenticated owner callback. Process draws,
input and readback serially and refresh the surface after each mutation.

Reference appearance and broader settings inventory require the existing UI
hosts and authorized captures for build 27046145 module 6882/xR. Real laser input,
texture presentation, saved hardware readback and live Gorilla Tag response
require integration with their existing owners. [Native design](../../docs/native-steamvr-pico-design.md)
