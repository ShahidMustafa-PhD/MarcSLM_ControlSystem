# 03 - Build and Toolchain

## 1. Requirements

| Requirement | Value |
| --- | --- |
| CMake | >= 3.16 in every `CMakeLists.txt`; `CMakePresets.json` needs >= 3.21 |
| Compiler | MSVC (Ninja generator, `cl.exe`), C and C++ enabled by `project(... LANGUAGES CXX C)` |
| Architecture | **x64 only** - root `CMakeLists.txt` raises `FATAL_ERROR` when `CMAKE_SIZEOF_VOID_P != 8` |
| Shell | An **x64 Native Tools Command Prompt** - the root build warns when `INCLUDE` / `LIB` env vars are missing (otherwise LNK1104 / LNK1112) |
| vcpkg | `C:/vcpkg/scripts/buildsystems/vcpkg.cmake` (from the x64 presets); fallback `CMAKE_PREFIX_PATH` default is `C:/vcpkg/installed/x64-windows` |
| Packages | `Qt5` (Core, Gui, Widgets) **required**; `nlohmann_json` **required**; `open62541` optional (warning + `MARCSLM_HAS_OPEN62541=0`); `unofficial-libmodbus` optional (OPCUAServer only) |
| Vendor SDK | `RTC5 Files/RTC5DLLx64.lib` is checked for existence - configure fails without it |

## 2. Canonical commands

```powershell
# from an x64 Native Tools Command Prompt for VS 2022 (Developer PowerShell with -arch x64)
cmake --preset x64-release
cmake --build --preset x64-release

# debug
cmake --preset x64-debug
cmake --build --preset x64-debug
```

Manual equivalent (from the `FATAL_ERROR` message in `CMakeLists.txt`):

```powershell
cmake -S . -B build-x64 -A x64 -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build-x64 --config Release
```

Preset inventory (`CMakePresets.json`): `x64-release` -> `build-win64`,
`x64-debug` -> `build-win64-debug`, `x86-release` -> `build-win32`,
`x86-debug` -> `build-win32-debug`, hidden-style `win32-windows-vcpkg-shared`
(inherits `x86-release`). `testPresets` is empty.

> The `x86-*` presets still exist but the root project rejects 32-bit builds. Do not "fix"
> a 32-bit build error by editing the `FATAL_ERROR` block - the x64 constraint is
> intentional (x64 vcpkg packages, 64-bit RTC5 library).

## 3. Targets and output layout

All executables/libraries are written to `install/` (the `INSTALL_DIR` variable /
`RUNTIME_OUTPUT_DIRECTORY`):

- `install/MarcControl.dll` (main application, plus RTC5 DLL + `RTC5Dat.dat`,
  `RTC5Out.out`, `RTC5RBF.rbf`, and `open62541.dll` copied post-build)
- `install/MarcSLM_Launcher.exe` (GUI subsystem in non-Debug builds)
- `install/Demo3.exe` (copies RTC5 runtime files next to itself)
- `install/OPCUAServer.exe`, `install/OPCUASimulator.exe`

`install/` is a **build artifact directory** and is git-ignored. Never edit files in it.
There is no Qt DLL deployment step in the root build (Qt5Core/Gui/Widgets DLLs are already
present locally in `install/`; deployment is expected via `windeployqt` or the CPack module).
`cmake/installer/CMakeLists.txt` (CPack/NSIS) is **not** included by the root `CMakeLists.txt`
today - wire it in via `include(cmake/installer/CMakeLists.txt)` only when packaging is the
task, and note that it depends on `MARCSLM_VERSION_*` from `cmake/Version.cmake`.

## 4. Known build quirks (do not "fix" by accident)

- `include_directories(${CMAKE_CURRENT_SOURCE_DIR}/ui)` refers to a directory that does not
  exist in the repository - harmless, historical.
- `RTC5 Files/RTC5expl.c` is compiled directly into `MarcControl` and `Demo3`.
- `Demo3` is compiled with `/permissive` and `_CRT_NONSTDC_NO_DEPRECATE` because it uses
  legacy `main(void*, void*)` and POSIX `kbhit()`/`getch()`.
- `MarcControl` links with `/ignore:4006` and `/ignore:4217` (duplicate symbols / dllexport
  data-import warnings from the RTC5 import library).
- The project is MBCS: `-D_MBCS -UUNICODE -U_UNICODE`. Adding a `UNICODE` define will break
  the Windows API calls.
- `opcserver/opcserverua.h` embeds a machine IP as the default endpoint. Build-time values
  are fine to read; do not propagate them to new files.
- Windows CRLF: git reports `LF will be replaced by CRLF` for some sources. Keep the line
  endings of the file you edit (do not rewrite whole files to change endings).

## 5. Verification without a compiler

There is no test suite. When you cannot build (for example the toolchain or vcpkg is not
available in the sandbox), say so and verify instead by:

1. `git diff --stat` and reading the full diff.
2. Grep for every caller of a changed signature.
3. Confirming `CMakeLists.txt` source lists still match the files on disk.
4. Confirming the safety invariants in `01-architecture-and-safety.md` still hold.

Never report a build as successful unless you actually ran it and saw it succeed.
