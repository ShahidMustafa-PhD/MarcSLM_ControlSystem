# System Patterns

## Layering

```
Presentation   launcher/mainwindow.*  launcher/RibbonBar.*  launcher/RibbonIcons.*
3D Simulation  launcher/SimViewport3D.*  launcher/SimTelemetryHud.*  launcher/ThermalLegendWidget.*
               controllers/simplaybackcontroller.*  controllers/simlayercompiler.*
               controllers/simulationmanager.*  controllers/structuredlogbuffer.*
Project I/O    launcher/ProjectManager.*  (QJsonDocument, atomic write + backup)
Orchestration  controllers/processcontroller.*  (ProcessMode Production|Test)
Coordinators   controllers/scannercontroller.*   controllers/opccontroller.*
               controllers/scanstreamingmanager.*  controllers/slm_worker_manager.*
Domain I/O     io/readSlices.*  io/streamingmarcreader.*  io/rtccommandblock.*
               io/buildstyle.*  io/file2RTC.*  io/writeSVG.*
               io/MarcFormatV2.*  io/marcformatdispatch.*  io/marcv2jobvalidator.*
               io/marcv2svg.*  io/thermalsegmentpalette.h  io/rtcunits.h
Devices        scanner/Scanner.*  (RTC5)   opcserver/opcserverua.*  (OPC UA client)
Standalone     OPCUAServer/ (production server)   OPCUASimulator/ (bench simulator)
```

`MainWindow` never talks to hardware directly. `ProcessController` is the single live
workflow owner; device access goes through the coordinators. Simulation modules
(`simlayercompiler`, `simplaybackcontroller`, `simulationmanager`, `SimViewport3D`,
`SimTelemetryHud`, `ThermalLegendWidget`) enforce a **compile-time hardware barrier**:
they include neither `Scanner.h` nor `opcserverua.h`.

## Process/thread model

| Context | Owner | Rules |
| --- | --- | --- |
| GUI & OpenGL thread | `MainWindow`, `SimViewport3D`, `SimPlaybackController` (60 Hz clock) | No blocking I/O, no device calls; OpenGL VAO/VBO mutations run strictly inside `SimViewport3D` GL context |
| Sim I/O streamer thread | `SimPlaybackController` | Owns read-only `Marc::MarcV2Reader`; maintains bounded 2-layer lookahead of `CompiledLayerPlayback` and cancellable epoch-guarded `seekToLayer` rebuilds |
| Sim batch SVG thread | `SimulationManager` | Background `.marc` v2 -> SVG batch export |
| MARC producer thread | `ScanStreamingManager` | Sequential `StreamingMarcReader` reads, builds `RTCCommandBlock`s, never loads the whole file |
| Scan consumer thread | `ScanStreamingManager` | Owns `Scanner`; executes command blocks; must not do file I/O |
| OPC worker thread | `SLMWorkerManager` | Owns the single `OPCServerManagerUA` instance and COM state (`std::thread`) |
| OPC UA server loop | `OPCUAServer` (`open62541` `UA_Server`) | Iterates from `main.cpp`; all state access via `PlcStateContainer` guard |

## Cross-cutting patterns

- **Singleton with refcount for vendor global state.** Every live `Scanner` goes through
  `RTC5DLLManager` (atomic reference count).
- **Two-tier memory-bounded 3D rendering.** Active layer $k$ renders at full scan-vector
  fidelity from a single reusable VBO (`glDrawArrays` prefix count); completed layers
  $0 \dots k-1$ discard dense interior hatches and append simplified outer-perimeter loops
  into chunked 64K-vertex GPU VBOs capped at `128 MB` VRAM (`SimViewport3D`).
- **Persistent `QTextEdit` log lifetime.** `OPCController`, `ScannerController`, and
  `ProcessController` hold `QTextEdit* textEdit` passed at startup. Hiding the Progress Log
  panel hides `m_progressLogPanel` without destroying `textEdit`.
- **Fail-safe by construction.** `EMERGENCY STOP` is pinned in the Top Ribbon Quick Access
  bar so it remains visible and active across all tabs and collapsed Ribbon states.
- **DLL + thin loader.** `MarcControl.dll` exports 8 `extern "C"` symbols resolved at
  runtime by `MarcSLM_Launcher.exe`.
