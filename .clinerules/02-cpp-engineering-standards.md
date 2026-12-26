# 02 - C++ Engineering Standards

Scope: all C/C++ in `launcher/`, `controllers/`, `io/`, `scanner/`, `opcserver/`,
`OPCUAServer/`, `OPCUASimulator/`. Match the existing code in the module you are editing
rather than reformatting it.

## 1. Language and compiler settings

- **C++17**, no compiler extensions (`CMAKE_CXX_EXTENSIONS OFF`).
- MSVC is built with `/Zc:__cplusplus /permissive-`; the project defines
  `-DQT_NO_CONCEPTS -D_MBCS -UUNICODE -U_UNICODE`.
  So: **no C++20 features** (no concepts, no `<ranges>`, no `std::span`), and **do not rely
  on `UNICODE`/`_UNICODE`** - the codebase is MBCS/UTF-8, so keep using `std::string` /
  `QString::fromUtf8` and wide paths only where the API already takes `std::wstring`.
- `OPCUAServer`/`OPCUASimulator` compile with `/W4` (warnings not errors) and
  `_CRT_SECURE_NO_WARNINGS`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`.
- Never add a new third-party library. The approved set is Qt5, `open62541`,
  `nlohmann_json`, SCANLAB RTC5, and (standalone server only) `libmodbus`.

## 2. Naming conventions (as observed)

| Element | Convention | Examples |
| --- | --- | --- |
| Classes / structs | PascalCase | `ProcessController`, `StreamingMarcReader`, `PlcState` |
| Private members | `m_camelCase` | `m_stateContainer`, `m_ifstream`, `m_currentProject` |
| Functions / methods | camelCase | `readNextLayer()`, `triggerEmergencyStop()`, `runApplication` |
| Enum types | `enum class` PascalCase | `SafetyState`, `ProcessMode` |
| Constants | `UPPER_SNAKE` | `DEFAULT_SERVER_URL`, `CYLINDER_POSITION_MIN` |
| Namespaces | lowercase | `marc`, `slm_opcua` |

File naming is **not** uniform across modules (`readSlices.h`, `Scanner.h`,
`processcontroller.h`, `fail_safe_controller.h`). Follow the convention of the module you
are in, and never rename an existing file as part of an unrelated change.

Header guards: both `#pragma once` (`io/streamingmarcreader.h`) and
`#ifndef MARC_READSLICES_H` style are in use. Match the module.

## 3. Resources, ownership, threading

- RAII everywhere. No owning raw pointers, no `new`/`delete` in new code; prefer
  `std::unique_ptr`, `std::optional`, and Qt parent-child ownership for `QObject`s.
- `QObject` subclasses are non-copyable by design; use `Q_OBJECT` + signals when crossing
  thread boundaries, and pick an explicit `Qt::ConnectionType` if the receiver lives on
  another thread.
- Deleting copy operations explicitly (`= delete`) is the established pattern
  (`StreamingMarcReader`, `FailSafeController`, `PlcStateContainer::Guard`).
- Mutex-protected state must be reached through a guard object (`std::lock_guard`,
  `std::unique_lock`, `PlcStateContainer::Guard`), never through a raw `lock()/unlock()`
  pair in new code.
- Shared flags that are polled across threads are `std::atomic`.

## 4. Error handling

Three patterns exist and are all valid - pick the one the surrounding function already
uses:

1. **Exceptions** in `io/` readers: `throw std::runtime_error(...)` on unexpected EOF.
   Callers must catch at the thread/task boundary and convert to a status + log.
2. **`bool` + out-parameter** in `launcher/ProjectManager.*`
   (`bool applyJsonUpdate(const QJsonDocument&, QString* outError)`).
3. **Qt signals** for user-visible failures (`errorMessage(QString)`,
   `statusMessage(QString)`).

Never swallow an error silently; never turn a failure into a success return to keep a
build green.

## 5. Logging

- Inside `MarcControl` (Qt code): `qDebug()` / `qWarning()` / `qCritical()`.
- Inside the standalone OPC UA apps: `std::cout` / `std::cerr` with `[INFO]` / `[WARN]` /
  `[ERROR]` prefixes, plus the injected `logCallback` in `FailSafeController::Config`.
- Safety-relevant transitions must be logged with the reason string.

## 6. Style and hygiene

- Do not reformat, re-indent or re-wrap untouched code, and do not "fix" existing
  non-ASCII/mojibake comments - that generates noisy diffs on files with real changes.
- New code and comments: **ASCII only** (the repo already suffers from encoding damage in
  a few files).
- Prefer `const` correctness, `noexcept` on cheap accessors, and `explicit` on
  single-argument constructors - all three are already the house style.
- Keep functions that touch hardware short and single-purpose; document units in comments
  (positions are microns, timeouts are milliseconds) as the existing headers do.
- Use the existing Doxygen-style `/** @brief ... */` block comments for new public APIs in
  headers.

## 7. Tests

The repository has **no automated test suite** (`testPresets` is empty, no
`enable_testing()`, no test target). Do not claim test coverage, and do not introduce a
test framework as a side effect of another task - propose it first and get agreement on the
framework and directory layout.
