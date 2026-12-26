# Active Context

Last updated: 2026-12-26

## Repository state

- Branch: `main`
- HEAD: `41b0788` ("Major Modifications in the OPC control")
- Upstream: `origin/main` at `74a7212` - **2 commits ahead**, nothing pushed yet

## Working tree

Pre-existing local modifications preserved without revert or reformatting:

- `.gitignore`
- `controllers/processcontroller.cpp`, `controllers/processcontroller.h`
- `controllers/scannercontroller.cpp`, `controllers/scannercontroller.h`
- `launcher/ProjectManager.cpp`
- `scanner/Scanner.cpp`
- `vars.txt` (deleted in working tree before session)

Modified in the 2026-12-26 Top Ribbon + 3D `.marc` v2 Laser-Melting Simulation upgrade:

- `CMakeLists.txt` (added new `launcher/*` and `controllers/*` modules to `MarcControl`)
- `launcher/MarcControlEntry.cpp` (configured default OpenGL 3.3 Core + 4x MSAA `QSurfaceFormat`; all 8 C ABI exports preserved)
- `launcher/mainwindow.h`, `launcher/mainwindow.cpp` (Top Ribbon UI, 3D Simulation Viewport, enlarged `Ctrl+L`-toggleable Progress Log, Machine Telemetry Dock; 100% live SLM handler preservation)
- `io/thermalsegmentpalette.h` (added 22-segment high-contrast dark-viewport RGBA palette alongside untouched SVG palette)

New modules created (2026-12-26):

- `controllers/simlayercompiler.h`, `controllers/simlayercompiler.cpp`
- `controllers/simplaybackcontroller.h`, `controllers/simplaybackcontroller.cpp`
- `launcher/RibbonBar.h`, `launcher/RibbonBar.cpp`
- `launcher/RibbonIcons.h`, `launcher/RibbonIcons.cpp`
- `launcher/SimViewport3D.h`, `launcher/SimViewport3D.cpp`
- `launcher/SimTelemetryHud.h`, `launcher/SimTelemetryHud.cpp`
- `launcher/ThermalLegendWidget.h`, `launcher/ThermalLegendWidget.cpp`

## What was just done (2026-12-26)

1. **Industrial Top Ribbon Bar Migration:** Replaced classic `QMenuBar` and left button stack with `RibbonBar` (Quick Access Strip + Mode Status Pill + pinned always-visible `EMERGENCY STOP` + `File`, `Machine` [default startup tab], `Process`, `Simulation`, `View`, `Help` tabs, collapsible via `Ctrl+F1`). All live SLM actions remain bound 1-to-1 to their exact existing slots and state-machine guards.
2. **Physically-Timed `.marc` v2 3D Laser-Melting Simulation:** Implemented `SimLayerCompiler` and `SimPlaybackController` (2-layer lookahead streaming worker + cancellable layer seek + 60 Hz speed-multiplier clock `1x..1000x` + custom multiplier) with zero hardware includes.
3. **Memory-Bounded OpenGL 3.3 Core 3D Viewport:** Implemented `SimViewport3D` (`QOpenGLWidget` + `QOpenGLFunctions_3_3_Core`) with dimensioned Build Plate + gas-flow arrow, Tier-1 chunked GPU VBO growing 3D part (Shaded Sintered-Metal Strata / Perimeter Wireframe, capped at 128 MB VRAM), Tier-2 full-fidelity active layer, constant-screen-size red laser dot + hot wake, `SimTelemetryHud`, and 22-segment `ThermalLegendWidget`.
4. **Expanded, Toggleable Progress Log:** Placed in bottom pane of vertical central splitter (~30% default height, full center width), toggleable via `Ctrl+L`, Quick Access, and `View` tab, with `QSettings` layout persistence while keeping `textEdit` alive for all live controllers.
5. **Build & Verification:** `cmake --preset x64-release` + `cmake --build --preset x64-release` succeeded (`BUILD_EXIT=0`). Verified all 8 `MarcControl.dll` C ABI exports with `dumpbin /exports`, verified 0 hardware includes across all 10 new simulation files, and passed analytical mark/jump/point timing + Tier-1 Ramer-Douglas-Peucker simplification assertions.

## Currently open for future sessions

- **Live-build 3D visualization hookup:** Intentionally excluded in this phase (simulation-only per operator decision); a future phase can feed read-only live layer progress into `SimViewport3D`.
- **Live `.marc` v2 -> RTC5 execution bridge:** Still gated on RTC5 speed/power calibration questions (`io/rtcunits.h` exists; `scanner/Scanner.cpp` untouched).
