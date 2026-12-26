#pragma once
// ============================================================================
// RibbonIcons.h - Programmatic crisp vector QIcons for the Industrial Ribbon
// ============================================================================

#include <QIcon>

enum class RibbonIconId {
    NewProject,
    OpenProject,
    SaveProject,
    SaveAs,
    AttachMarc,
    AttachJson,
    ExportFile,
    GenerateSvg,
    Preferences,
    ResetParams,
    ExitApp,

    OpcConnect,
    ScannerInit,
    SystemInit,
    MachineStartUp,
    ScannerPilotTest,
    PowderFill,

    ProcessStart,
    ProcessPause,
    ProcessResume,
    ProcessStop,
    EmergencyStop,

    SimToggle,
    SimLoadMarc,
    SimPlay,
    SimPause,
    SimStepLayer,
    SimStepBlock,
    SimStopReset,

    LogPanel,
    ProjectExplorer,
    MachineTelemetry,
    TelemetryHud,
    ThermalLegend,
    FullScreen,
    StatusBar,

    CameraIso,
    CameraTop,
    CameraFront,
    CameraSide,
    CameraFit,
    CameraReset,

    Strata3D,
    Wireframe3D,
    LaserDot,
    JumpPath,
    Supports,
    GhostPreview,

    HelpDocs,
    CheckUpdates,
    AboutInfo
};

namespace RibbonIcons {
QIcon icon(RibbonIconId id, int sizePx = 24);
} // namespace RibbonIcons
