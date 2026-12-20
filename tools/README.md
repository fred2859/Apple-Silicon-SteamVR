# Offline SteamVR tools

These Python 3 tools use only the standard library. The suites run on synthetic
data without SteamVR, Unity, or a headset. The macOS runtime is maintained
separately.

Run each suite from its own directory. From the repository root:

```sh
(cd tools/steamvr_timing_offline && python3 -B -m unittest -v)
(cd tools/steamvr_pico_oracle && python3 -B -m unittest -v)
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
