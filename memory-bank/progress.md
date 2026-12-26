# Progress

Last updated: 2026-12-26

## Working (verified by x64-release build + DLL export audit + physics smoke test 2026-12-26)

- **Industrial Top Ribbon UI (`launcher/RibbonBar.*`, `launcher/RibbonIcons.*`):**
  All existing UI buttons and menu actions migrated 1-to-1 into `File`, `Machine` (default
  startup tab), `Process`, `Simulation`, `View`, and `Help` tabs plus Quick Access Bar and
  always-visible `EMERGENCY STOP`, with collapsible Ribbon ergonomics (`Ctrl+F1`) and
  complete replacement of the legacy `QMenuBar`.
- **Physically-Timed `.marc` v2 3D Laser-Melting Simulation (`controllers/simlayercompiler.*`,
  `controllers/simplaybackcontroller.*`):**
  2-layer lookahead streaming reader, cancellable background `seekToLayer`, exact physical
  mark/jump/point timing clock (`1x..1000x` presets + custom multiplier), `Play`, `Pause`,
  `Reset`, `Step Layer`, `Step Block`, and auto-throttled per-block logging at `>= 25x`.
- **Memory-Bounded OpenGL 3.3 Core 3D Viewport (`launcher/SimViewport3D.*`,
  `launcher/SimTelemetryHud.*`, `launcher/ThermalLegendWidget.*`):**
  Dimensioned Build Plate (`bedWidth x bedDepth`, mm grid, gas-flow arrow), Tier-1 chunked
  64K-vertex GPU VBO pool for growing 3D part (Shaded Sintered-Metal Strata vs. Perimeter
  Wireframe, Ramer-Douglas-Peucker contour simplification, 128 MB hard VRAM budget),
  Tier-2 active melting layer, constant-screen-size red laser focus dot + hot wake, live
  telemetry HUD (Power, Scan Speed, Jump Speed, Multiplier, Layer/Z, Part, Segment, Mode,
  Focus, VED), interactive 22-segment dark-viewport thermal legend, CAD camera presets, and
  XYZ triad.
- **Enlarged, Toggleable Progress Log (`launcher/mainwindow.*`):**
  Full center-width bottom splitter pane (~30% default height), smooth `Ctrl+L` Show/Hide
  toggle (3D viewport reclaims 100% height), and `QSettings` layout persistence while
  preserving `textEdit` lifetime for live controllers.
- **Existing `.marc` v2 ingestion, SVG export, ProjectManager, ScanStreamingManager, RTC5
  Scanner, and OPC UA server/client/simulator targets** all remain intact.

## Gaps and risks (verified, not fixed)

| Item | Note |
| --- | --- |
| Live 3D build visualization | 3D viewport is intentionally Simulation-only in this phase; live `ScanStreamingManager` visualization is planned for a later phase |
| Live `.marc` v2 -> RTC5 dispatch | Still gated on hardware unit calibration questions; live production path continues using existing v1 `ScanStreamingManager` |
| No committed automated test target | `testPresets` is empty in `CMakePresets.json`; verification uses `x64-release` build + standalone verification harnesses outside tracked files |
| Machine-specific OPC UA default | `opcserver/opcserverua.h` `DEFAULT_SERVER_URL` = `opc.tcp://192.168.1.10:4840` |
| Pre-existing C4566 warnings | Pre-existing UTF-8 symbols in legacy `mainwindow.cpp` log strings trigger MSVC C4566 on codepage 1252 |

## Candidate next steps (need explicit user approval)

1. Launch `install/MarcSLM_Launcher.exe` and visually inspect a production `.marc` v2 build
   across `1x..1000x` multipliers in Shaded Strata and Wireframe modes.
2. Design Phase 4 read-only bridge from live `ScanStreamingManager` layer progress to
   `SimViewport3D` for live build monitoring.
3. Finalize RTC5 unit calibration to wire live `.marc` v2 hardware scanning.
