# Product Context

## Why the product exists

An SLM / DMLS metal printer combines a laser scan head, powder-bed motion cylinders (source
and sink), and a CoDeSys PLC. MarcSLM Control System is the Windows x64 machine-control
application that orchestrates real-time layer-by-layer printing over RTC5 and OPC UA while
providing an industrial CAD/HMI workspace for job validation, 3D `.marc` v2 laser-melting
simulation, and live process telemetry.

## Users

| User | Needs |
| --- | --- |
| Machine operator | Top Ribbon access to machine startup, powder fill, live build execution (`Start`/`Pause`/`Resume`/`Stop`), always-visible `EMERGENCY STOP`, live PLC telemetry, and toggleable Progress Log (`Ctrl+L`) |
| Process engineer | Load self-contained `.marc` v2 slice files into the 3D Laser-Melting Simulator, inspect color-coded 22-segment thermal paths, live Laser Power / Scan Speed / Jump Speed / VED telemetry, scrub layers, and verify scan order at `1x..1000x` speed |
| Integrator / service | Deploy `install/` (`MarcSLM_Launcher.exe` + `MarcControl.dll`), run isolated 0 W fiber-laser Pilot Scanner Tests, configure OPC UA endpoints |

## Workspace layout (`launcher/mainwindow.*`)

- **Top Ribbon Bar (`RibbonBar`):** Replaces the legacy menu bar and left button column.
  Includes Quick Access controls, a live vs. simulation Mode Badge, a pinned high-contrast
  `EMERGENCY STOP` button, collapsible tabs (`Ctrl+F1`), and six tabs: `File`, `Machine`
  (default on startup), `Process`, `Simulation`, `View`, and `Help`.
- **Center Top (~70% height):** `SimViewport3D` OpenGL 3.3 Core 3D simulation viewport with
  floating `SimTelemetryHud`, interactive 22-segment `ThermalLegendWidget`, and bottom
  Layer Scrub timeline bar. Currently **Simulation-only** (strictly isolated from live
  hardware execution).
- **Center Bottom (~30% height):** Enlarged full-width Progress & System Log (`Ctrl+L` to
  show/hide; 3D viewport expands to 100% height when hidden; layout persisted via
  `QSettings`).
- **Side Docks:** Left `Project Explorer` (`Ctrl+Shift+P`) and Right `Machine & Build
  Telemetry` (OPC cylinder positions, PLC handshake flags, active build layer LCDs).

## Operating modes

1. **Live Machine Control (`ProcessController`):** `Production` (slice-streaming with OPC UA
   layer handshakes and RTC5 execution) and isolated `Scanner Test` (RTC5 0 W pilot-square
   diagnostics without OPC).
2. **Hardware-Bypassed 3D Simulation (`SimPlaybackController`):** Reads `.marc` v2 files on
   demand (2-layer lookahead), simulates exact mark/jump/point physical timing scaled by
   `1x..1000x`, and renders progressive 3D part growth with zero hardware interaction.
