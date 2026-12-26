#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QAction>
#include <QDockWidget>
#include <QList>
#include <QStringList>
#include <QTimer>
#include <QTreeWidget>
#include <memory>

#include "ProjectManager.h"
#include "opcserver/opcserverua.h"
#include "controllers/scanstreamingmanager.h"
#include "controllers/simplaybackcontroller.h"

// Forward declarations - Controllers
class OPCController;
class ScannerController;
class ProcessController;
class SLMWorkerManager;
class SimulationManager;
class StructuredLogBuffer;

// Forward declarations - UI & 3D Simulation Widgets
class QAbstractButton;
class QCloseEvent;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLCDNumber;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QSplitter;
class QTextEdit;
class QToolButton;
class RibbonBar;
class SimViewport3D;
class SimTelemetryHud;
class ThermalLegendWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

protected:
    void closeEvent(QCloseEvent* event) override;

signals:
    void startScanProcess(const QString& marcPath);

private slots:
    // Live Machine Button Handlers - delegate to controllers (100% preserved)
    void on_InitOPC_clicked();
    void on_InitScanner_clicked();
    void on_StartUP_clicked();
    void on_Prep_Powder_Fill_clicked();
    void on_Lay_Surface_clicked();
    void on_MakeBottomLayers_clicked();
    void on_Restart_process_clicked();
    void on_EmergencyStop_clicked();
    void on_RunScannerDiagnostics_clicked();

    // Dual Live SLM Process Modes (100% preserved)
    void onTestSLMProcess_clicked();   // Test mode: RTC5 0 W pilot squares, no OPC
    void onStartScanProcess_clicked(); // Production mode: slice-file driven with OPC

    // Live Controller Signal Handlers (100% preserved)
    void onOPCDataUpdated(const OPCServerManagerUA::OPCData& data);
    void onOPCConnectionLost();
    void onScannerLayerCompleted(int layerNumber);
    void onProcessStateChanged(int state);
    void onScanProcessStatusMessage(const QString& msg);
    void onScanProcessProgress(size_t processed, size_t total);
    void onLayerInfoUpdated(uint32_t layerNumber, uint32_t totalLayers, float layerHeightMm, float layerThicknessMm);
    void onScanProcessFinished();
    void onScanProcessError(const QString& err);

    // File / Edit / View / Run / Project / Help Actions (bound to Top Ribbon)
    void onFileNew();
    void onFileOpen();
    void onFileSave();
    void onFileSaveAs();
    void onFileExport();
    void onFileExit();

    void onEditPreferences();
    void onEditClearLog();
    void onEditResetParameters();

    void onViewFullScreen();
    void onViewStatusBar();
    void onViewExpandLog();
    void onToggleProgressLog(bool visible);
    void onViewGenerateSVGs();

    // .marc v2 3D Laser-Melting Simulation Slots (Hardware-Bypassed)
    void onSimulationToggleToggled(bool checked);
    void onSimLoadClicked();
    void onSimRunClicked();
    void onSimPauseClicked();
    void onSimStepClicked();
    void onSimStepBlockClicked();
    void onSimStopClicked();
    void onSimSvgClicked();
    void onSimSpeedPresetChanged(int index);
    void onSimCustomMultiplierChanged(double value);
    void onSimVerbosityChanged(int index);
    void onSimGrowthModeToggled(bool shadedStrata);
    void onScrubSliderMoved(int value);
    void onScrubSliderReleased();
    void onDebouncedScrubSeek();

    void onSimStateChanged(int state);
    void onSimLoadProgress(int percent);
    void onSimJobLoaded(const sim::SimJobInfo& info);
    void onSimActiveLayerChanged(std::shared_ptr<const sim::CompiledLayerPlayback> layer);
    void onSimLayerProgress(int current, int total, float zMm);
    void onSimFinished(bool success, const QString& summary);
    void onStructuredLinesReady(const QStringList& lines);

    void onRunInitialize();
    void onRunStart();
    void onRunPause();
    void onRunResume();
    void onRunStop();
    void onRunEmergencyStop();

    void onHelpDocumentation();
    void onHelpAbout();
    void onHelpCheckUpdates();

    // Project actions
    void onProjectOpen();
    void onProjectAttachMarc();
    void onProjectAttachJson();

