# Settings overlay surface

`Surface::render` rasterizes the settings controller's `OverlayFrame` into a BGRA IOSurface with CoreGraphics and Core Text on macOS. It clips to a bounded scroll viewport and returns a separately owned immutable snapshot. Text and control focus share the geometry used for hit testing.

From the repository root, use `make -C cloud/settings-overlay test` for the portable viewport and coordinate tests. On Apple silicon macOS with the SDK, use `make -C cloud/settings-overlay apple-test` to build the static library and verify native dimensions, pixels, focus changes, and snapshot isolation.

The authorized overlay host renders only when the form or scroll viewport changes. Retain the returned surface until the compositor has retired it. Pass the IOSurface through the host's authenticated transport or import it on the compositor's chosen Metal device. The host retains responsibility for channel authorization, overlay submission, coordinate transforms, composition, and display retirement. Convert a top-left pixel location with `content_point` before calling `Overlay::click`. Use `Overlay::replace_text` for real keyboard input and submit returned settings requests through the authenticated settings owner.

The renderer needs no WindowServer view hierarchy or hardware route. Linux checks geometry only. Native IOSurface drawing and in-headset delivery still require Mac validation.
