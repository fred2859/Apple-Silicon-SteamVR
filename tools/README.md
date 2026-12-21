# Offline SteamVR tools

These Python 3 tools use only the standard library. The suites run on synthetic
data without SteamVR, Unity, or a headset. The macOS runtime is maintained
separately.

Run each suite from its own directory. From the repository root:

```sh
(cd tools/steamvr_timing_offline && python3 -B -m unittest -v)
(cd tools/steamvr_pico_oracle && python3 -B -m unittest -v)
(cd tools/steamvr_direct_lifecycle && python3 -B -m unittest -v)
```

## Frame timing analyzer

From `steamvr_timing_offline`, import `analyze_frames` from `frame_timing`. Pass
an iterable of mappings with an integer `slot` and finite timestamps in
milliseconds on the same clock. The timestamp fields are `target_ms`,
`commit_entry_ms`, `commit_return_ms`, `gpu_start_ms`, `gpu_end_ms`, and
`publish_ms`.

Pass `deadlines={slot: target_ms}` to supply authoritative deadlines and detect
missing scheduled slots. Pass `unity_intervals` as `(start_ms, end_ms)` pairs on
the same clock. An omitted capture leaves overlap unknown. An empty capture
gives zero overlap for a valid window.

The analyzer reports missing or invalid data alongside the available timing
metrics. Negative lateness means the event was early. Unity overlap measures
shared time within the commit-entry to GPU-start window. It cannot establish
what caused a delay.

## Settings oracle

From `steamvr_pico_oracle`, import `SettingsOracle` and the route constants from
`settings_oracle`. Initialize the model with `Index`, `PICO 4`, or `Custom` and
supply both initial Index rates. Rates are in Hz and take integers, exact
strings such as `"89.91"`, or `Fraction` values. Native Index choices are 80,
90, 120, and 144 Hz. The Index-via-PICO preference accepts positive rates
independently of the native preference.

For an external or PICO OS session, pass the token from `begin_session` and
the matching owner (`steamvr` or `pico_os`) to `observe_refresh`. Encode and
decode each accept positive integer dimensions and a separate exact slider
value. Advanced settings expose physics rates for divisors 1 through 4.

This model is a test oracle for settings transitions. It provides no headset
support or live refresh measurement.

## Session timing reference

From `steamvr_pico_oracle`, import `SessionTiming` from `session_timing`.
Construct it with the saved collision divisor (1 through 4). Call
`confirm_session(route=..., generation=..., visual_hz=...)` with a route
constant from `settings_oracle`, a strictly increasing nonnegative generation,
and a positive confirmed display rate. Rates and predicted timestamps accept
integers, exact strings, or `Fraction` values.

Call `submit_pose` with the same route, generation, and visual Hz plus
`predicted_seconds` on a common clock within that session. The first matching
pose sets the time origin and publishes zero steps. Later poses accumulate the
elapsed predicted time, count whole collision intervals, and retain the
remainder. The interval is the saved divisor divided by confirmed display Hz.
Duplicate, out-of-order, and mismatched poses leave the current result intact.

A new confirmation, `detach()`, or `lose_authority()` clears the current
publication and any remainder immediately. After a detach or authority loss,
resume with a newer confirmed generation. This reference counts steps on
synthetic timestamps for offline tests.

## Capability-aware stream settings

`stream_settings.StreamSettings` accepts synthetic endpoint capabilities and
a profile when opening a view. The endpoint route controls refresh choices.
The Index, PICO 4, and Custom profiles determine slider aspect. A physical
PICO route and a closed view both hide the Index refresh selector and return
empty refresh options. The Index routes offer declared capabilities among
80, 90, 120, and 144 Hz and save them per endpoint and route.

Declare each stage's unit, supported `Size` values, and compatible
`StreamPair` values in `StreamCapabilities`. Slider choices use exact 9:10
Index or 1:1 PICO 4 and Custom dimensions from compatible pairs. Edit Custom
encode and decode dimensions separately in their declared units. Each edit
must be supported for its stage. A draft may contain an incompatible pair
while either stage is being changed. `save()` requires a compatible pair and
leaves saved inputs, readback, and pending receipts intact on rejection.

`request_readback()` returns a receipt for the latest request. Pass it to
`receive_readback()` with the reported pair and refresh rate. The receipt is
usable once within its endpoint, session, and increasing view generation.
Initial and latest effective readback remain separate from edits and saved
inputs. These capabilities and responses are synthetic test data.

From `tools/steamvr_pico_oracle`, run the focused suite with
`python3 -B -m unittest -v test_stream_settings`.

## Direct008 lifecycle reference

Valve's public `IVRDriverDirectModeComponent_008` interface describes
`SubmitLayer` as an ordered pair of eye textures per layer, with bounds and
optional depth. `Present(syncTexture)` submits the queued layers. See the
[OpenVR v1.26.7 header](https://github.com/ValveSoftware/openvr/blob/v1.26.7/headers/openvr_driver.h#L2869-L2907).

The portable `direct_lifecycle.DirectLifecycle` contract accepts one layer with
full bounds and no depth. Open a session with connection and session identifiers
and an increasing generation. Call `begin_batch()` to obtain a batch ID,
`submit_layer(batch, (left, right))`, then `present(batch, sync_texture=...)`.
An unsupported or second layer rejects that batch. On `BlockingIOError`, retry
the same Present after a slot becomes free.

The synthetic fence returned by Present identifies the connection, session,
generation, batch, slot, and sync handle. Pass that issued token to
`complete_fence(token)` to verify producer readiness. `commit(token)` publishes
a ready reservation and keeps its slot pinned. The broker has one queue entry
for publication awaiting acquire. If commit raises `BlockingIOError`, retry
the same token after the consumer acquires the queued publication. A ready
batch older than the last publication is discarded on commit.

`acquire(token)` consumes the queued publication once and issues a terminal
receipt scoped to its broker instance and reservation. Pass that issued
receipt to `release(receipt)` to free the slot once. Closing or replacing a
session cancels uncommitted and unacquired work and clears publication.
Acquired slots stay pinned and are listed in `quarantined` across reopen until
their own terminal receipts arrive. A retired receipt can free its old pin
without changing the current publication. The fence, queue, and receipt
rules are synthetic additions to the call sequence in the public header.

From `tools/steamvr_direct_lifecycle`, run the focused suite with
`python3 -B -m unittest -v test_direct_lifecycle`.
