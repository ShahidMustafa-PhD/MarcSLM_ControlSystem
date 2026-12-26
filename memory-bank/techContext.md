# Tech Context

## Toolchain

| Item | Value | Source |
| --- | --- | --- |
| Build system | CMake, `cmake_minimum_required(VERSION 3.16)` in every listfile; presets need 3.21 | `CMakeLists.txt`, `CMakePresets.json` |
| Generator | Ninja | `CMakePresets.json` |
| Compiler | MSVC (`CMAKE_C_COMPILER` / `CMAKE_CXX_COMPILER` = `cl.exe`, host toolset `host=x64`) | `CMakePresets.json` |
| Language level | C++17, `CMAKE_CXX_STANDARD_REQUIRED ON`, `CMAKE_CXX_EXTENSIONS OFF` | `CMakeLists.txt` |
| MSVC options | `/Zc:__cplusplus /permissive-`; `MarcControl` link options `/ignore:4006 /ignore:4217` | `CMakeLists.txt` |
| Global defines | `-DQT_NO_CONCEPTS -D_MBCS -UUNICODE -U_UNICODE` | `CMakeLists.txt` |
| Qt integration | `CMAKE_AUTOMOC/AUTOUIC/AUTORCC ON` (+ per-target on `MarcControl`) | `CMakeLists.txt` |
| Package manager | vcpkg, toolchain `C:/vcpkg/scripts/buildsystems/vcpkg.cmake`; fallback `CMAKE_PREFIX_PATH` = `C:/vcpkg/installed/x64-windows` | `CMakePresets.json`, `CMakeLists.txt` |
| Shell requirement | `INCLUDE` and `LIB` env vars must exist (x64 Native Tools prompt) or the build warns about LNK1104/LNK1112 | `CMakeLists.txt` lines 3-10 |

## Packages

| Package | Where | Required? |
| --- | --- | --- |
| `Qt5` (Core, Gui, Widgets) | root | **REQUIRED** |
| `nlohmann_json` (CONFIG)` | root | **REQUIRED** (a vendored copy also exists in `io/nlohmann/`) |
| `open62541` (CONFIG) | root, `OPCUAServer/`, `OPCUASimulator/` | optional - warning + `MARCSLM_HAS_OPEN62541=0` when absent; the OPC UA server/simulator targets are then skipped |
| `unofficial-libmodbus` (CONFIG) | `OPCUAServer/` | optional - `HAS_PLC_INTERFACE` / `NO_PLC_INTERFACE` |
| SCANLAB RTC5 import lib | `RTC5 Files/RTC5DLLx64.lib` (x64) | **required at configure time** (`FATAL_ERROR` if missing) |

## Presets and output

| Preset | Binary dir | Output |
| --- | --- | --- |
| `x64-release` | `build-win64` | `install/` |
| `x64-debug` | `build-win64-debug` | `install/` |
| `x86-release` / `x86-debug` | `build-win32` / `build-win32-debug` | not buildable - root project rejects 32-bit |

Targets: `MarcControl` (DLL), `MarcSLM_Launcher` (WIN32 exe in non-Debug builds), `Demo3`
(exe), plus `OPCUAServer` and `OPCUASimulator` from their subdirectories.
Post-build steps copy `RTC5DLLx64.dll`, `RTC5Dat.dat`, `RTC5Out.out`, `RTC5RBF.rbf` and
`open62541.dll` into `install/`.

## Repository hygiene (git)

- Branch `main`; tracked file count at audit time: 131.
- `.gitignore` covers `.vs/`, `build-*`, `install/`, `out/`, CMake/Ninja artifacts, object
  and binary files, `Models/`, `Femure_Build/`, `Untitled_Build*/`, `newproject/`,
  `svgOutput/`, `*.marc`, `*.build`, `*.backup`, logs, Qt temp files - plus (added
  2026-12-26) `.vscode/`, `.idea/`, `compile_commands.json`, crash dumps, key/certificate
  files, `pki/`, generated moc/ui/qrc files, `DemoFiles/`.
- `.clineignore` filters the same noise out of AI-agent context, plus the vendored
  `io/nlohmann/` headers and the bulky SCANLAB SDK artifacts.
- Intentionally tracked vendor binaries: `RTC5 Files/RTC5DLL.lib`, `RTC5DLLx64.lib`,
  `RTC5DLL_551.zip`, `RTC5Dat.dat`, `RTC5Out.out`, `RTC5RBF.rbf`, `scanner/RTC5DLL.lib`.
- `.gitignore` keeps vendor `.lib` files (explicit negation for `RTC5 Files/*.lib`).

## Environment quirks

- `.vs/` holds ~3400 files including `CopilotSnapshots/` copies of source; never read them.
- `CMakeSettings.json` is tracked (Visual Studio CMake integration);
  `CMakeSettings.json.user` is ignored.
- No CI pipeline, no test framework, no code formatter configuration
  (no `.clang-format`, no `.editorconfig` found) -> match surrounding style by hand.
- `OPCUAServer/` also ships long Markdown deployment guides; they are procedure docs, not
  build configuration.
