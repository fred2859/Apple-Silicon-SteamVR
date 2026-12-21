# Apple Silicon SteamVR

A native macOS VR runtime in development for Apple Silicon. The project connects VR applications to a Metal compositor through OpenVR and OpenXR and keeps headset presentation, driver input, and application timing independently configurable.

## Headset routes

| Route | Design | Verification |
| --- | --- | --- |
| Valve Index direct | Native tracking and Direct Display, with 80, 90, 120, and 144 Hz modes | Full physical headset qualification pending |
| PICO 4 through PICO Connect | Streaming video and tracking through the PICO driver boundary | Live end-to-end qualification pending |
| Valve Index through PICO Connect | Experimental codec path with Index tracking and display endpoints | Live codec and hardware qualification pending |

The per-application physics rate is independent of headset presentation. The design offers the display rate and its integer divisions by two, three, and four where the game supports the control.

## Source and development

- [Portable runtime contracts and tests](cloud/) cover timing, settings, driver state, and the PICO bridge.
- [Runtime and driver architecture](docs/native-steamvr-pico-design.md) describes module boundaries and integration gates.
- The [macOS runtime and Metal compositor](upstream/MetalVR/) build on [MetalVR](https://github.com/metalsharp/MetalVR).
- The [native SteamVR source](native/) includes the OpenVR client, SteamVR UI and settings, dashboard, Index Direct Display, and PICO driver bridge.

Start with the portable checks. They require GNU Make and a C++20 compiler.

```sh
git clone https://github.com/fred2859/Apple-Silicon-SteamVR.git
cd Apple-Silicon-SteamVR
make -C cloud test
```

This is an independent project. Runtime compatibility and headset support are still under development.
