# Project Brief - MarcSLM Control System

## Identity

- Product: **MarcSLM Control System v4.1.0** (`cmake/Version.cmake`, `CMakePresets`-driven build)
- Owner / author of record: Shahid Mustafa (per `launcher/main.cpp` banner, `cmake/installer/CMakeLists.txt`)
- License: see `LICENSE.txt`
- Repository root: `d:/MarcSLM_ControlSystems`
- Branch: `main`

## One-line summary

Windows desktop control software for an industrial Selective Laser Melting (SLM) metal 3D
printer: it converts `.marc` slice data into SCANLAB RTC5 scan commands in real time and
keeps the powder-handling cylinders and build sequence synchronised with a CoDeSys PLC over
OPC UA.

## Scope of the software

In scope:

- Qt 5 GUI for project handling, build configuration and process monitoring
  (`launcher/mainwindow.*`, `launcher/ProjectManager.*`, `docs/USER_GUIDE.md`)
- `.marc` slice parsing and layer streaming (`io/readSlices.*`, `io/streamingmarcreader.*`)
- RTC5 scan-head control via the vendor DLL (`scanner/Scanner.*`, `io/rtccommandblock.*`)
- OPC UA client inside the application (`opcserver/opcserverua.*`)
- Standalone OPC UA server (`OPCUAServer/`) and simulator (`OPCUASimulator/`)
- MSI/NSIS-style packaging definition (`cmake/installer/CMakeLists.txt`, not yet wired into
  the root build)

Out of scope / not present:

- No automated tests, no CI configuration (verified: `testPresets` empty, no
  `enable_testing()`, no pipeline files found)
- No 32-bit support (root `CMakeLists.txt` raises `FATAL_ERROR`)
- No Linux/macOS support: the build, RTC5 DLL, Qt deployment and packager are all Windows-only

## Hard constraints

1. **x64 Windows only**; C++17 with `CMAKE_CXX_EXTENSIONS OFF`; MSVC `/Zc:__cplusplus /permissive-`.
2. **MBCS build**: `-D_MBCS -UUNICODE -U_UNICODE`, no `UNICODE` define.
3. The SCANLAB RTC5 import library in `RTC5 Files/` is mandatory at configure time.
4. Safety behaviour (e-stop, interlocks, watchdog, position limits) is not negotiable -
   see `.clinerules/01-architecture-and-safety.md`.
5. Only the approved dependency set: Qt5, `open62541`, `nlohmann_json`, RTC5 SDK, and
   `libmodbus` for the standalone server.

## Repository conventions

- Agent rules: `.clinerules/`, cross-tool entry point `AGENTS.md`, this memory bank,
  context filter `.clineignore`.
- Generated/local data (`install/`, `build-*`, `Models/`, `DemoFiles/`, `.vs/`) is ignored
  by git and is never a source of truth.
- Intentionally tracked vendor binaries under `RTC5 Files/` (import libs, firmware/data
  files) and `scanner/RTC5DLL.lib`.
