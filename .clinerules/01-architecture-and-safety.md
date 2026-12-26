# 01 - Architecture and Safety Invariants

Scope: every file in this repository. These invariants describe how the system is wired
today and what must never change silently.

## 1. Module map (verified against `CMakeLists.txt`)

| Target | Built from | Role |
| --- | --- | --- |
| `MarcControl` (SHARED, `MarcControl.dll`) | `launcher/MarcControlEntry.cpp`, `launcher/mainwindow.*`, `launcher/ProjectManager.*`, `controllers/*`, `io/*`, `opcserver/opcserverua.*`, `scanner/Scanner.*`, `RTC5 Files/RTC5expl.c` | Entire application logic + GUI, exported as a DLL via `MarcControl.h` |
| `MarcSLM_Launcher` (exe) | `launcher/main.cpp` | Thin loader: applies `updates/MarcControl.dll.new`, loads `MarcControl.dll` with `QLibrary`, calls `initializeDLL` / `runApplication` / `shutdownDLL` |
| `Demo3` (exe) | `scanner/Demo3.cpp` | Standalone RTC5 console demo (legacy MSVC `/permissive`) |
| `OPCUAServer` (exe) | `OPCUAServer/{main,slm_opcua_server,fail_safe_controller,codesys_plc_interface}.cpp` | Production OPC UA server bridging to a CoDeSys PLC (Modbus TCP via optional libmodbus) |
| `OPCUASimulator` (exe) | `OPCUASimulator/main.cpp`, `opcua_sim_server.*` | Local PLC simulator for development |

Exported DLL surface (`launcher/MarcControl.h`, `extern "C"`): `runApplication`,
`getVersion`, `getBuildDate`, `getProductName`, `getCompanyName`, `isCompatible`,
`initializeDLL`, `shutdownDLL`. **Do not change these signatures** - the launcher resolves
them by name at runtime, so a mismatch fails only at runtime, never at compile time.

## 2. Data flow (build execution)

```
.marc slice file
  -> marc::StreamingMarcReader   (io/streamingmarcreader.*)   sequential, one layer at a time
  -> marc::Layer / Hatch / Polyline / Polygon / Circle        (io/readSlices.h)
  -> RTCCommandBlock                                          (io/rtccommandblock.*)
  -> Scanner / RTC5 DLL                                       (scanner/Scanner.*, RTC5 Files/RTC5expl.c)
```

Orchestration: `MainWindow` -> `ProcessController` -> `ScanStreamingManager`,
`ScannerController`, `OPCController`, `SLMWorkerManager`. Runtime modes are
`enum class ProcessMode { Production, Test }`.

## 3. Threading model

- **Streaming is producer/consumer**: a producer thread reads MARC layers and builds
  `RTCCommandBlock`s; the consumer thread owns the `Scanner` and executes them. Keep this
  split - the RTC5 execution path must not block on file I/O.
- **OPC work runs on its own worker thread**: `SLMWorkerManager` owns a dedicated
  `std::thread` and owns the `OPCServerManagerUA` instance (and COM state). Never call
  `OPCServerManagerUA` from the GUI thread, and never create a second instance.
- **RTC5 global state is process-wide and NOT thread-safe** (vendor DLL). Access is
  serialised through the `RTC5DLLManager` singleton with an atomic reference count. Any new
  RTC5 entry point must go through that manager, and `RTC5DLLManager` must outlive every
  `Scanner` instance (release before DLL unload).
- `PlcStateContainer` in `OPCUAServer/plc_state.h` is the only sanctioned way to touch PLC
  state from multiple threads (`PlcStateContainer::lock()` -> RAII `Guard`).

## 4. Safety invariants - MUST hold after any change

1. **Fail-safe default.** Loss of communication, exception, watchdog timeout or
   out-of-range value must drive hardware to a safe state. Never make a failure path leave
   the laser armed or motion running.
   (`FailSafeController::writeSafeState`, `PlcState::resetToSafe`.)
2. **Emergency stop is sticky.** `SafetyState::EMERGENCY` can only be left through
   `resetFromEmergency()` after pre-flight checks. Never add an implicit / automatic
   clear, and never lower `FailSafeController::Config` defaults (`autoRecovery = false`,
   `maxRecoveryAttempts = 3`, `watchdogTimeoutMs = 5000`).
3. **Laser arming is explicit.** Never leave the laser armed across an error return, a
   cancelled build, or a mode switch (`ProcessMode::Test` <-> `Production`). Pilot-beam /
   arming modes are enumerated in `scanner/Scanner.h`; do not add raw magic numbers.
4. **Position limits are hard limits.** `slm_opcua::limits` (`CYLINDER_POSITION_MIN/MAX`
   +/-500000 microns, `MAX_LAYER_COUNT` 100000, `MAX_DELTA_STEP` 10000) and
   `PlcState::validatePositions()` are mechanical-protection limits. Never widen them to
   make something pass, and never bypass validation before writing a position.
5. **Watchdog must be fed from a real loop.** Do not add a timer that feeds the watchdog
   unconditionally - a watchdog that cannot expire is not a watchdog.
6. **`resetToSafe()` must not invent positions.** Positions require physical homing; do not
   write zeroes into them from a reset path.
7. **No blocking work on the UI thread** and no sleeps in the scan/OPC paths.
8. **Layer handshake stays request/acknowledge.** The PLC signals readiness and completion
   through `Layer_Ready`, `SurfaceStepFlag`, `LaySurface*`, `StartUp*` flags; never set a
   `*_Done` flag optimistically before the corresponding hardware step completed.

## 5. OPC UA contract

- Client default endpoint: `opcserver/opcserverua.h` -> `DEFAULT_SERVER_URL`
  (currently `opc.tcp://192.168.1.10:4840`, with `opc.tcp://localhost:4840` commented out).
  Timeout 5000 ms, `DEFAULT_NAMESPACE_INDEX = 2`. Treat all three as deployment
  configuration; do not hard-code new addresses elsewhere.
- PLC-side nodes live in namespace 4 on a CoDeSys/CECC-D controller, e.g.
  `ns=4;s=|var|CECC-D.Application.MakeSurface.*` and
  `ns=4;s=|var|CECC-D.Application.StartUpSequence.StartUp`. Variable names/types mirror
  `slm_opcua::PlcState` and must stay in sync with the PLC project (`vars.txt`).
- Server-generated compatibility aliases (`LaySurface`, `MakeSurface_Done`,
  `LaySurface_Done`, `StartSurfaces`) exist only so older clients keep working. Do not
  remove them without checking `docs/USER_GUIDE.md` and the PLC export in `vars.txt`.
- `MarcControl` is compiled with `MARCSLM_HAS_OPEN62541` = 0 or 1. Code behind `open62541`
  must still compile when the package is absent (the `find_package(... QUIET)` branch).

## 6. Change control

- Adding or removing a source file means editing `CMakeLists.txt` (root) or the relevant
  `OPCUAServer/CMakeLists.txt` / `OPCUASimulator/CMakeLists.txt` in the same change.
- Never commit `install/`, `build-*`, `Models/`, `DemoFiles/`, `.vs/` or any binary, except
  the intentionally tracked vendor files in `RTC5 Files/` and `scanner/RTC5DLL.lib`.
- Never edit `.vs/CopilotSnapshots/**` - they are stale snapshots, not source.
- If a change touches safety logic, the hand-off must say so explicitly and list the
  invariants above that were reviewed.

