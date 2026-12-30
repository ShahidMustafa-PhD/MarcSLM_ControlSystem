# Showcase Media Checklist

Drop the screenshots and exported layer SVGs listed below into `docs/media/` so the showcase sections in `README.md` render on GitHub.

## 1. GUI & 3D Simulation Screenshots (`docs/media/gui/`)

| Filename | What to capture | Recommended resolution |
|---|---|---|
| `ribbon-startup.png` | Main window on startup showing the Top Ribbon (`Machine` tab), Quick Access bar, Mode Status pill, pinned `EMERGENCY STOP`, 3D viewport, Progress Log (`Ctrl+L`), and Machine Telemetry dock. | 1920x1080 (or 1600x900) |
| `sim-3d-melting.png` | `.marc` v2 3D laser-melting simulation mid-build with Tier-1 shaded sintered-metal strata, Tier-2 active layer, glowing red laser dot + hot wake, `SimTelemetryHud`, and 22-segment `ThermalLegendWidget`. | 1920x1080 |
| `sim-wireframe-mode.png` | Perimeter wireframe view of a multi-layer part with the `Simulation` ribbon tab active (speed multiplier `1x..1000x` and layer seek controls). | 1920x1080 |
| `opcua-telemetry.png` | Live OPC UA / PLC handshake and structured Progress Log output during a Production or `OPCUASimulator` run. | 1600x900 |

## 2. Exported Layer SVGs (`docs/media/layers/`)

| Filename | What to capture | Source in app |
|---|---|---|
| `layer-thermal-v2.svg` | 22-segment thermal classification SVG of a `.marc` v2 layer (core/shell contours, overhang/normal hatches, supports, point exposures). | `io/marcv2svg.*` |
| `layer-hatches-v1.svg` | Legacy `.marc` v1 slice layer SVG export. | `io/writeSVG.*` |
