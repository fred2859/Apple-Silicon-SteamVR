# Native settings and cadence policy

Build the C++20 library with `make -C cloud/settings` and run its Linux suite with
`make -C cloud/settings test`. The build uses GNU Make and a C++20 compiler with
unsigned 128-bit integers. The tests use g++ 14. Build files stay in `.build/`.
Consumers can include `steamvr_cloud/settings.hpp` or
`steamvr_cloud/cadence.hpp` with this module's `include/` and the repository's
`include/` on the include path, and link `.build/libsteamvr_cloud_settings.a`.

## Refresh and collision settings

1. Read the saved divisor record and construct `Settings` with a `DivisorStore`
   adapter. The record contains the divisor and its compare-and-swap revision.
   A missing preference starts at divisor 1 and revision 0. Load a valid legacy
   divisor as revision 0. The adapter owns durable storage and must compare and
   replace the whole record atomically. Use the same loaded record and store and
   serialize commits with the authoritative settings service.
2. Attach the active `Scope` and its negotiated session lock. Report measured
   display Hz through the matching authenticated owner. The portable policy
   checks owner, route, session, epoch and revision. The host provides the
   authenticated owner identity. Native Index confirms through the Index
   runtime. Physical PICO confirms through PICO OS. External Index confirms
   through the SteamVR endpoint that reports the active PICO route. PICO Connect
   owns the external Index refresh selector.
3. Present `ViewModel` and use `format_hz` for exact labels. Under Advanced, the
   Gorilla Tag physics choices belong between resolution and FOV. Choices use
   confirmed `H`, with 144, 72, 48 and 36 Hz at `H = 144 Hz`. Recurring rates
   have exact fractional labels. External refresh is a confirmed text readout.
   `stage_divisor` requires the displayed scope and effective revision.
4. Call `apply_at_simulation_boundary` on the simulation thread between
   updates. An acknowledged live rate and the effective divisor produce one
   coherent snapshot. The returned refresh and divisor outcomes also identify
   a pending restart or write failure. A failed divisor transaction leaves the
   effective divisor and its revision intact. An independently acknowledged
   refresh can still take effect at that boundary. With a session lock, a
   changed refresh stays pending until reattachment and fresh confirmation from
   the owner. Route replacement and authority loss revoke pending work.
5. Supply the scoped refresh revision and unmodified predicted host timestamp
   as `PoseTime`. The first accepted pose seeds the collision clock. Subsequent
   publications provide whole steps, exact debt, `d/H` seconds and the first
   target for a paired controller sample. Sample any further steps at successive
   collision intervals. The runtime owns access to controller history. Tracking,
   buttons, late pose, render, graphics, audio, networking and independent
   gameplay timing continue through their own paths.

A change to `H` or `d` resets collision debt at the boundary and uses the last
accepted timestamp as the starting point for fresh accumulation. The settings
service preserves timestamp monotonicity within a scope. A newer scope seeds
from its first qualified pose. Nanosecond input times are integral. Step
intervals, target fractions and residuals are exact. If the step count exceeds
its 64-bit output, the call rejects the sample and leaves the last publication
available for inspection.

## Render cadence

`plan_cadence` reports the cap implied by the application's throttle setting and
preserves the configured smoothing mode. Always-On computes the planned real
cadence using `max(2, applicationThrottleDivisor)` and the planned synthetic
cadence from the remaining display slots. At 144 Hz and throttle divisors 1
through 4, the real targets are 72, 72, 48 and 36 Hz and the synthetic targets are
72, 72, 96 and 108 Hz. The collision divisor is independent of both controls.

A full-rate policy can be eligible for trace evaluation. True lock requires a
fresh real frame for every declared target at its intended time, with complete
source/target, pose age, GPU, publication and downstream presentation evidence.
Motion-to-photon is a separate measurement.

## Provenance and integration status

The synthetic Linux tests cover exact fractional settings, scoped refresh
ownership and the 72/90 and 90/72 display/pose timings from the offline oracles.
The native design supplies the three-route mapping, 144 Hz cadence values,
revisioned boundary behavior, restart policy and expected placement. The tests
also cover failed storage, concurrent staged edits, stale data and integer
limits. See the [settings oracle](../../tools/steamvr_pico_oracle/test_settings_oracle.py),
[session timing oracle](../../tools/steamvr_pico_oracle/test_session_timing.py)
and [native design](../../docs/native-steamvr-pico-design.md).

The neutral view model and storage interface are ready to import. Native
preference storage and the sanctioned collision/paired-controller integration
need access to their existing Mac owners. UI inventory and parity for build
27046145 module 6882/xR remain blocked by the unavailable reference host,
existing UI host and authorized runtime captures. Settings screenshots, native
refresh changes, game timing, true lock and motion-to-photon still require
verification on their respective hosts.
