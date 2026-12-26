# MarcSLM Industrial Top Ribbon & Glossy CAD/AM UI Architecture Plan

> [!NOTE]
> **Scope:** Planning only — zero files in `D:\SLM-Slicer` have been modified, created, or deleted. Every file path, class, widget, slot, shortcut, and VTK property cited below has been verified directly from the repository.

---

## 1. Grounded Codebase & UI Audit (`D:\SLM-Slicer`)

### 1.1 Toolchain & Framework Stack
- **Compiler & Build:** MSVC (`cl.exe`, C++17, `/W4` on new modules), CMake 3.28+, Ninja (`CMakePresets.json`: `core-tests`, `debug`, `release`; invoked via `scripts\build.cmd`).
- **Qt 6.9.3 Modules Already Linked:** `Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets`, `Qt6::Svg`, `Qt6::Xml`, `Qt6::Concurrent`, `Qt6::SvgWidgets` on `MarcSLM`; `Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets` on `MarcPresentation` (`presentation/CMakeLists.txt`). `CMAKE_AUTOMOC ON`, `CMAKE_AUTORCC ON`, `CMAKE_AUTOUIC ON` are already enabled in `CMakeLists.txt`.
- **VTK 9.5 (Static):** Linked into `MarcInfrastructure` and `MarcSLM` with `0 vtk*.dll` runtime dependencies (`RenderingCore`, `RenderingOpenGL2`, `RenderingAnnotation`, `InteractionWidgets`, `GUISupportQt`, etc.).
- **UI Definition Method:** **100% programmatic Qt layouts** inside `MainWindow::setupUserInterface()` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L70-L125)). `marc_qtsrc/mainwindow.ui` is compiled by AUTOUIC but **never instantiated** (`ui` remains `nullptr`).
- **Existing Icon Resources:** [marc_qtsrc/resources.qrc](file:///D:/SLM-Slicer/marc_qtsrc/resources.qrc) contains only 3 raster PNGs (`icons/icon.png`, `icons/icon2.png`, `icons/icon3.png`). No SVG icon library exists yet.

### 1.2 Complete Existing UI Control Inventory (36 Verified Controls)
Every existing interactive control across `MainWindow`, `SceneObjectListWidget`, and `TransformInspectorWidget` has been verified:

| # | Current Control / Label | Owning Class & Location | Existing Handler / Slot | Current Enable / State Rules |
|---|---|---|---|---|
| 1 | `btnSlice` ("Slice") | `MainWindow` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L209-L225)) | `onSliceButtonClicked()` | Disabled while `m_sliceThread` runs |
| 2 | `btnGenerateSupports` ("Generate Supports") | `MainWindow` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L227-L243)) | `onGenerateSupportsButtonClicked()` (`Ctrl+G`) | Disabled while slicing or support preview is busy |
| 3 | `chkAutoSupports` ("Auto-Update Supports") | `MainWindow` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L245-L247)) | `SupportPreviewController::setAutoUpdateEnabled(bool)` | Always enabled; default unchecked |
| 4 | `btnConfigIni` ("Add Config JSON") | `MainWindow` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L249-L250)) | `onAddConfigsButtonClicked()` -> `onLoadBuildConfigurationRequested()` | Always enabled; opens file dialog |
| 5 | `btnShowHatches` ("Layer Preview") | `MainWindow` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L251)) | `onShowHatchesButtonClicked()` -> `onLayerViewerRequested()` | Always enabled; opens/raises modeless `LayerPreviewWindow` |
| 6 | `cmbPlacementMode` ("GUI Explicit XYZ" / "DLL Auto-Arrange") | `MainWindow` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L264-L270)) | Updates `m_placementMode` & `m_supportController->setPlacementMode()` | Always enabled; default index `0` (`GUI Explicit XYZ`) |
| 7 | `btnSettings` ("Settings") | `MainWindow` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L272)) | `onSettingsButtonClicked()` | Always enabled; opens `GlobalSettingsDialog` |
| 8–11 | Mode Buttons `Q`, `T`, `R`, `F` | `MainWindow` viewport header ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L465-L479)) | `m_viewport->setMode(Select / Translate / Rotate / LayFlat)` | Always enabled (currently non-checkable — no active-mode highlight!) |
| 12–17 | Camera Presets `Iso`, `Top`, `Front`, `Back`, `Left`, `Right` | `MainWindow` viewport header ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L481-L503)) | `m_viewport->setCameraPreset(...)` (`0`–`5`) | Always enabled |
| 18 | Camera `Fit` | `MainWindow` viewport header ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L505-L511)) | `m_viewport->fitAll()` (`Space`) | Always enabled |
| 19 | `btnToggleSupportsVis` ("Supports: ON/OFF") | `MainWindow` viewport header ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L519-L524)) | `m_viewport->setGlobalSupportsVisible(bool)` | Checkable; default checked |
| 20 | `cmbSupportStyle` ("Translucent / Solid / Wireframe") | `MainWindow` viewport header ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L526-L553)) | `m_viewport->setSupportDisplayStyle(...)` | Always enabled; disables opacity slider unless `Translucent` |
| 21 | `sldSupportOpacity` (`15–100%`) | `MainWindow` viewport header ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L555-L560)) | `m_viewport->setSupportOpacity(val / 100.0)` | Enabled only when style is `Translucent` |
| 22 | `addButton` ("Add STL") | `SceneObjectListWidget` ([SceneObjectListWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/SceneObjectListWidget.cpp#L35)) | `addFiles()` -> `MainWindow::importModelFiles()` | Always enabled |
| 23 | `duplicateButton` ("Duplicate", `Ctrl+D`) | `SceneObjectListWidget` ([SceneObjectListWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/SceneObjectListWidget.cpp#L36)) | `duplicateSelection()` (`AddPartsCommand`) | Active when `>= 1` part selected |
| 24 | `deleteButton` ("Delete", `Del`) | `SceneObjectListWidget` ([SceneObjectListWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/SceneObjectListWidget.cpp#L37)) | `deleteSelection()` (`RemovePartsCommand`) | Active when `>= 1` part selected |
| 25 | `arrangeButton` ("Auto-Arrange") | `SceneObjectListWidget` ([SceneObjectListWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/SceneObjectListWidget.cpp#L38)) | `autoArrange()` (`TransformPartsCommand`) | Active when plate non-empty |
| 26 | Object Tree Context Menu (11 actions) | `SceneObjectListWidget` ([SceneObjectListWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/SceneObjectListWidget.cpp#L86-L135)) | Edit/Copy/Paste/Reset Part Params, Per-Part Supports, Load Support STL, Focus, Reset Transform | Context-sensitive on selected part(s) |
| 27 | `dropButton` ("Seat Z=0") | `TransformInspectorWidget` ([TransformInspectorWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/TransformInspectorWidget.cpp#L97)) | `computeDroppedToPlateTransform` | Enabled when 1 part selected |
| 28 | `centerButton` ("Center XY") | `TransformInspectorWidget` ([TransformInspectorWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/TransformInspectorWidget.cpp#L99)) | `computeCenteredOnPlateTransform` | Enabled when 1 part selected |
| 29 | `resetButton` ("Reset Rot") | `TransformInspectorWidget` ([TransformInspectorWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/TransformInspectorWidget.cpp#L101)) | Reset orientation preserving `zLift` | Enabled when 1 part selected |
| 30 | `m_partParamsBtn` ("Edit Part DMLS Parameters...", `Ctrl+P`) | `TransformInspectorWidget` ([TransformInspectorWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/TransformInspectorWidget.cpp#L109-L125)) | `MainWindow::openPartParametersDialog(selectedIds)` | Enabled when `>= 1` part selected |
| 31 | `clearSupportsBtn` ("Clear All 3D Supports") | `MainWindow` right sidebar ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L714-L722)) | `m_scene->clearAllSupports()` | Always enabled (best enabled when any support exists) |
| 32 | `clearLogBtn` ("Clear Log") | `MainWindow` right sidebar ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L724-L727)) | `textEdit->clear()` | Always enabled |
| 33–34 | `Undo` (`Ctrl+Z`) / `Redo` (`Ctrl+Y`) | `MainWindow` (`m_undoStack`, [mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L832-L839)) | `QUndoStack::undo()` / `redo()` | Managed automatically by `QUndoStack` (`canUndo` / `canRedo`) |
| 35 | `Focus Selected Part` (`Z`) | `MainWindow` shortcut ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L860-L864)) | `m_viewport->focusPart(...)` | Active when `>= 1` part selected |
| 36 | `Load Build Style JSON` (`onLoadBuildStyleRequested`) | `MainWindow` ([mainwindow.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp#L1332)) | `onLoadBuildStyleRequested()` (currently unexposed legacy slot; unified config embeds all 22 styles) | Keep optionally in `File -> Import Legacy Styles...` or omit if unified config supersedes it |

### 1.3 Current Viewport, Styling & Layout Debt
- **Scattered Inline Stylesheets:** 15+ hardcoded light-mode `setStyleSheet(...)` blocks are duplicated across `mainwindow.cpp`, `TransformInspectorWidget.cpp`, `GlobalSettingsDialog.cpp`, `PartConfigDialog.cpp`, `ConfigParameterFormWidget.cpp`, `LaserScanStylesWidget.cpp`, and `LayerPreviewWindow.cpp`.
- **Cramped Rigid Layout:** `MainWindow` packs `leftSidebar` (`290–360 px`) + `contentArea` + `rightSidebar` (`320–450 px`) into a non-resizable `QHBoxLayout` with `setMinimumSize(1240, 800)` — leaving only ~640 px for the 3D viewport on `1366×768` laptops and clipping vertically!
- **Flat Utilitarian VTK Scene:** `BuildPlateViewport` ([BuildPlateViewport.cpp](file:///D:/SLM-Slicer/infrastructure/vtk/BuildPlateViewport.cpp#L44-L234)) uses a flat light gray background `(0.94, 0.96, 0.98)` and flat gray disk `(0.82, 0.85, 0.88)`. Part colors are already cleanly structured: **Unselected Green** `(0.22, 0.66, 0.42)`, **Selected Blue** `(0.25, 0.68, 0.95)`, **Warning Red** `(0.90, 0.28, 0.24)`, and **Fresh Supports Amber/Gold** `(0.88, 0.58, 0.16)` — these MUST be preserved!
- **Dead / Stale UI Code:** `MainWindow::btnMenu`, `btnHome`, `activateButton()`, `animateSidebarToggle()`, `onToggleSidebarClicked()`, and `marc_qtsrc/mainwindow.ui` are unused remnants that can be retired cleanly during the ribbon migration.

---

## 2. Industrial Top Ribbon Architecture & 1-to-1 Control Migration

### 2.1 Ribbon Shell Structure (`IndustrialRibbonBar` in `presentation/widgets/`)
Built with native Qt widgets (`QWidget`, `QTabBar`, `QStackedWidget`, `QToolButton`, `QFrame`) + `QPainter` specular sheen polish (zero external SDKs):

```
┌───────────────────────────────────────────────────────────────────────────────────────────────┐
│ [MarcSLM] │ [+] Add  [↺] Undo  [↻] Redo  [⚙] Settings  [⚡ Slice] │ [File][Edit][Prepare]... [☀/🌙][▲] │
├───────────────────────────────────────────────────────────────────────────────────────────────┤
│  ┌──────────────┐  ┌───────────────────────┐  ┌──────────────────────────┐  ┌──────────────┐  │
│  │  [Large 32px │  │ [18px] Top   [18px].. │  │ [Large 32px]  [18px] ... │  │  [Large 32px │  │
│  │   Button]    │  │ [18px] Front [18px].. │  │  Action       [18px] ... │  │   Hero CTA]  │  │
│  │  Group Name  │  │      Group Name       │  │        Group Name        │  │  Group Name  │  │
│  └──────────────┘  └───────────────────────┘  └──────────────────────────┘  └──────────────┘  │
└───────────────────────────────────────────────────────────────────────────────────────────────┘
```

- **Quick Access Toolbar (QAT, `32 px` top strip):**
  - Left: Brand emblem (`MarcSLM` glossy badge) + always-one-click **Add STL**, **Undo (`Ctrl+Z`)**, **Redo (`Ctrl+Y`)**, **Global Settings**, and a compact glossy **Slice** quick-launch button.
  - Center: Sleek `QTabBar` (`File` | `Edit` | `Prepare` | `Supports` | `Slice` | `View` | `Settings`) with glowing active-tab accent underline.
  - Right: **Glossy Dark / Brushed Silver Light** theme toggle button + **Collapse / Expand Ribbon** chevron (`Ctrl+F1` or double-click active tab).
- **Ribbon Content Strip (`96 px` expanded, `0 px` collapsed):**
  - Composed of elevated `RibbonGroupWidget` cards with `1px` specular top rim, vertical divider hairlines, large `32×32` vertical `QToolButton`s for primary actions, 2–3 row stacked `18×18` compact `QToolButton`s for secondary actions, and subtle centered group-title footers.
- **No Fake / Dead Buttons:** Every single button in all 7 tabs maps directly to a verified existing capability in `D:\SLM-Slicer`.

### 2.2 Mandatory 1-to-1 Control Migration Matrix

| Ribbon Tab | Command Group | Control & Size | Icon Palette | Shortcut | Existing Handler / Behavior (100% Preserved) | Enable / State Rule |
|---|---|---|---|---|---|---|
| **Quick Access** | *(Always visible)* | Add STL, Undo, Redo, Settings, Quick Slice, Theme Toggle, Collapse | Multi-color `18px` | `Ctrl+O`, `Ctrl+Z/Y`, `Ctrl+F1` | Mirrors primary actions below | Mirrors target action state |
| **`File`** | **Models** | **Add STL Models** *(Large)* | Emerald `#10B981` | `Ctrl+O` | `MainWindow::onLoadSTLModelsRequested()` / `importModelFiles()` | Always enabled |
| **`File`** | **Models** | **Clear Build Plate** *(Compact)* | Crimson `#EF4444` | — | `RemovePartsCommand` for all parts (undoable, with confirm if >0) | Enabled when `partCount() > 0` |
| **`File`** | **Configuration** | **Load Config JSONC** *(Large)* | Violet `#8B5CF6` | — | `MainWindow::onLoadBuildConfigurationRequested()` | Always enabled |
| **`File`** | **Configuration** | **Global Settings...** *(Compact)* | Violet `#A78BFA` | `Ctrl+,` | `MainWindow::onSettingsButtonClicked()` | Always enabled |
| **`File`** | **Configuration** | **Exit** *(Compact)* | Slate `#94A3B8` | `Alt+F4` | `MainWindow::close()` | Always enabled |
| **`Edit`** | **History** | **Undo** *(Large)*, **Redo** *(Large)* | Sapphire `#60A5FA` | `Ctrl+Z`, `Ctrl+Y` | `m_undoStack->createUndoAction/RedoAction` | `canUndo` / `canRedo` |
| **`Edit`** | **Selection & Parts** | **Duplicate** *(Large)* | Teal `#06B6D4` | `Ctrl+D` | `m_objectList->duplicateSelection()` | Enabled when `selection >= 1` |
| **`Edit`** | **Selection & Parts** | **Delete** *(Large)* | Crimson `#EF4444` | `Del` | `m_objectList->deleteSelection()` | Enabled when `selection >= 1` |
| **`Edit`** | **Selection & Parts** | **Select All** *(Compact)*, **Clear Selection** *(Compact)* | Sapphire `#3B82F6` | `Ctrl+A`, `Esc` | `m_scene->selectAll()` / `clearSelection()` | Enabled when `partCount() > 0` |
| **`Edit`** | **Build Plate Layout** | **Auto-Arrange** *(Large)* | Emerald `#10B981` | — | `m_objectList->autoArrange()` | Enabled when `partCount() > 0` |
| **`Edit`** | **Build Plate Layout** | **Seat Z=0** *(Compact)*, **Center XY** *(Compact)*, **Reset Rotation** *(Compact)* | Teal `#06B6D4` | — | `TransformInspectorWidget` / `BuildPlateScene` transform commands (undoable) | Enabled when `selection == 1` |
| **`Edit`** | **Per-Part Experiment** | **Part Parameters...** *(Large)* | Violet `#8B5CF6` | `Ctrl+P` | `MainWindow::openPartParametersDialog(selectedIds)` | Enabled when `selection >= 1` |
| **`Prepare`** | **Transform Tools** | **Select (`Q`)**, **Move (`T`)**, **Rotate (`R`)**, **Lay Flat (`F`)** *(Large checkable exclusive group)* | Sapphire `#3B82F6` | `Q`, `T`, `R`, `F` | `m_viewport->setMode(...)` *(now checkable with active glow indicator synced with viewport!)* | Always enabled |
| **`Prepare`** | **Placement Ownership** | **Placement Mode Combo** (`GUI Explicit XYZ` / `DLL Auto-Arrange`) *(Embedded widget)* | Teal `#06B6D4` | — | Updates `m_placementMode` & `m_supportController->setPlacementMode()` | Always enabled |
| **`Prepare`** | **Part Alignment** | **Seat Z=0**, **Center XY**, **Reset Rot** *(Compact)* | Emerald `#10B981` | — | Quick access to placement helpers while orienting | Enabled when `selection == 1` |
| **`Supports`** | **Generation** | **Generate Supports** *(Large)* | Amber `#F59E0B` | `Ctrl+G` | `MainWindow::onGenerateSupportsButtonClicked()` | Disabled while slicing or generating |
| **`Supports`** | **Generation** | **Auto-Update Supports** *(Compact toggle)*, **Clear All Supports** *(Compact)* | Amber `#FBBF24` / Coral `#EF4444` | — | `m_supportController->setAutoUpdateEnabled(bool)` / `m_scene->clearAllSupports()` | Always / when supports exist |
| **`Supports`** | **Display & Material** | **Show/Hide Supports** *(Large checkable)* | Amber `#F59E0B` | — | `m_viewport->setGlobalSupportsVisible(bool)` | Always enabled |
| **`Supports`** | **Display & Material** | **Style Combo** (`Translucent/Solid/Wireframe`) + **Opacity Slider** (`15–100%`) *(Embedded)* | Amber `#FBBF24` | — | `m_viewport->setSupportDisplayStyle()` / `setSupportOpacity()` | Opacity enabled when `Translucent` |
| **`Slice`** | **Build Generation** | **SLICE & EXPORT** *(Glossy Hero Large CTA Button)* | Sunset Orange `#F97316→#EA580C` | `Ctrl+B` | `MainWindow::onSliceButtonClicked()` | Disabled while slicing |
| **`Slice`** | **Build Generation** | **Cancel Slicing** *(Compact)* | Crimson `#EF4444` | — | `m_apiService->cancelActiveOperation()` | Enabled ONLY while slicing/generating |
| **`Slice`** | **Inspection & Output** | **Layer Preview** *(Large)* | Emerald `#10B981` | `Ctrl+L` | `MainWindow::onLayerViewerRequested()` -> `LayerPreviewWindow` | Always enabled |
| **`Slice`** | **Inspection & Output** | **Open Output Folder** *(Compact)* | Teal `#06B6D4` | — | `QDesktopServices::openUrl(<exeDir>/OutPut)` | Always enabled |
| **`View`** | **Camera Presets** | **Fit All** *(Large)*, **Focus Selected** *(Compact)* | Sapphire `#3B82F6` | `Space`, `Z` | `m_viewport->fitAll()` / `focusPart()` | Always / `selection >= 1` |
| **`View`** | **Camera Presets** | **Iso**, **Top**, **Front**, **Back**, **Left**, **Right** *(2×3 Compact grid)* | Sapphire `#60A5FA` | `0`–`5` | `m_viewport->setCameraPreset(...)` | Always enabled |
| **`View`** | **Panels & Log** | **Models Panel**, **Transform Inspector**, **Operation Log** *(Checkable)*, **Clear Log** *(Compact)* | Indigo `#818CF8` | — | Toggle dock visibility (`QDockWidget::toggleViewAction()`) / `textEdit->clear()` | Always enabled |
| **`View`** | **Appearance** | **Theme Toggle** (`Midnight Dark` / `Brushed Silver Light`) *(Large)* | Gold `#FBBF24` | — | `ThemeManager::instance().setTheme(...)` | Always enabled |
| **`Settings`** | **DMLS Process & Laser** | **Global Build Settings** *(Large)* | Violet `#8B5CF6` | `Ctrl+,` | `MainWindow::onSettingsButtonClicked()` (Tab 0: Core & Machine) | Always enabled |
| **`Settings`** | **DMLS Process & Laser** | **Laser Scan Styles (22)** *(Large)* | Sunset Orange `#F97316` | — | Opens `GlobalSettingsDialog` directly on the **Laser Scan Styles (22)** tab! | Always enabled |
| **`Settings`** | **DMLS Process & Laser** | **Part Parameters...** *(Compact)*, **Load JSONC...** *(Compact)* | Violet `#A78BFA` | `Ctrl+P` | `openPartParametersDialog()` / `onLoadBuildConfigurationRequested()` | `selection >= 1` / always |

> [!TIP]
> Keeping compact **Add / Dup / Del** micro-buttons inside the Models dock header AND **Seat / Center / Reset** inside the Transform Inspector preserves rapid mouse-local muscle memory while the Ribbon provides the full, structured command hierarchy. The redundant old `ribbonBar` (55 px) and cluttered `viewportHeader` (45 px) are retired completely, freeing **+45 px of vertical 3D viewport height**!

---

## 3. Sophisticated, Colorful & Shiny Visual Design System

### 3.1 Centralized `ThemeManager` (`presentation/theme/ThemeManager.hpp/.cpp`)
All colors, gradients, radii, font sizes, and QSS templates live in ONE singleton/service (`ThemeManager`) applying `qApp->setStyleSheet(buildGlobalQss(theme))` and emitting `themeChanged(AppTheme)` so `BuildPlateViewport`, `GlobalSettingsDialog`, `PartConfigDialog`, `LayerPreviewWindow`, and all docks stay 100% synchronized. Zero scattered inline `setStyleSheet(...)` calls in business-logic classes!

### 3.2 Dual Glossy Palette Tokens
| Token | **Midnight Precision Dark** *(Default)* | **Brushed Silver Light** |
|---|---|---|
| Window / Canvas Chrome | `#0B1120` | `#E8EEF5` |
| Ribbon Top Sheen Gradient | `qlineargradient(y1:0, y2:1, 0:#243247, 0.48:#1A2538, 0.52:#151F30, 1:#111927)` | `qlineargradient(y1:0, y2:1, 0:#FFFFFF, 0.48:#F1F5F9, 0.52:#E6ECF4, 1:#DCE4EE)` |
| Ribbon Group Card Surface | `rgba(30, 41, 59, 0.88)` + `1px solid rgba(255,255,255,0.10)` top specular rim | `qlineargradient(y1:0, y2:1, 0:#FFFFFF, 1:#EDF2F7)` + `1px solid #CBD5E1` |
| Dock / Panel Surface | `#131C2E` (`border: #253349`) | `#F8FAFC` (`border: #CBD5E1`) |
| Input / Tree / Table Field | `#0D1424` (`color: #F1F5F9`) | `#FFFFFF` (`color: #1E293B`) |
| Primary Text / Muted Text | `#F1F5F9` / `#94A3B8` | `#0F172A` / `#64748B` |
| Hover Button Gloss | `qlineargradient(y1:0, y2:1, 0:#334866, 1:#223149)` + `#38BDF8` border | `qlineargradient(y1:0, y2:1, 0:#FFFFFF, 1:#DBEAFE)` + `#3B82F6` border |
| Checked / Active Tool Glow | Inset `#1E3A5F` + `2px solid #38BDF8` bottom accent bar | Inset `#DBEAFE` + `2px solid #2563EB` bottom accent bar |
| **Hero `Slice` CTA Gloss** | `qlineargradient(y1:0, y2:1, 0:#FB923C, 0.45:#F97316, 0.55:#EA580C, 1:#C2410C)` + `1px` bright `#FDBA74` top specular rim | Same vibrant glossy Sunset Orange gradient (`#FFFFFF` bold label) |

### 3.3 Multi-Color HiDPI SVG Icon Suite (`presentation/resources/ribbon_icons.qrc`)
Author ~30 crisp, custom 2-tone `24×24` viewBox SVG icons compiled directly into `MarcPresentation` via `AUTORCC` (rendering razor-sharp at 100%, 125%, 150%, and 200% Windows scaling):
- **Emerald / Teal (`#10B981` / `#06B6D4`):** `add_stl.svg`, `auto_arrange.svg`, `seat_plate.svg`, `center_xy.svg`, `layer_preview.svg`, `open_folder.svg`
- **Sapphire / Electric Blue (`#3B82F6` / `#60A5FA`):** `mode_select.svg`, `mode_move.svg`, `mode_rotate.svg`, `mode_layflat.svg`, `cam_iso.svg`, `cam_top.svg`, `cam_front.svg`, `cam_back.svg`, `cam_left.svg`, `cam_right.svg`, `cam_fit.svg`, `cam_focus.svg`, `undo.svg`, `redo.svg`, `duplicate.svg`
- **Amber / Gold (`#F59E0B` / `#FBBF24`):** `supports_generate.svg`, `supports_auto.svg`, `supports_toggle.svg`, `theme_sun_moon.svg`
- **Sunset Orange (`#F97316`):** `slice_hero.svg`, `laser_styles.svg`
- **Violet / Indigo (`#8B5CF6` / `#A78BFA`):** `settings_global.svg`, `part_params.svg`, `config_load.svg`, `panel_dock.svg`
- **Coral / Crimson (`#EF4444`):** `delete.svg`, `clear_plate.svg`, `cancel_stop.svg`

### 3.4 3D VTK Viewport Studio Polish (`BuildPlateViewport`)
Add `BuildPlateViewport::applyVisualTheme(bool darkTheme)` (and expose `gizmoModeChanged(GizmoMode)` signal so pressing `Q`/`T`/`R`/`F` highlights the active Ribbon tool button automatically!):
- **Studio Vertical Gradient Background:**
  - *Dark Theme:* `SetGradientBackground(true)`, bottom `#0B1120` `(0.043, 0.067, 0.125)` → top `#1E293B` `(0.118, 0.161, 0.231)`.
  - *Light Theme:* `SetGradientBackground(true)`, bottom `#DCE4EE` `(0.86, 0.89, 0.93)` → top `#F8FAFC` `(0.97, 0.98, 0.99)`.
- **Metallic Build Plate & Build-Volume Cage:**
  - *Dark Theme:* Brushed dark-titanium plate `(0.15, 0.19, 0.26)` with crisp slate-cyan etched grid `(0.28, 0.38, 0.50)` and subtle glowing outer build-cylinder rim `(0.22, 0.68, 0.92)`.
  - *Light Theme:* Brushed silver-aluminum plate `(0.82, 0.85, 0.89)` with slate grid `(0.52, 0.58, 0.65)` and clean sapphire rim.
- **Preserved Part & Support Contrast:**
  - Strictly preserve **Unselected Green** `(0.22, 0.66, 0.42)`, **Selected Blue** `(0.25, 0.68, 0.95)`, **Warning Red** `(0.90, 0.28, 0.24)`, and **Amber/Gold Supports** `(0.88, 0.58, 0.16)` with refined specular response (`Specular = 0.28`, `SpecularPower = 30.0`) so CAD solids look crisp and dimensional against both Dark and Light studio backdrops.

---

## 4. Workspace Layout Harmonization & Responsiveness

- **Dockable Commercial CAD Layout (`QMainWindow::addDockWidget`):**
  - **Central Widget:** `BuildPlateViewport` (maximizing 3D build-plate area to ~75% of screen!).
  - **Left Dock (`Qt::LeftDockWidgetArea`, default `270 px`, collapsible):** **Build Plate Objects** (`SceneObjectListWidget`) + compact **Build Environment** pill strip.
  - **Right Dock (`Qt::RightDockWidgetArea`, default `300 px`, collapsible):** **XYZ & Orientation Inspector** (`TransformInspectorWidget`).
  - **Bottom Dock (`Qt::BottomDockWidgetArea`, default `145 px`, collapsible / tabbable):** **Operation Log** (`textEdit`), freeing the entire right column for the Transform Inspector!
- **Sleek Unified Bottom Status Bar (`QStatusBar`):**
  - Left: Active Config badge (`marc_build_config.json | Ti6Al4V | 0.20mm`) + DLL ABI badge (`ABI v2.1`).
  - Center: Model count & validation badge (`Build Plate Valid (2 parts)`) + glossy inline **Progress Bar** (`progressBar`, auto-shown during slicing/supports).
  - Right: Live 3D Cursor `(X, Y, Z)` monospace readout + quick dock-toggle pills.
- **Ergonomics & Persistence:**
  - Reduce `MainWindow::setMinimumSize(1024, 680)` so `1366×768` laptops fit cleanly with zero clipping.
  - Persist `geometry`, `windowState` (dock positions/visibility), `ribbonCollapsed`, and `theme` via `QSettings("ShahidMustafa", "MarcSLM")` on close and restore on startup.

---

## 5. Phased Implementation Plan, Verified File Manifest & Verification Checklist

### 5.1 Ordered Implementation Phases
1. **Phase 1 — Ribbon Shell, Dockable Workspace & 1-to-1 Control Migration:**
   - Create `RibbonGroupWidget` & `IndustrialRibbonBar` in `presentation/widgets/`.
   - Refactor `MainWindow` to host `IndustrialRibbonBar` above `QMainWindow` dock areas (Models dock, Transform dock, Log dock, central `BuildPlateViewport`), wiring all 36 controls per Section 2.2.
   - Retire old `createRibbonBar()`, `viewportHeader`, dead sidebar animation code, and unused `mainwindow.ui`.
   - Build (`scripts\build.cmd debug`) and verify 100% behavioral parity across every button and shortcut.
2. **Phase 2 — Centralized `ThemeManager`, Multi-Color SVG Icon Suite & Glossy QSS:**
   - Create `ThemeManager` (`Midnight Precision Dark` + `Brushed Silver Light`) and the `ribbon_icons.qrc` vector SVG suite.
   - Remove hardcoded inline light-only `setStyleSheet(...)` overrides in `MainWindow`, `GlobalSettingsDialog`, `PartConfigDialog`, `ConfigParameterFormWidget`, `LaserScanStylesWidget`, and `TransformInspectorWidget` so every dialog and dock inherits the active theme seamlessly.
   - Wire `GlobalSettingsDialog::openOnTab(int tabIndex)` so the Ribbon's **Laser Scan Styles (22)** button opens directly to the 22-segment laser editor!
3. **Phase 3 — VTK Studio Polish, Persistence & Ergonomic Verification:**
   - Add `BuildPlateViewport::applyVisualTheme(bool dark)` (studio gradient, anodized plate, glowing volume ring) and `gizmoModeChanged(GizmoMode)` signal.
   - Wire `QSettings` persistence for theme, ribbon collapse state, and dock layout; verify `1920×1080` and `1366×768` at `100%` and `150%` DPI scaling.

### 5.2 File-by-File Modification Manifest

#### Proposed New Modules & Assets
| Layer | Proposed File(s) | Responsibility |
|---|---|---|
| `presentation` | `presentation/theme/ThemeManager.hpp` / `.cpp` | Centralized `AppTheme` (`MidnightDark`, `BrushedSilverLight`), QSS generator (glossy gradients, specular borders, Hero CTA, docks, dialogs, scrollbars, sliders), `QSettings` persistence, `themeChanged` signal. |
| `presentation` | `presentation/widgets/IndustrialRibbonBar.hpp` / `.cpp` | Native Qt Top Ribbon: Quick Access Toolbar, 7 CAD/AM tabs, `RibbonGroupWidget` cards with `QPainter` sheen, large/compact `QToolButton` builders, collapse/expand toggle, contextual enablement helpers. |
| `presentation` | `presentation/resources/ribbon_icons.qrc` + `presentation/resources/icons/*.svg` | ~30 crisp 2-tone multi-color HiDPI SVG vector icons compiled via `AUTORCC`. |

#### Existing Files to Modify (Strictly Verified Paths)
| File | Scoped Changes |
|---|---|
| [presentation/CMakeLists.txt](file:///D:/SLM-Slicer/presentation/CMakeLists.txt) | Add `Qt6::Svg`, enable `AUTORCC ON`, register `theme/ThemeManager.cpp/.hpp`, `widgets/IndustrialRibbonBar.cpp/.hpp`, and `resources/ribbon_icons.qrc` with `/W4`. |
| [CMakeLists.txt](file:///D:/SLM-Slicer/CMakeLists.txt) | Remove unused `marc_qtsrc/mainwindow.ui` from `MarcSLM` target (confirming no file includes `ui_mainwindow.h` after removing it from `mainwindow.cpp`). |
| [infrastructure/vtk/BuildPlateViewport.hpp](file:///D:/SLM-Slicer/infrastructure/vtk/BuildPlateViewport.hpp) & [.cpp](file:///D:/SLM-Slicer/infrastructure/vtk/BuildPlateViewport.cpp) | Add `applyVisualTheme(bool darkTheme)` (studio vertical gradient, metallic build plate, rim highlight, preserving green/blue/red part colors & amber supports) and `gizmoModeChanged(GizmoMode)` signal. |
| [marc_qtsrc/mainwindow.h](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.h) & [.cpp](file:///D:/SLM-Slicer/marc_qtsrc/mainwindow.cpp) | Replace old `ribbonBar` & rigid sidebars with `IndustrialRibbonBar` + 3 `QDockWidget`s + unified glossy `QStatusBar`; wire all 36 controls 1-to-1; remove unused `ui`, `btnMenu`, `btnHome`, `activateButton`, `animateSidebarToggle`; persist layout/theme in `QSettings`. |
| [presentation/widgets/GlobalSettingsDialog.hpp](file:///D:/SLM-Slicer/presentation/widgets/GlobalSettingsDialog.hpp) & [.cpp](file:///D:/SLM-Slicer/presentation/widgets/GlobalSettingsDialog.cpp) | Add `openOnTab(int tabIndex)` helper for the Ribbon's **Laser Scan Styles (22)** shortcut; replace hardcoded light-only inline stylesheets with theme-aware QSS classes. |
| [presentation/widgets/PartConfigDialog.cpp](file:///D:/SLM-Slicer/presentation/widgets/PartConfigDialog.cpp), [ConfigParameterFormWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/ConfigParameterFormWidget.cpp), [LaserScanStylesWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/LaserScanStylesWidget.cpp), [TransformInspectorWidget.cpp](file:///D:/SLM-Slicer/presentation/widgets/TransformInspectorWidget.cpp) | Replace hardcoded light-mode inline stylesheets with centralized `ThemeManager` QSS object-name rules so dialogs and inspectors look crisp in both Dark and Light themes. |
| [marc_qtsrc/Main.cpp](file:///D:/SLM-Slicer/marc_qtsrc/Main.cpp) | Apply saved `ThemeManager` stylesheet immediately after `QApplication` construction before showing `MainWindow` (zero white flash on startup). |

### 5.3 Verification & Acceptance Checklist
1. **1-to-1 Functional Non-Regression:** Verify every single migrated button across all 7 Ribbon tabs & Quick Access Bar (Import STL, Duplicate, Delete, Undo/Redo, Select/Move/Rotate/LayFlat, Placement Mode, Seat/Center/Reset, Auto-Arrange, Global Settings, Laser Scan Styles, Part Parameters, Generate/Auto-Update/Toggle/Style/Opacity/Clear Supports, Hero Slice & Cancel, Layer Preview, Open Output, Camera Presets, Dock Toggles, Theme Switch).
2. **Visual & HiDPI Audit:** Check both **Midnight Precision Dark** and **Brushed Silver Light** themes at `100%` and `150%` scaling on `1920×1080` and `1366×768` — crisp SVG icons, glossy gradients, active tool indicators, zero clipped text, smooth Ribbon collapse/expand.
3. **VTK Contrast & Alignment Check:** Verify unselected parts remain green, selected parts turn blue, out-of-bounds parts turn red, supports stay amber/gold and align identically, and switching Dark/Light updates the VTK studio gradient cleanly.
4. **Build & Lifecycle Hygiene:** `scripts\build.cmd core-tests` (`3/3` passing) + `scripts\build.cmd debug` (`0` warnings under `/W4`, `0 vtk*.dll` runtime dependencies), clean window close/reopen persistence via `QSettings`.

---

## 6. Open Engineering Questions to Confirm Before Implementation
1. **Startup Default Theme:** Should **Midnight Precision Dark** be the default startup theme (with a 1-click toggle to **Brushed Silver Light** in the Quick Access Bar and `View` tab), or **Brushed Silver Light** by default? *(Recommended: Midnight Precision Dark default, matching modern CAD/AM suites and making the colorful SVG icons and green/blue 3D models pop.)*
2. **Operation Log Dock Default Position:** Should the **Operation Log** console move to a collapsible **Bottom Dock** (giving the right-hand **XYZ & Orientation Inspector** full vertical height and maximizing the 3D viewport width), or stay stacked beneath the Transform Inspector on the right? *(Recommended: Bottom Dock, collapsible via the `View` tab or status bar pill.)*
3. **Legacy `marc_qtsrc/mainwindow.ui`:** Since `mainwindow.ui` is already completely unused (`ui` is always `nullptr`), should we remove it from `CMakeLists.txt` and delete the obsolete `.ui` file cleanly per `AGENTS.md` Rule 1? *(Recommended: yes, keep layout 100% programmatic.)*
4. **Legacy `Load Build Style JSON` Slot:** Now that `marc_build_config.json` is a unified self-contained schema embedding all 22 `buildStyles`, should we omit a separate legacy "Load Styles JSON" button from the Ribbon (keeping `File -> Load Config JSONC` as the single clean entry point)? *(Recommended: yes, keep the unified config workflow clean and uncluttered.)*
