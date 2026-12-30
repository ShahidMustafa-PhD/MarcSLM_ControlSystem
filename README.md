# MarcSLM Control System

[![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4)](#supported-platforms)
[![C++](https://img.shields.io/badge/C%2B%2B-17-00599C)](#prerequisites)
[![Qt](https://img.shields.io/badge/Qt-6.9%20(Widgets%20%2B%20OpenGL%203.3%20Core)-41CD52)](#prerequisites)
[![CMake](https://img.shields.io/badge/CMake-3.21%2B%20(Ninja%20%2B%20vcpkg)-064F8C)](#build--install)
[![OPC%20UA](https://img.shields.io/badge/OPC%20UA-open62541-orange)](#architecture)
[![Version](https://img.shields.io/badge/version-4.1.0-informational)](#license)

Industrial machine-control, real-time `.marc` layer streaming, and hardware-isolated 3D laser-melting simulation software for **Selective Laser Melting (SLM / DMLS)** metal additive manufacturing.

> **Operator & Developer Reference:** See [`docs/USER_GUIDE.md`](docs/USER_GUIDE.md) for operational workflows and [`docs/media/MEDIA_CHECKLIST.md`](docs/media/MEDIA_CHECKLIST.md) for showcase media assets.

---

## Visual Showcase

> **Note:** Drop screenshots and exported layer SVGs into [`docs/media/`](docs/media/MEDIA_CHECKLIST.md) to populate the gallery below.

### Industrial Top Ribbon UI & OpenGL 3.3 Core 3D Simulation

| Startup & Ribbon Workspace | 3D Laser-Melting Simulation |
| :---: | :---: |
| ![Startup Ribbon UI](docs/media/gui/ribbon-startup.png) | ![3D Laser Melting Simulation](docs/media/gui/sim-3d-melting.png) |
| *Top Ribbon (`Machine` tab), Mode Status pill, pinned `EMERGENCY STOP`, 3D viewport, `Ctrl+L` Progress Log, and Machine Telemetry dock.* | *Tier-1 sintered-metal strata (128 MB VRAM cap), Tier-2 active layer, glowing laser spot + hot wake, `SimTelemetryHud`, and 22-segment `ThermalLegendWidget`.* |

| Wireframe & Speed-Multiplier Playback | OPC UA Telemetry & Progress Log |
| :---: | :---: |
| ![Wireframe Mode](docs/media/gui/sim-wireframe-mode.png) | ![OPC UA Telemetry](docs/media/gui/opcua-telemetry.png) |
| *Outer-perimeter wireframe mode with `Simulation` tab controls (`1x..1000x` speed multiplier and cancellable layer seek).* | *Live OPC UA / PLC layer handshake and structured Progress Log output.* |

### Layer Inspection & Thermal Classification SVGs

| `.marc` v2 22-Segment Thermal SVG | Legacy `.marc` v1 Layer SVG |
| :---: | :---: |
| ![Marc v2 Thermal SVG](docs/media/layers/layer-thermal-v2.svg) | ![Marc v1 Layer SVG](docs/media/layers/layer-hatches-v1.svg) |
| *22-segment thermal classification export (`io/marcv2svg.*`).* | *Legacy `.marc` v1 slice geometry export (`io/writeSVG.*`).* |

---

## Key Capabilities

### 1. Industrial Qt 6 Top Ribbon GUI (`launcher/`)
- **Ribbon Architecture (`RibbonBar`):** Quick Access Strip, live Mode Status pill, always-visible pinned **`EMERGENCY STOP`** button, and collapsible (`Ctrl+F1`) command tabs (`File`, `Machine`, `Process`, `Simulation`, `View`, `Help`).
- **Modular DLL / Launcher Split:** `MarcSLM_Launcher.exe` applies staged updates (`updates/MarcControl.dll.new`) and dynamically loads `MarcControl.dll` via `QLibrary` through 8 `extern "C"` exports (`launcher/MarcControl.h`).
- **Operator Diagnostics:** Toggleable full-width Progress Log (`Ctrl+L`) backed by `StructuredLogBuffer`, plus a Machine Telemetry dock and `QSettings` layout persistence.

### 2. Hardware-Isolated 3D Laser-Melting Simulation (`controllers/`, `launcher/SimViewport3D.*`)
- **Strict Hardware Isolation:** `SimLayerCompiler`, `SimPlaybackController`, `SimViewport3D`, `SimTelemetryHud`, and `ThermalLegendWidget` include **zero** scanner, RTC5, or OPC UA headers.
- **OpenGL 3.3 Core + 4x MSAA (`SimViewport3D`):**
  - Dimensioned build plate with millimeter grid and gas-flow direction arrow.
  - **Tier-1 Growing 3D Part:** Chunked GPU VBO pool rendering either **Shaded Sintered-Metal Strata** or **Outer-Perimeter Wireframe**, bounded at a **128 MB VRAM** cap.
  - **Tier-2 Active Melting Layer:** Full vector fidelity with constant-screen-size glowing red laser dot and hot wake.
- **Streaming Physics Playback (`SimPlaybackController`):** Bounded 2-layer lookahead worker thread, cancellable layer seek, and a 60 Hz speed-multiplier clock (`1x..1000x` + custom multiplier).

### 3. `.marc` v1 & `.marc` v2 Binary Format Pipeline (`io/`)
- **Dual-Format Dispatch (`io/marcformatdispatch.*`):** Automatically distinguishes Legacy `.marc` v1 (`StreamingMarcReader` + JSON `buildstyle.*`) from `.marc` v2 by inspecting `headerSize == 256` rather than `version` alone.
- **`.marc` v2 Self-Contained Specification (`io/MarcFormatV2.hpp`):**
  - Standalone zero-dependency C++17 specification with a fixed 256-byte `MarcHeaderV2`, little-endian serialization, and IEEE-754 `float32` XY coordinates (build-plate center `(0, 0)`, plate top `Z = 0.0 mm`).
  - Optional **IEEE-802.3 CRC32** integrity verification (`MARC_HDR_FLAG_CRC32_ENABLED`).
  - Embedded `LaserParamRecord` entries, random-access layer index, job metadata (`MARC_HDR_FLAG_HAS_JOB_META`), and per-part config/support flags.
  - **5 Structural Primitives** (`Hatch`, `Polyline`, `Polygon`, `Point`, `Circle`) and **22 Semantic Thermal Segment Types** (`GeometryType` `101..122`, mapping 1:1 to `ThermalSegmentType` `1..22` across core/shell contours, overhang/normal hatches, supports, and point sequences).
- **Job Validation & SVG Export:** Pre-flight `.marc` v2 validation (`io/marcv2jobvalidator.*`) and 2D SVG export (`io/marcv2svg.*`, `io/writeSVG.*`).

### 4. Real-Time Hardware Control & Safety (`scanner/`, `opcserver/`, `OPCUAServer/`, `OPCUASimulator/`)
- **SCANLAB RTC5 Integration (`scanner/Scanner.*`):** Serialized process-wide access via the `RTC5DLLManager` singleton with atomic reference counting; converts `.marc` layers into `RTCCommandBlock`s.
- **OPC UA Client & Production Server (`open62541`):**
  - Synchronizes powder ("surface") cylinders and build sequences with a CoDeSys PLC over OPC UA (`Layer_Ready`, `SurfaceStepFlag`, `LaySurface*`, `StartUp*` request/acknowledge handshake).
  - Standalone `OPCUAServer.exe` with `FailSafeController`, optional Modbus TCP CoDeSys bridge (`unofficial-libmodbus`), and thread-safe `PlcStateContainer::lock()` RAII guard.
  - Standalone `OPCUASimulator.exe` for local development and handshake testing without physical PLC hardware.
- **Safety Invariants:** Fail-safe defaults (`FailSafeController::writeSafeState`, `PlcState::resetToSafe` without inventing zero positions), sticky `SafetyState::EMERGENCY`, explicit laser arming, and mechanical position limits (`slm_opcua::limits`: `+/-500000` microns, `MAX_LAYER_COUNT` `100000`, `MAX_DELTA_STEP` `10000`).

---

## Architecture

### High-Level Dataflow

```text
  .marc v1 / v2 File
         |
         +--> [Simulation Mode (Hardware-Isolated)]
         |       SimPlaybackController (2-layer lookahead, 60 Hz clock)
         |         -> SimLayerCompiler (timed mark/jump/point + Tier-1 strata)
         |         -> SimViewport3D (OpenGL 3.3 Core, 128 MB VRAM cap)
         |
         +--> [Production Mode (Live Hardware)]
                 StreamingMarcReader / MarcV2Reader
                   -> RTCCommandBlock (io/)
                   -> ScanStreamingManager (producer/consumer threads)
                   -> Scanner / RTC5DLLManager (scanner/) ---> SCANLAB RTC5
                        ^
                        | request/acknowledge layer handshake
                        v
                   SLMWorkerManager (dedicated OPC UA thread)
                     -> OPCServerManagerUA (opcserver/) <---> OPCUAServer / PLC
```

### Repository Layout

| Path | Contents |
|---|---|
| `launcher/` | `MarcSLM_Launcher` (`main.cpp`), `MarcControl.dll` entry (`MarcControlEntry.cpp`, `MarcControl.h`), `MainWindow`, `ProjectManager`, `RibbonBar`, `RibbonIcons`, `SimViewport3D`, `SimTelemetryHud`, `ThermalLegendWidget` |
| `controllers/` | `ProcessController`, `ScannerController`, `OPCController`, `ScanStreamingManager`, `SLMWorkerManager`, `SimulationManager`, `SimLayerCompiler`, `SimPlaybackController`, `StructuredLogBuffer` |
| `io/` | `MarcFormatV2.hpp/.cpp`, `marcformatdispatch.*`, `marcv2jobvalidator.*`, `marcv2svg.*`, `thermalsegmentpalette.h`, `readSlices.*`, `streamingmarcreader.*`, `file2RTC.*`, `rtccommandblock.*`, `buildstyle.*`, `writeSVG.*`, vendored `nlohmann/json` |
| `scanner/` | `Scanner.*` (RTC5 wrapper) and `Demo3.cpp` (standalone console demo) |
| `opcserver/` | `opcserverua.*` (OPC UA client merged into `MarcControl.dll`) |
| `OPCUAServer/` | Standalone production OPC UA server (`slm_opcua_server`, `fail_safe_controller`, `codesys_plc_interface`, `plc_state`) |
| `OPCUASimulator/` | Standalone local OPC UA simulator (`opcua_sim_server`) |
| `cmake/` | `Version.cmake` and `cmake/installer/CMakeLists.txt` (optional CPack/NSIS packaging) |
| `docs/` | `USER_GUIDE.md` and `docs/media/` showcase assets |

---

## Supported Platforms & Prerequisites

### Supported Platforms
- **Windows x64 only:** Root `CMakeLists.txt` enforces `CMAKE_SIZEOF_VOID_P EQUAL 8` and raises `FATAL_ERROR` on 32-bit configurations.

### Prerequisites
- **Compiler:** MSVC (`cl.exe`, Visual Studio 2022/2026 x64 Native Tools Command Prompt) with C++17 (`CMAKE_CXX_STANDARD 17`, `CMAKE_CXX_EXTENSIONS OFF`)
- **Build Tools:** CMake >= 3.16 (`CMakePresets.json` requires >= 3.21), Ninja, `vcpkg`
- **Qt 6:** `Core`, `Gui`, `Widgets`, `Svg`, `Xml`, `SvgWidgets`, `Concurrent`, `OpenGL`, `OpenGLWidgets` (configured via `Qt6_DIR` or `CMAKE_PREFIX_PATH`; auto-deployed post-build via `Qt6::windeployqt`)
- **vcpkg Packages:**
  - `nlohmann-json:x64-windows` (required)
  - `open62541:x64-windows` (optional for `MarcControl`, required for `OPCUAServer` and `OPCUASimulator`)
  - `libmodbus:x64-windows` (optional for `OPCUAServer` CoDeSys PLC Modbus TCP)
- **Vendor Hardware SDK (local, not tracked in Git):** SCANLAB RTC5 files in `RTC5 Files/` (`RTC5DLLx64.lib`, `RTC5DLLx64.dll`, `RTC5expl.c`, `RTC5Dat.dat`, `RTC5Out.out`, `RTC5RBF.rbf`).

---

## Build & Install

Run from an **x64 Native Tools Command Prompt** (so `INCLUDE`, `LIB`, and `cl.exe` are initialized):

```powershell
# Configure (x64-release or x64-debug)
cmake --preset x64-release

# Build all targets and deploy Qt6 + RTC5 + open62541 runtime files to install/
cmake --build --preset x64-release
```

To override the Qt6 location when porting to another machine:

```powershell
cmake --preset x64-release -DQt6_DIR="C:/path/to/Qt/6.x.x/msvc2022_64/lib/cmake/Qt6"
```

### Staged Outputs (`install/`)
All executables, shared libraries, and runtime plugins are staged into `install/`:
- `MarcSLM_Launcher.exe` + `MarcControl.dll`
- `OPCUAServer.exe` + `OPCUASimulator.exe` + `Demo3.exe`
- Qt6 DLLs and plugins (`platforms/qwindows.dll`, `styles/`, `imageformats/`, `iconengines/`, `tls/`) deployed automatically by `Qt6::windeployqt`
- `open62541.dll` and RTC5 runtime files (`RTC5DLLx64.dll`, `RTC5Dat.dat`, `RTC5Out.out`, `RTC5RBF.rbf`)

Run the application:

```powershell
.\install\MarcSLM_Launcher.exe
```

### Optional Windows Installer (CPack / NSIS)
Packaging scaffolding is located in [`cmake/installer/CMakeLists.txt`](cmake/installer/CMakeLists.txt) (not included by default in the root build). Include it from `CMakeLists.txt` when generating an NSIS installer via `cpack`.

---

## Architectural Performance & Benchmark Template

The codebase uses the following verified architectural mechanisms for real-time responsiveness:
- **Zero-blocking UI thread:** `.marc` I/O and `RTCCommandBlock` generation run on producer/consumer threads (`ScanStreamingManager`), OPC UA runs on a dedicated `SLMWorkerManager` thread, and simulation lookahead is bounded to 2 layers (`SimPlaybackController`).
- **Bounded GPU memory:** `SimViewport3D` caps Tier-1 chunked VBO memory at **128 MB VRAM** with Ramer-Douglas-Peucker perimeter simplification.

Measured runtime benchmarks (not recorded in repository — fill from local benchmark runs):

| Metric | Target / Workload | Measured Result |
|---|---|---|
| `.marc` v2 layer compile time | Layer count / vector count | `TBD — fill from local benchmark run` |
| Peak Tier-1 VRAM usage | Multi-layer 3D part | `TBD — fill from local benchmark run (capped at 128 MB)` |
| Simulation frame rate (`SimViewport3D`) | Active melting + Tier-1 strata | `TBD — fill from local benchmark run (60 Hz physics clock)` |

---

## Testing Status

There is currently **no automated test suite** in this repository (`testPresets` is empty in `CMakePresets.json` and `enable_testing()` is not enabled). Use `OPCUASimulator.exe` and `Simulation` mode for local integration and visualization verification.

---

## License

Proprietary End-User License Agreement — see [`LICENSE.txt`](LICENSE.txt) (`VolMarc v3 - MarcSLM Machine Control System`, Copyright © 2024 MarcSLM Technologies).