private:
    void setupActions();
    void setupUI();
    void buildRibbonTabs();
    void connectControllerSignals();
    void updateProjectExplorer();
    void shutdownAllResources();
    void appendLog(const QString& message);
    void updateSimulationControls();
    void repositionViewportOverlays();
    void saveWorkspaceLayoutSettings();
    void restoreWorkspaceLayoutSettings();
    void updateDisplaysFromOPCData(const OPCServerManagerUA::OPCData& data);

    // Top Ribbon & Workspace Layout Containers
    RibbonBar* m_ribbonBar = nullptr;
    int m_tabFileIdx = 0;
    int m_tabMachineIdx = 1;
    int m_tabProcessIdx = 2;
    int m_tabSimulationIdx = 3;
    int m_tabViewIdx = 4;
    int m_tabHelpIdx = 5;

    QSplitter* m_centralVerticalSplitter = nullptr;
    QWidget* m_progressLogPanel = nullptr;
    QList<int> m_savedSplitterSizes;

    // 3D Simulation Viewport, Overlays & Timeline Scrub Bar
    SimViewport3D* m_simViewport = nullptr;
    SimTelemetryHud* m_telemetryHud = nullptr;
    ThermalLegendWidget* m_thermalLegend = nullptr;
    QSlider* m_layerScrubSlider = nullptr;
    QLabel* m_scrubLayerReadout = nullptr;
    QToolButton* m_timelinePlayPauseBtn = nullptr;
    QTimer m_scrubDebounceTimer;
    int m_pendingScrubLayer = -1;

    // Live Machine Buttons (bound inside Ribbon groups)
    QAbstractButton* InitOPC = nullptr;
    QAbstractButton* InitScanner = nullptr;
    QAbstractButton* StartUP = nullptr;
    QAbstractButton* Test_Slm_process = nullptr;
    QAbstractButton* Prep_Powder_Fill = nullptr;
    QPushButton* EmergencyStop = nullptr;

    // Progress & System Log Widget (kept alive for entire MainWindow lifetime)
    QTextEdit* textEdit = nullptr;

    // Active Build Layer Telemetry & SVG Scale
    QLabel* currentLayerLabel = nullptr;
    QLCDNumber* layerHeightDisplay = nullptr;
    QLCDNumber* layerThicknessDisplay = nullptr;
    QLabel* layerThicknessMmLabel = nullptr;
    QProgressBar* buildProgressBar = nullptr;
    QDoubleSpinBox* svgScaleSpinBox = nullptr;

    // Live OPC / PLC Cylinder & Handshake Displays (inside Machine Telemetry Dock)
    QLCDNumber* sourceCylPos = nullptr;
    QLCDNumber* sinkCylPos = nullptr;
    QLCDNumber* g_sourceCylPos = nullptr;
    QLCDNumber* g_sinkCylPos = nullptr;
    QLCDNumber* stacksLeft = nullptr;
    QLCDNumber* Ready2Powder = nullptr;
    QLCDNumber* StartUpDone = nullptr;
    QLCDNumber* PowderSurfaceDone_2 = nullptr;

    // Powder Fill Spinboxes (inside Machine -> Powder Fill Ribbon Group)
    QDoubleSpinBox* deltaSource = nullptr;
    QDoubleSpinBox* deltaSink = nullptr;
    QDoubleSpinBox* noOfStacks = nullptr;

    // Window-wide QActions (bound to Ribbon buttons & keyboard shortcuts)
    QAction* actionNew = nullptr;
    QAction* actionOpen = nullptr;
    QAction* actionSave = nullptr;
    QAction* actionSaveAs = nullptr;
    QAction* actionExport = nullptr;
    QAction* actionExit = nullptr;

    QAction* actionPreferences = nullptr;
    QAction* actionClearLog = nullptr;
    QAction* actionResetParameters = nullptr;

    QAction* actionFullScreen = nullptr;
    QAction* actionStatusBar = nullptr;
    QAction* actionExpandLog = nullptr;
    QAction* actionToggleProgressLog = nullptr;
    QAction* actionProjectExplorer = nullptr;
    QAction* actionMachineTelemetryDock = nullptr;
    QAction* actionTelemetryHud = nullptr;
    QAction* actionThermalLegend = nullptr;
    QAction* actionCollapseRibbon = nullptr;
    QAction* actionGenerateSVGs = nullptr;

    QAction* actionInitialize = nullptr;
    QAction* actionStart = nullptr;
    QAction* actionPause = nullptr;
    QAction* actionResume = nullptr;
    QAction* actionStop = nullptr;
    QAction* actionEmergencyStop = nullptr;

    QAction* actionDocumentation = nullptr;
    QAction* actionAbout = nullptr;
    QAction* actionCheckUpdates = nullptr;

    // Live SLM Controllers (100% untouched behavior)
    OPCController* mOPCController = nullptr;
    ScannerController* mScannerController = nullptr;
    ProcessController* mProcessController = nullptr;
    ProjectManager* mProjectManager = nullptr;
    ScanStreamingManager* mScanManager = nullptr;
    SLMWorkerManager* mSLMWorkerManager = nullptr;

    // Hardware-Bypassed Simulation Engine & Batch SVG Generator
    SimPlaybackController* m_simPlayback = nullptr;
    SimulationManager* mSimulationManager = nullptr;
    StructuredLogBuffer* mStructuredLogBuffer = nullptr;

    QCheckBox* simulationModeToggle = nullptr;
    QToolButton* simLoadBtn = nullptr;
    QToolButton* simQuickLoadBtn = nullptr;
    QToolButton* simRunBtn = nullptr;
    QToolButton* simPauseBtn = nullptr;
    QToolButton* simStepBtn = nullptr;
    QToolButton* simStepBlockBtn = nullptr;
    QToolButton* simStopBtn = nullptr;
    QToolButton* simSvgBtn = nullptr;
    QComboBox* simSpeedPresetCombo = nullptr;
    QDoubleSpinBox* simCustomSpeedSpin = nullptr;
    QComboBox* simVerbosityCombo = nullptr;
    QToolButton* simShowLaserDotBtn = nullptr;
    QToolButton* simShowJumpsBtn = nullptr;
    QToolButton* simShowSupportsBtn = nullptr;
    QToolButton* simShowGrowing3DBtn = nullptr;
    QToolButton* simShowGhostBtn = nullptr;
    QToolButton* viewShadedStrataBtn = nullptr;
    QProgressBar* loadVerifyProgress = nullptr;

    // Dock widgets
    QDockWidget* projectDock = nullptr;
    QTreeWidget* projectTree = nullptr;
    QDockWidget* m_machineTelemetryDock = nullptr;

    // UI State variables
    bool isFullScreen = false;
    bool isStatusBarVisible = true;
    bool isLogExpanded = false;
    bool mExitConfirmed = false;
    bool mIsShuttingDown = false;
};

#endif // MAINWINDOW_H
