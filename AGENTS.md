# AGENTS.md - MarcSLM Control System

Entry point for **any** AI coding agent (Cline, GitHub Copilot, Claude Code, Cursor, ...)
working in this repository.

- Tool-facing rules: `.clinerules/` (read `01` first, every session)
- Durable project facts: `memory-bank/` (read `activeContext.md` first, every session)
- Human documentation: `README.md`, `docs/USER_GUIDE.md`

---

## 1. What this project is

**MarcSLM Control System v4.1.0** - Windows machine-control software for an industrial
Selective Laser Melting (SLM) metal 3D printer. It drives a SCANLAB RTC5 scan head,
streams `.marc` slice files layer-by-layer in real time, and synchronises the powder
("surface") cylinders plus the build sequence with a CoDeSys PLC over OPC UA.

| Aspect | Value |
| --- | --- |
| Language | C++17 (`CMAKE_CXX_STANDARD 17`, `CMAKE_CXX_EXTENSIONS OFF`) |
| Build system | CMake >= 3.16 (presets require >= 3.21), Ninja, vcpkg toolchain |
| Platform | **Windows x64 only** - root `CMakeLists.txt` raises `FATAL_ERROR` on 32-bit |
| UI | Qt 5 (Core, Gui, Widgets), AUTOMOC / AUTOUIC / AUTORCC |
| Dependencies | Qt5, `open62541` (OPC UA), `nlohmann_json`, SCANLAB RTC5 DLL + import lib, optional `libmodbus` (standalone OPC UA server only) |

## 2. Golden rules (non-negotiable)

1. **Safety first.** This software moves a Class-4 laser and precision motion axes. Never
   weaken, bypass, reorder or "temporarily disable" emergency-stop paths, laser interlocks,
   watchdogs, position limits or the OPC UA layer handshake.
   See `.clinerules/01-architecture-and-safety.md`.
2. **Never invent facts.** If something is not verifiable in the repository, write
   `TBD / Not verified in repo`. Do not fabricate APIs, paths, build output or test results.
3. **Read before you write.** Read the file you are changing and every caller/callee that
   its contract affects.
4. **Keep diffs minimal and reviewable.** No drive-by reformatting, no renames, no new
   third-party dependencies, no file moves unless explicitly requested.
5. **Do not disturb pre-existing working-tree changes.** See section 5.
6. **No destructive git operations** (`commit`, `push`, `reset --hard`, `checkout --`,
   `clean -fd`) unless the user explicitly asks for them in that message.
7. **Record durable facts** in `memory-bank/`. See `.clinerules/05-memory-bank.md`.

## 3. Repository map

| Path | Contents |
| --- | --- |
| `CMakeLists.txt` | Root build: `MarcControl` DLL, `MarcSLM_Launcher`, `Demo3`, adds `OPCUAServer/` and `OPCUASimulator/` |
| `cmake/` | `Version.cmake` (product/version macros), `installer/CMakeLists.txt` (CPack/NSIS - **not** yet included by the root build) |
| `launcher/` | Qt GUI: `main.cpp` (launcher exe), `MarcControlEntry.cpp` (DLL entry), `mainwindow.*`, `ProjectManager.*` |
| `controllers/` | Orchestration: `processcontroller`, `scannercontroller`, `opccontroller`, `scanstreamingmanager`, `slm_worker_manager` |
| `io/` | `.marc` parsing (`readSlices`, `streamingmarcreader`), `file2RTC`, `rtccommandblock`, `buildstyle`, `writeSVG`, vendored `nlohmann/json` |
| `scanner/` | `Scanner.*` (RTC5 wrapper), `Demo3.cpp` (standalone console demo target) |
| `opcserver/` | `opcserverua.*` - OPC UA client merged into `MarcControl.dll` |
| `OPCUAServer/` | Standalone production OPC UA server (`OPCUAServer` target): `slm_opcua_server`, `fail_safe_controller`, `codesys_plc_interface`, `plc_state` |
| `OPCUASimulator/` | Standalone OPC UA simulator target |
| `RTC5 Files/` | SCANLAB vendor SDK: headers, import libs, firmware/data files, sample wrappers |
| `docs/` | `USER_GUIDE.md` |
| `install/` | Build output directory (**ignored**) |
| `Models/`, `DemoFiles/`, `build-*/`, `.vs/` | Local data / legacy vendor samples / build trees (**ignored**) |

## 4. Build (summary - full detail in `.clinerules/03-build-and-toolchain.md`)

```powershell
# Requires an "x64 Native Tools Command Prompt for VS" shell (INCLUDE / LIB must be set)
cmake --preset x64-release
cmake --build --preset x64-release
```

- Presets: `x64-release`, `x64-debug` (supported); `x86-*` presets exist in
  `CMakePresets.json` but the root project rejects 32-bit builds.
- Outputs land in `install/` (`MarcControl.dll`, `MarcSLM_Launcher.exe`, `Demo3.exe`,
  `OPCUAServer.exe`, `OPCUASimulator.exe`, RTC5 runtime files).
- There is **no automated test suite** in this repository (`testPresets` is empty, no
  `enable_testing()`). Do not claim that tests passed.

## 5. Working-tree hygiene

The repository is normally left with local modifications. Before editing, run
`git status --short` and diff your own work against that snapshot - never stage, revert or
reformat files that were already dirty when you started.

Untracked-but-ignored paths (`install/`, `build-*`, `Models/`, `DemoFiles/`, `.vs/`) are
machine-local. Never read them as a source of truth for the current design, and never copy
values (paths, IPs, build flags) out of them into source files.

## 6. Definition of done

- [ ] Change compiles cleanly for x64 (or: state clearly that it was not built, and why).
- [ ] Safety invariants in `.clinerules/01-architecture-and-safety.md` still hold.
- [ ] `git status --short` shows only the intended files, and no pre-existing dirty file
      was modified by accident.
- [ ] New durable facts recorded in `memory-bank/`; anything unverified marked `TBD`.
- [ ] Hand-off summary written per `.clinerules/04-plan-act-and-handoff.md`.

## 7. Known traps

- `.vs/CopilotSnapshots/` contains thousands of stale copies of source files. Never treat
  them as current code and never edit them. Always work in the real source directories.
- `opcserver/opcserverua.h` has a machine-specific default endpoint
  (`opc.tcp://192.168.1.10:4840`, with `opc.tcp://localhost:4840` commented out). It is not
  a secret, but treat IP addresses and endpoints as deployment configuration.
- `OPCUAServer/*.md` contain several long, partially contradictory deployment guides;
  where they disagree with source code, **source code wins**.
- The root build performs no Qt DLL deployment step (deliberate: no hard-coded vcpkg paths).
  Use `windeployqt` or the CPack module if you need a redistributable folder.
- `install/` is a build output directory shared by every target; it is not source.

