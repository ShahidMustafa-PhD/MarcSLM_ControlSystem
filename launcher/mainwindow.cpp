#include "mainwindow.h"
#include "RibbonBar.h"
#include "RibbonIcons.h"
#include "SimTelemetryHud.h"
#include "SimViewport3D.h"
#include "ThermalLegendWidget.h"
#include "ProjectManager.h"

#include "controllers/opccontroller.h"
#include "controllers/scannercontroller.h"
#include "controllers/processcontroller.h"
#include "controllers/slm_worker_manager.h"
#include "controllers/simulationmanager.h"
#include "controllers/simplaybackcontroller.h"
#include "controllers/structuredlogbuffer.h"
#include "controllers/logformatter.h"

#include <windows.h>
#include <QAbstractButton>
#include <QBrush>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColor>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLCDNumber>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTextEdit>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "io/readSlices.h"
#include "io/writeSVG.h"

// ============================================================================
// MainWindow Implementation
// ============================================================================
MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    m_scrubDebounceTimer.setSingleShot(true);
    m_scrubDebounceTimer.setInterval(85);
    connect(&m_scrubDebounceTimer, &QTimer::timeout, this, &MainWindow::onDebouncedScrubSeek);

    // 1. Setup window-wide QActions (shortcuts active without classic QMenuBar)
    setupActions();

    // 2. Setup Top Ribbon, 3D Simulation Viewport, Enlarged Progress Log & Docks
    //    CRITICAL: textEdit is created here BEFORE live hardware controllers
    setupUI();

    // 3. Create live SLM controllers AFTER UI (they receive textEdit for logging)
    mOPCController = new OPCController(textEdit, this);
    mScannerController = new ScannerController(textEdit, this);
    mScanManager = new ScanStreamingManager(this);
    mProcessController = new ProcessController(
        mOPCController, mScannerController, textEdit, mScanManager, this);
    mProjectManager = new ProjectManager(this);
    mSLMWorkerManager = new SLMWorkerManager(this);

    // Connect OPC manager to streaming manager for layer creation
    mScanManager->setOPCManager(mOPCController->getOPCServerManager());

    // 4. Create Hardware-Bypassed Simulation Engine & Batched Log Buffer
    mStructuredLogBuffer = new StructuredLogBuffer(this);
    mSimulationManager = new SimulationManager(this); // Used for background v2 SVG batch export
    m_simPlayback = new SimPlaybackController(this);  // Physically-timed 3D melting engine

    connect(mStructuredLogBuffer, &StructuredLogBuffer::linesReady,
            this, &MainWindow::onStructuredLinesReady);

    connect(mSimulationManager, &SimulationManager::logLine,
            mStructuredLogBuffer, &StructuredLogBuffer::enqueue, Qt::QueuedConnection);
    connect(mSimulationManager, &SimulationManager::loadProgress,
            this, &MainWindow::onSimLoadProgress, Qt::QueuedConnection);
    connect(mSimulationManager, &SimulationManager::finished,
            this, &MainWindow::onSimFinished, Qt::QueuedConnection);

    connect(m_simPlayback, &SimPlaybackController::stateChanged,
            this, &MainWindow::onSimStateChanged);
    connect(m_simPlayback, &SimPlaybackController::loadProgress,
            this, &MainWindow::onSimLoadProgress);
    connect(m_simPlayback, &SimPlaybackController::logLine,
            mStructuredLogBuffer, &StructuredLogBuffer::enqueue);
    connect(m_simPlayback, &SimPlaybackController::jobLoaded,
            this, &MainWindow::onSimJobLoaded);
    connect(m_simPlayback, &SimPlaybackController::tier1Cleared,
            m_simViewport, &SimViewport3D::clearTier1Geometry);
    connect(m_simPlayback, &SimPlaybackController::tier1StrataAppended,
            m_simViewport, &SimViewport3D::appendTier1StrataBatch);
    connect(m_simPlayback, &SimPlaybackController::activeLayerChanged,
            this, &MainWindow::onSimActiveLayerChanged);
    connect(m_simPlayback, &SimPlaybackController::frameUpdated,
            m_simViewport, &SimViewport3D::updateFrameState);
    connect(m_simPlayback, &SimPlaybackController::telemetryUpdated,
            m_telemetryHud, &SimTelemetryHud::updateTelemetry);
    connect(m_simPlayback, &SimPlaybackController::layerProgress,
            this, &MainWindow::onSimLayerProgress);
    connect(m_simPlayback, &SimPlaybackController::finished,
            this, &MainWindow::onSimFinished);

    // Connect scanner controller logging to textEdit (thread-safe)
    connect(mScannerController, &ScannerController::logMessage, this, [this](const QString& msg) {
        appendLog(msg);
    });

    // Connect ProjectManager signals to update explorer
    connect(mProjectManager, &ProjectManager::projectOpened, this, [this](const QString&) {
        updateProjectExplorer();
    });
    connect(mProjectManager, &ProjectManager::projectSaved, this, [this](const QString&) {
        updateProjectExplorer();
    });
    connect(mProjectManager, &ProjectManager::projectModified, this, [this]() {
        updateProjectExplorer();
    });

    // 5. Connect live controller signals to UI
    connectControllerSignals();

    // 6. Restore persisted dock/splitter/log visibility state & position overlays
    restoreWorkspaceLayoutSettings();
    QTimer::singleShot(0, this, [this]() { repositionViewportOverlays(); });

    // Welcome log
    appendLog("Initializing MarcSLM Controller v4.1.0!");
    appendLog("-> Live Control: Use 'Machine' & 'Process' Ribbon tabs to operate hardware.");
    appendLog("-> 3D Simulation: Use 'Simulation' Ribbon tab to load & preview .marc v2 builds (Ctrl+L toggles Progress Log).");
    updateSimulationControls();
}

MainWindow::~MainWindow() {
    shutdownAllResources();
}

void MainWindow::connectControllerSignals() {
    // Connect OPC controller signals
    connect(mOPCController, &OPCController::dataUpdated,
            this, &MainWindow::onOPCDataUpdated);
    connect(mOPCController, &OPCController::connectionLost,
            this, &MainWindow::onOPCConnectionLost);

    // Connect Scanner controller signals
    connect(mScannerController, &ScannerController::layerCompleted,
            this, &MainWindow::onScannerLayerCompleted);
    connect(mScannerController, &ScannerController::scannerError,
            this, [this](UINT errorCode, const QString& message) {
                appendLog(QString("ERROR: Scanner error %1 - %2").arg(errorCode).arg(message));
            });
    connect(mScannerController, &ScannerController::pilotTestProgress,
            this, [this](int currentSquare, int totalSquares) {
                if (currentLayerLabel) {
                    currentLayerLabel->setText(
                        QString("Scanner Test: Square %1 / %2 (Pilot Mode)")
                            .arg(currentSquare).arg(totalSquares));
                }
                if (buildProgressBar && totalSquares > 0) {
                    buildProgressBar->setValue((currentSquare * 100) / totalSquares);
                }
                if (statusBar()) {
                    statusBar()->showMessage(
                        QString("Scanner Test (Pilot Mode): Square %1/%2 complete")
                            .arg(currentSquare).arg(totalSquares), 3000);
                }
            }, Qt::QueuedConnection);
    connect(mScannerController, &ScannerController::pilotTestFinished,
            this, [this](bool success, const QString& summary) {
                if (statusBar()) {
                    statusBar()->showMessage(
                        success ? "Scanner Test complete - RTC5 resources released"
                                : ("Scanner Test ended: " + summary),
                        6000);
                }
            }, Qt::QueuedConnection);

    // Connect Process controller signals
    connect(mProcessController, &ProcessController::stateChanged,
            this, &MainWindow::onProcessStateChanged);
    connect(mProcessController, &ProcessController::opcDataUpdated,
            this, &MainWindow::onOPCDataUpdated);
    connect(mProcessController, &ProcessController::processPausedAtLayer,
            this, [this](int nextLayer, int completedLayers, int totalLayers) {
                if (actionResume) {
                    actionResume->setText(QString("Resume (L%1)").arg(nextLayer));
                    actionResume->setToolTip(QString("Resume Process cleanly starting at Layer %1 (F9)").arg(nextLayer));
                    actionResume->setEnabled(true);
                }
                const QString msg = QString("Paused after layer %1/%2 - ready to restart at layer %3 (Process -> Resume)")
                    .arg(completedLayers).arg(totalLayers).arg(nextLayer);
                if (textEdit) appendLog("✓ " + msg);
                if (statusBar()) statusBar()->showMessage(msg, 0);
            });
    connect(mProcessController, &ProcessController::layerPreparedByPLC,
            this, [this]() {
                appendLog("✓ Layer prepared by PLC - scanning initiated");
            });

    // Connect ScanStreamingManager signals
    connect(mScanManager, &ScanStreamingManager::statusMessage,
            this, &MainWindow::onScanProcessStatusMessage);
    connect(mScanManager, &ScanStreamingManager::progress,
            this, &MainWindow::onScanProcessProgress);
    connect(mScanManager, &ScanStreamingManager::layerInfoUpdated,
            this, &MainWindow::onLayerInfoUpdated, Qt::QueuedConnection);
    connect(mScanManager, &ScanStreamingManager::finished,
            this, &MainWindow::onScanProcessFinished);
    connect(mScanManager, &ScanStreamingManager::error,
            this, &MainWindow::onScanProcessError);
}

void MainWindow::appendLog(const QString& message) {
    LogFormatter::append(textEdit, message);
}

// ============================================================================
// Window-Wide QActions (Replaces Classic QMenuBar cleanly per Point 4)
// ============================================================================
void MainWindow::setupActions() {
    auto regAction = [this](QAction* act) {
        if (act) {
            act->setShortcutContext(Qt::WindowShortcut);
            addAction(act);
        }
    };

    // FILE / PROJECT ACTIONS
    actionNew = new QAction("New\nProject", this);
    actionNew->setShortcut(QKeySequence::New);
    actionNew->setToolTip("Create a new MarcSLM project (Ctrl+N)");
    connect(actionNew, &QAction::triggered, this, &MainWindow::onFileNew);
    regAction(actionNew);

    actionOpen = new QAction("Open\nProject", this);
    actionOpen->setShortcut(QKeySequence::Open);
    actionOpen->setToolTip("Open an existing .build project (Ctrl+O)");
    connect(actionOpen, &QAction::triggered, this, &MainWindow::onFileOpen);
    regAction(actionOpen);

    actionSave = new QAction("Save", this);
    actionSave->setShortcut(QKeySequence::Save);
    actionSave->setToolTip("Save current project (Ctrl+S)");
    connect(actionSave, &QAction::triggered, this, [this]() {
        if (mProjectManager && mProjectManager->hasProject()) {
            mProjectManager->saveProjectInteractive();
        }
        onFileSave();
    });
    regAction(actionSave);

    actionSaveAs = new QAction("Save As", this);
    actionSaveAs->setShortcut(QKeySequence::SaveAs);
    actionSaveAs->setToolTip("Save project under a new name");
    connect(actionSaveAs, &QAction::triggered, this, &MainWindow::onFileSaveAs);
    regAction(actionSaveAs);

    actionExport = new QAction("Export Log", this);
    actionExport->setShortcut(QKeySequence("Ctrl+E"));
    actionExport->setToolTip("Export progress & system log to text file (Ctrl+E)");
    connect(actionExport, &QAction::triggered, this, &MainWindow::onFileExport);
    regAction(actionExport);

    actionGenerateSVGs = new QAction("Export v1 SVGs", this);
    actionGenerateSVGs->setToolTip("Generate 2D SVG layer images from attached project .marc file");
    connect(actionGenerateSVGs, &QAction::triggered, this, &MainWindow::onViewGenerateSVGs);
    regAction(actionGenerateSVGs);

    actionPreferences = new QAction("Preferences", this);
    actionPreferences->setShortcut(QKeySequence::Preferences);
    actionPreferences->setToolTip("Configure application preferences");
    connect(actionPreferences, &QAction::triggered, this, &MainWindow::onEditPreferences);
    regAction(actionPreferences);

    actionResetParameters = new QAction("Reset Params", this);
    actionResetParameters->setShortcut(QKeySequence("Ctrl+R"));
    actionResetParameters->setToolTip("Reset GUI powder-fill and SVG parameters to defaults (Ctrl+R)");
    connect(actionResetParameters, &QAction::triggered, this, &MainWindow::onEditResetParameters);
    regAction(actionResetParameters);

    actionExit = new QAction("Exit", this);
    actionExit->setShortcut(QKeySequence::Quit);
    actionExit->setToolTip("Safely release all threads/hardware and exit (Ctrl+Q)");
    connect(actionExit, &QAction::triggered, this, &MainWindow::onFileExit);
    regAction(actionExit);

    // LOG & VIEW ACTIONS (Point 3: Ctrl+L toggles Show/Hide Progress Log)
    actionToggleProgressLog = new QAction("Progress Log", this);
    actionToggleProgressLog->setCheckable(true);
    actionToggleProgressLog->setChecked(true);
    actionToggleProgressLog->setShortcut(QKeySequence("Ctrl+L"));
    actionToggleProgressLog->setToolTip("Show or hide the Progress & System Log panel (Ctrl+L)");
    connect(actionToggleProgressLog, &QAction::toggled, this, &MainWindow::onToggleProgressLog);
    regAction(actionToggleProgressLog);

    actionExpandLog = new QAction("Maximize Log", this);
    actionExpandLog->setShortcut(QKeySequence("Ctrl+Shift+L"));
    actionExpandLog->setToolTip("Toggle Progress Log between standard (30%) and expanded (60%) height (Ctrl+Shift+L)");
    connect(actionExpandLog, &QAction::triggered, this, &MainWindow::onViewExpandLog);
    regAction(actionExpandLog);

    actionClearLog = new QAction("Clear Log", this);
    actionClearLog->setShortcut(QKeySequence("Ctrl+Shift+Delete"));
    actionClearLog->setToolTip("Clear all entries in the Progress & System Log (Ctrl+Shift+Delete)");
    connect(actionClearLog, &QAction::triggered, this, &MainWindow::onEditClearLog);
    regAction(actionClearLog);

    actionTelemetryHud = new QAction("Telemetry HUD", this);
    actionTelemetryHud->setCheckable(true);
    actionTelemetryHud->setChecked(true);
    actionTelemetryHud->setToolTip("Show or hide the live Laser Power / Speed Telemetry HUD overlay");
    connect(actionTelemetryHud, &QAction::toggled, this, [this](bool vis) {
        if (m_telemetryHud) m_telemetryHud->setVisible(vis);
    });
    regAction(actionTelemetryHud);

    actionThermalLegend = new QAction("Thermal Legend", this);
    actionThermalLegend->setCheckable(true);
    actionThermalLegend->setChecked(true);
    actionThermalLegend->setToolTip("Show or hide the interactive 22-segment DMLS Thermal Legend");
    connect(actionThermalLegend, &QAction::toggled, this, [this](bool vis) {
        if (m_thermalLegend) m_thermalLegend->setVisible(vis);
    });
    regAction(actionThermalLegend);

    actionFullScreen = new QAction("Full Screen", this);
    actionFullScreen->setShortcut(QKeySequence::FullScreen);
    actionFullScreen->setCheckable(true);
    actionFullScreen->setToolTip("Toggle full-screen operator workspace (F11)");
    connect(actionFullScreen, &QAction::triggered, this, &MainWindow::onViewFullScreen);
    regAction(actionFullScreen);

    actionStatusBar = new QAction("Status Bar", this);
    actionStatusBar->setCheckable(true);
    actionStatusBar->setChecked(true);
    actionStatusBar->setToolTip("Show or hide the bottom window status bar");
    connect(actionStatusBar, &QAction::triggered, this, &MainWindow::onViewStatusBar);
    regAction(actionStatusBar);

    actionCollapseRibbon = new QAction("Toggle Ribbon", this);
    actionCollapseRibbon->setShortcut(QKeySequence("Ctrl+F1"));
    connect(actionCollapseRibbon, &QAction::triggered, this, [this]() {
        if (m_ribbonBar) m_ribbonBar->setCollapsed(!m_ribbonBar->isCollapsed());
    });
    regAction(actionCollapseRibbon);

    // LIVE PROCESS EXECUTION ACTIONS (100% preserved bindings & F-keys)
    actionInitialize = new QAction("Init System", this);
    actionInitialize->setShortcut(QKeySequence("F5"));
    actionInitialize->setToolTip("Initialize both OPC UA and RTC5 Scanner (F5)");
    connect(actionInitialize, &QAction::triggered, this, &MainWindow::onRunInitialize);
    regAction(actionInitialize);

    actionStart = new QAction("Start\nProcess", this);
    actionStart->setShortcut(QKeySequence("F6"));
    actionStart->setToolTip("Start production SLM slice-streaming build process (F6)");
    connect(actionStart, &QAction::triggered, this, &MainWindow::onRunStart);
    regAction(actionStart);

    actionPause = new QAction("Pause", this);
    actionPause->setShortcut(QKeySequence("F7"));
    actionPause->setToolTip("Finish active layer and hold process safely (F7)");
    actionPause->setEnabled(false);
    connect(actionPause, &QAction::triggered, this, &MainWindow::onRunPause);
    regAction(actionPause);

    actionResume = new QAction("Resume", this);
    actionResume->setShortcut(QKeySequence("F9"));
    actionResume->setToolTip("Resume paused build process from the next layer (F9)");
    actionResume->setEnabled(false);
    connect(actionResume, &QAction::triggered, this, &MainWindow::onRunResume);
    regAction(actionResume);

    actionStop = new QAction("Stop\nProcess", this);
    actionStop->setShortcut(QKeySequence("F8"));
    actionStop->setToolTip("Stop current build process and release threads/hardware (F8)");
    connect(actionStop, &QAction::triggered, this, &MainWindow::onRunStop);
    regAction(actionStop);

    actionEmergencyStop = new QAction("EMERGENCY STOP", this);
    actionEmergencyStop->setShortcut(QKeySequence("Ctrl+Shift+E"));
    actionEmergencyStop->setToolTip("Emergency stop all laser and motion operations (Ctrl+Shift+E)");
    connect(actionEmergencyStop, &QAction::triggered, this, &MainWindow::onRunEmergencyStop);
    regAction(actionEmergencyStop);

    // HELP ACTIONS
    actionDocumentation = new QAction("User\nGuide", this);
    actionDocumentation->setShortcut(QKeySequence::HelpContents);
    actionDocumentation->setToolTip("Open MarcSLM documentation overview (F1)");
    connect(actionDocumentation, &QAction::triggered, this, &MainWindow::onHelpDocumentation);
    regAction(actionDocumentation);

    actionCheckUpdates = new QAction("Check\nUpdates", this);
    actionCheckUpdates->setToolTip("Check for MarcSLM software updates");
    connect(actionCheckUpdates, &QAction::triggered, this, &MainWindow::onHelpCheckUpdates);
    regAction(actionCheckUpdates);

    actionAbout = new QAction("About\nMarcSLM", this);
    actionAbout->setToolTip("About MarcSLM Control System");
    connect(actionAbout, &QAction::triggered, this, &MainWindow::onHelpAbout);
    regAction(actionAbout);
}

// ============================================================================
// UI Setup: Top Ribbon + 3D Viewport + Enlarged Toggleable Progress Log + Docks
// ============================================================================
void MainWindow::setupUI() {
    setWindowTitle("MarcSLM Machine Control System v4.1.0");
    resize(1460, 900);
    setMinimumSize(1024, 680);

    setStyleSheet(
        "QMainWindow { background-color: #E2E6EC; color: #1E293B; }"
        "QWidget { color: #1E293B; font-family: 'Segoe UI', Arial, sans-serif; font-size: 9pt; }"
        "QDialog, QMessageBox { background-color: #F8FAFC; color: #111827; }"
        "QDialog QLabel, QMessageBox QLabel { color: #111827; background: transparent; }"
        "QDialog QPushButton, QMessageBox QPushButton { "
        "   background-color: #E2E8F0; color: #111827; border: 1px solid #94A3B8; "
        "   border-radius: 5px; padding: 6px 18px; min-width: 80px; font-weight: 600; "
        "}"
        "QDialog QPushButton:hover, QMessageBox QPushButton:hover { background-color: #CBD5E1; border-color: #64748B; }"
        "QDialog QPushButton:default, QMessageBox QPushButton:default { "
        "   background-color: #1D4ED8; color: #FFFFFF; border: 1px solid #1E40AF; "
        "}"
        "QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox { "
        "   background-color: #FFFFFF; color: #111827; border: 1px solid #94A3B8; "
        "   border-radius: 4px; padding: 2px 6px; font-weight: 600; "
        "}"
        "QStatusBar { background-color: #D8DEE6; color: #334155; border-top: 1px solid #B8C2CE; font-weight: 600; }"
        "QDockWidget { color: #1E293B; font-weight: bold; }"
        "QDockWidget::title { background-color: #D8DEE6; color: #1E293B; padding: 5px 10px; border: 1px solid #B8C2CE; }"
        "QTreeWidget { background-color: #FFFFFF; color: #111827; border: 1px solid #B8C2CE; alternate-background-color: #F1F5F9; }"
        "QTreeWidget::item:selected { background-color: #DBEAFE; color: #1E3A8A; }"
        "QGroupBox { "
        "   background-color: #F1F4F8; border: 1px solid #C0C9D4; border-radius: 6px; "
        "   margin-top: 10px; padding: 10px 8px 8px 8px; font-weight: bold; color: #1E40AF; "
        "}"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 10px; padding: 0 5px; background-color: #E2E6EC; }"
        "QLabel { color: #1F2937; background: transparent; }"
        "QLCDNumber { background-color: #1E293B; border: 1px solid #475569; border-radius: 4px; }"
        "QProgressBar { "
        "   background-color: #E2E8F0; border: 1px solid #94A3B8; border-radius: 4px; "
        "   text-align: center; color: #0F172A; font-weight: bold; min-height: 18px; "
        "}"
        "QProgressBar::chunk { background-color: #22C55E; border-radius: 3px; }"
        "QSplitter::handle:vertical { background-color: #B8C2CE; height: 5px; margin: 1px 0px; }"
        "QSplitter::handle:vertical:hover { background-color: #2563EB; }"
    );

    // ---------- Left Dock: Project Explorer ----------
    projectDock = new QDockWidget("Project Explorer", this);
    projectDock->setObjectName("ProjectExplorerDock");
    projectDock->setFeatures(QDockWidget::DockWidgetClosable |
                             QDockWidget::DockWidgetMovable |
                             QDockWidget::DockWidgetFloatable);
    projectTree = new QTreeWidget(projectDock);
    projectTree->setAlternatingRowColors(true);
    projectTree->setHeaderLabels({"Item", "Value"});
    projectDock->setWidget(projectTree);
    projectDock->setMinimumWidth(210);
    addDockWidget(Qt::LeftDockWidgetArea, projectDock);

    actionProjectExplorer = projectDock->toggleViewAction();
    actionProjectExplorer->setText("Project\nExplorer");
    actionProjectExplorer->setShortcut(QKeySequence("Ctrl+Shift+P"));
    actionProjectExplorer->setToolTip("Show or hide Project Explorer dock (Ctrl+Shift+P)");
    addAction(actionProjectExplorer);

    // ---------- Right Dock: Live Machine & Build Telemetry (OPC & Active Layer LCDs) ----------
    m_machineTelemetryDock = new QDockWidget("Machine & Build Telemetry", this);
    m_machineTelemetryDock->setObjectName("MachineTelemetryDock");
    m_machineTelemetryDock->setFeatures(QDockWidget::DockWidgetClosable |
                                        QDockWidget::DockWidgetMovable |
                                        QDockWidget::DockWidgetFloatable);
    auto* telemScroll = new QScrollArea(m_machineTelemetryDock);
    telemScroll->setWidgetResizable(true);
    telemScroll->setFrameShape(QFrame::NoFrame);
    telemScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* telemHost = new QWidget(telemScroll);
    telemHost->setStyleSheet("background-color: #E2E6EC;");
    auto* telemCol = new QVBoxLayout(telemHost);
    telemCol->setContentsMargins(6, 6, 6, 6);
    telemCol->setSpacing(8);

    // Active Build Layer Telemetry Group
    auto* layerTelemetryGroup = new QGroupBox("Active Build Layer", telemHost);
    auto* layerTelemetryLayout = new QVBoxLayout(layerTelemetryGroup);
    layerTelemetryLayout->setSpacing(6);

    auto* layerHeaderRow = new QHBoxLayout();
    currentLayerLabel = new QLabel("Active Layer: -- / --", layerTelemetryGroup);
    currentLayerLabel->setStyleSheet("QLabel { color: #0F172A; font-weight: bold; font-size: 9.5pt; }");
    layerHeaderRow->addWidget(currentLayerLabel);
    layerHeaderRow->addStretch();
    layerThicknessMmLabel = new QLabel("(0.000 mm)", layerTelemetryGroup);
    layerThicknessMmLabel->setStyleSheet("QLabel { color: #15803D; font-weight: 700; font-size: 9pt; }");
    layerHeaderRow->addWidget(layerThicknessMmLabel);
    layerTelemetryLayout->addLayout(layerHeaderRow);

    buildProgressBar = new QProgressBar(layerTelemetryGroup);
    buildProgressBar->setRange(0, 100);
    buildProgressBar->setValue(0);
    buildProgressBar->setFormat("Build Progress: %p%");
    layerTelemetryLayout->addWidget(buildProgressBar);

    auto* layerMetricsGrid = new QGridLayout();
    layerMetricsGrid->setSpacing(6);
    layerMetricsGrid->addWidget(new QLabel("Z Height (mm):"), 0, 0);
    layerHeightDisplay = new QLCDNumber(layerTelemetryGroup);
    layerHeightDisplay->setDigitCount(7);
    layerHeightDisplay->setSmallDecimalPoint(true);
    layerHeightDisplay->setSegmentStyle(QLCDNumber::Flat);
    layerHeightDisplay->setMinimumHeight(34);
    layerHeightDisplay->setStyleSheet("QLCDNumber { background-color: #1E293B; color: #38BDF8; border: 1px solid #3B82F6; }");
    layerHeightDisplay->display("0.000");
    layerMetricsGrid->addWidget(layerHeightDisplay, 0, 1);

    layerMetricsGrid->addWidget(new QLabel("Thickness (um):"), 1, 0);
    layerThicknessDisplay = new QLCDNumber(layerTelemetryGroup);
    layerThicknessDisplay->setDigitCount(5);
    layerThicknessDisplay->setSegmentStyle(QLCDNumber::Flat);
    layerThicknessDisplay->setMinimumHeight(34);
    layerThicknessDisplay->setStyleSheet("QLCDNumber { background-color: #1E293B; color: #00E676; border: 1px solid #16A34A; }");
    layerThicknessDisplay->display(0);
    layerMetricsGrid->addWidget(layerThicknessDisplay, 1, 1);
    layerTelemetryLayout->addLayout(layerMetricsGrid);
    telemCol->addWidget(layerTelemetryGroup);

    // Real-Time OPC / PLC Cylinder & Handshake Status Group
    auto* statusGroup = new QGroupBox("PLC & Cylinder Status", telemHost);
    auto* statusLayout = new QGridLayout(statusGroup);
    statusLayout->setSpacing(6);

    auto makeLcd = [&](int digits, const char* colorHex) {
        auto* lcd = new QLCDNumber(statusGroup);
        lcd->setDigitCount(digits);
        lcd->setSegmentStyle(QLCDNumber::Flat);
        lcd->setMinimumHeight(32);
        lcd->setStyleSheet(QString("QLCDNumber { background-color: #1E293B; color: %1; }").arg(colorHex));
        return lcd;
    };

    statusLayout->addWidget(new QLabel("<b>Cylinders (um):</b>"), 0, 0, 1, 2);
    statusLayout->addWidget(new QLabel("Source:"), 1, 0);
    sourceCylPos = makeLcd(7, "#00E676");
    statusLayout->addWidget(sourceCylPos, 1, 1);

    statusLayout->addWidget(new QLabel("Sink:"), 2, 0);
    sinkCylPos = makeLcd(7, "#00E676");
    statusLayout->addWidget(sinkCylPos, 2, 1);

    statusLayout->addWidget(new QLabel("g_Source:"), 3, 0);
    g_sourceCylPos = makeLcd(7, "#64FFDA");
    statusLayout->addWidget(g_sourceCylPos, 3, 1);

    statusLayout->addWidget(new QLabel("g_Sink:"), 4, 0);
    g_sinkCylPos = makeLcd(7, "#64FFDA");
    statusLayout->addWidget(g_sinkCylPos, 4, 1);

    auto* hline = new QFrame(statusGroup);
    hline->setFrameShape(QFrame::HLine);
    hline->setStyleSheet("QFrame { color: #CBD5E1; }");
    statusLayout->addWidget(hline, 5, 0, 1, 2);

    statusLayout->addWidget(new QLabel("<b>PLC Handshake:</b>"), 6, 0, 1, 2);
    statusLayout->addWidget(new QLabel("Layers Left:"), 7, 0);
    stacksLeft = makeLcd(5, "#FFD54F");
    statusLayout->addWidget(stacksLeft, 7, 1);

    statusLayout->addWidget(new QLabel("Ready2Powder:"), 8, 0);
    Ready2Powder = makeLcd(1, "#76FF03");
    statusLayout->addWidget(Ready2Powder, 8, 1);

    statusLayout->addWidget(new QLabel("Startup Done:"), 9, 0);
    StartUpDone = makeLcd(1, "#76FF03");
    statusLayout->addWidget(StartUpDone, 9, 1);

    statusLayout->addWidget(new QLabel("Surface Done:"), 10, 0);
    PowderSurfaceDone_2 = makeLcd(1, "#76FF03");
    statusLayout->addWidget(PowderSurfaceDone_2, 10, 1);

    telemCol->addWidget(statusGroup);
    telemCol->addStretch();
    telemScroll->setWidget(telemHost);
    m_machineTelemetryDock->setWidget(telemScroll);
    m_machineTelemetryDock->setMinimumWidth(240);
    addDockWidget(Qt::RightDockWidgetArea, m_machineTelemetryDock);

    actionMachineTelemetryDock = m_machineTelemetryDock->toggleViewAction();
    actionMachineTelemetryDock->setText("Machine\nTelemetry");
    actionMachineTelemetryDock->setToolTip("Show or hide live OPC/PLC & Active Layer Telemetry dock");
    addAction(actionMachineTelemetryDock);

    // ---------- Central Container: Top Ribbon + Vertical Splitter (3D Viewport / Progress Log) ----------
    auto* centralHost = new QWidget(this);
    setCentralWidget(centralHost);
    auto* centralRoot = new QVBoxLayout(centralHost);
    centralRoot->setContentsMargins(0, 0, 0, 0);
    centralRoot->setSpacing(0);

    // 1. Industrial Top Ribbon Bar (pinned across top)
    m_ribbonBar = new RibbonBar(centralHost);
    buildRibbonTabs();
    centralRoot->addWidget(m_ribbonBar, 0);

    // 2. Resizable Vertical Splitter: Top = 3D Laser-Melting Viewport, Bottom = Enlarged Progress Log
    m_centralVerticalSplitter = new QSplitter(Qt::Vertical, centralHost);
    m_centralVerticalSplitter->setChildrenCollapsible(false);
    centralRoot->addWidget(m_centralVerticalSplitter, 1);

    // ---------- Top Splitter Pane: 3D Viewport + Overlays + Layer Scrub Timeline ----------
    auto* viewportPane = new QWidget(m_centralVerticalSplitter);
    auto* viewportLayout = new QVBoxLayout(viewportPane);
    viewportLayout->setContentsMargins(0, 0, 0, 0);
    viewportLayout->setSpacing(0);

    m_simViewport = new SimViewport3D(viewportPane);
    m_telemetryHud = new SimTelemetryHud(m_simViewport);
    m_thermalLegend = new ThermalLegendWidget(m_simViewport);

    connect(m_thermalLegend, &ThermalLegendWidget::visibilityMaskChanged,
            m_simViewport, &SimViewport3D::setThermalVisibilityMask);
    connect(m_simViewport, &SimViewport3D::viewportLayoutResized, this, [this](int, int) {
        repositionViewportOverlays();
    });

    viewportLayout->addWidget(m_simViewport, 1);

    // Bottom Timeline & Layer Scrub Bar beneath 3D Viewport
    auto* scrubBar = new QFrame(viewportPane);
    scrubBar->setStyleSheet(
        "QFrame { background-color: #161D2A; border-top: 1px solid #2D3A4F; }"
        "QLabel { color: #CBD5E1; font-size: 8.5pt; font-weight: 600; }"
        "QSlider::groove:horizontal { height: 6px; background: #334155; border-radius: 3px; }"
        "QSlider::sub-page:horizontal { background: #38BDF8; border-radius: 3px; }"
        "QSlider::handle:horizontal { background: #F8FAFC; border: 1px solid #0284C7; width: 14px; margin: -5px 0; border-radius: 7px; }"
    );
    auto* scrubLayout = new QHBoxLayout(scrubBar);
    scrubLayout->setContentsMargins(10, 4, 10, 4);
    scrubLayout->setSpacing(8);

    m_timelinePlayPauseBtn = new QToolButton(scrubBar);
    m_timelinePlayPauseBtn->setIcon(RibbonIcons::icon(RibbonIconId::SimPlay, 16));
    m_timelinePlayPauseBtn->setText("Play");
    m_timelinePlayPauseBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_timelinePlayPauseBtn->setCursor(Qt::PointingHandCursor);
    m_timelinePlayPauseBtn->setEnabled(false);
    m_timelinePlayPauseBtn->setStyleSheet(
        "QToolButton { background-color: #1E293B; color: #F8FAFC; border: 1px solid #475569; "
        "border-radius: 4px; padding: 2px 10px; font-weight: 700; font-size: 8pt; }"
        "QToolButton:hover { background-color: #334155; }"
        "QToolButton:disabled { color: #64748B; border-color: #334155; }");
    connect(m_timelinePlayPauseBtn, &QToolButton::clicked, this, [this]() {
        if (!m_simPlayback) return;
        if (m_simPlayback->state() == SimPlaybackController::State::Playing) {
            onSimPauseClicked();
        } else {
            onSimRunClicked();
        }
    });
    scrubLayout->addWidget(m_timelinePlayPauseBtn);

    scrubLayout->addWidget(new QLabel("Layer Scrub:", scrubBar));
    m_layerScrubSlider = new QSlider(Qt::Horizontal, scrubBar);
    m_layerScrubSlider->setRange(0, 0);
    m_layerScrubSlider->setValue(0);
    m_layerScrubSlider->setEnabled(false);
    connect(m_layerScrubSlider, &QSlider::sliderMoved, this, &MainWindow::onScrubSliderMoved);
    connect(m_layerScrubSlider, &QSlider::sliderReleased, this, &MainWindow::onScrubSliderReleased);
    scrubLayout->addWidget(m_layerScrubSlider, 1);

    m_scrubLayerReadout = new QLabel("Layer -- / --  (Z = 0.000 mm)", scrubBar);
    m_scrubLayerReadout->setStyleSheet(
        "color: #38BDF8; font-family: 'Consolas', monospace; font-size: 8.5pt; font-weight: 700;");
    scrubLayout->addWidget(m_scrubLayerReadout);

    loadVerifyProgress = new QProgressBar(scrubBar);
    loadVerifyProgress->setRange(0, 100);
    loadVerifyProgress->setValue(0);
    loadVerifyProgress->setFixedWidth(135);
    loadVerifyProgress->setMaximumHeight(16);
    loadVerifyProgress->setFormat("Verify: %p%");
    loadVerifyProgress->setStyleSheet(
        "QProgressBar { background-color: #1E293B; color: #E2E8F0; border: 1px solid #475569; font-size: 7.5pt; }"
        "QProgressBar::chunk { background-color: #0284C7; }");
    scrubLayout->addWidget(loadVerifyProgress);

    viewportLayout->addWidget(scrubBar, 0);
    m_centralVerticalSplitter->addWidget(viewportPane);

    // ---------- Bottom Splitter Pane: Enlarged & Toggleable Progress Log ----------
    m_progressLogPanel = new QFrame(m_centralVerticalSplitter);
    m_progressLogPanel->setObjectName("ProgressLogPanel");
    m_progressLogPanel->setMinimumHeight(140);
    m_progressLogPanel->setStyleSheet(
        "QFrame#ProgressLogPanel { background-color: #DCE2EB; border-top: 1px solid #94A3B8; }");

    auto* logLayout = new QVBoxLayout(m_progressLogPanel);
    logLayout->setContentsMargins(8, 5, 8, 6);
    logLayout->setSpacing(4);

    auto* logHeader = new QHBoxLayout();
    logHeader->setSpacing(8);

    auto* logTitle = new QLabel("<b>PROGRESS & SYSTEM LOG</b>", m_progressLogPanel);
    logTitle->setStyleSheet("color: #0F172A; font-size: 8.5pt; letter-spacing: 0.5px;");
    logHeader->addWidget(logTitle);

    auto* logLegend = new QLabel(
        "<span style='color:#69F0AE; font-weight:bold;'>● Ready/OK</span>  "
        "<span style='color:#4FC3F7; font-weight:bold;'>● PLC/Layer</span>  "
        "<span style='color:#FFB74D; font-weight:bold;'>● Warn/Pause</span>  "
        "<span style='color:#FF5252; font-weight:bold;'>● Error/E-Stop</span>",
        m_progressLogPanel);
    logLegend->setStyleSheet(
        "QLabel { font-size: 8pt; background-color: #1E293B; padding: 2px 8px; border-radius: 4px; }");
    logHeader->addWidget(logLegend);

    logHeader->addStretch();

    auto makeLogBtn = [this](const QString& label, const QString& tip) {
        auto* b = new QPushButton(label, m_progressLogPanel);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet(
            "QPushButton { background-color: #FFFFFF; color: #1E293B; border: 1px solid #94A3B8; "
            "border-radius: 4px; padding: 2px 10px; font-size: 8pt; font-weight: 600; }"
            "QPushButton:hover { background-color: #E2E8F0; color: #0F172A; }");
        return b;
    };

    auto* expandLogQuickBtn = makeLogBtn("Expand / Restore", "Toggle expanded log height (Ctrl+Shift+L)");
    connect(expandLogQuickBtn, &QPushButton::clicked, this, &MainWindow::onViewExpandLog);
    logHeader->addWidget(expandLogQuickBtn);

    auto* clearLogQuickBtn = makeLogBtn("Clear", "Clear log output (Ctrl+Shift+Delete)");
    connect(clearLogQuickBtn, &QPushButton::clicked, this, &MainWindow::onEditClearLog);
    logHeader->addWidget(clearLogQuickBtn);

    auto* exportLogQuickBtn = makeLogBtn("Export", "Export log to text file (Ctrl+E)");
    connect(exportLogQuickBtn, &QPushButton::clicked, this, &MainWindow::onFileExport);
    logHeader->addWidget(exportLogQuickBtn);

    auto* hideLogQuickBtn = makeLogBtn("Hide (Ctrl+L)", "Hide Progress Log so 3D viewport claims 100% height (Ctrl+L)");
    connect(hideLogQuickBtn, &QPushButton::clicked, this, [this]() {
        if (actionToggleProgressLog) actionToggleProgressLog->setChecked(false);
    });
    logHeader->addWidget(hideLogQuickBtn);

    logLayout->addLayout(logHeader);

    textEdit = new QTextEdit(m_progressLogPanel);
    textEdit->setReadOnly(true);
    textEdit->document()->setMaximumBlockCount(5000);
    textEdit->setStyleSheet(
        "QTextEdit {"
        "   font-family: 'Consolas', 'Cascadia Code', 'Courier New', monospace;"
        "   font-size: 9.5pt;"
        "   background-color: #0D1117;"
        "   color: #D4D4D4;"
        "   border: 1px solid #30363D;"
        "   border-radius: 5px;"
        "   padding: 6px;"
        "}"
    );
    logLayout->addWidget(textEdit, 1);

    m_centralVerticalSplitter->addWidget(m_progressLogPanel);

    // Generous default Progress Log footprint: ~70% 3D Viewport / ~30% Full-Width Progress Log
    m_centralVerticalSplitter->setStretchFactor(0, 7);
    m_centralVerticalSplitter->setStretchFactor(1, 3);
    m_savedSplitterSizes = {530, 240};
    m_centralVerticalSplitter->setSizes(m_savedSplitterSizes);

    statusBar()->showMessage("Ready", 3000);
}

// ============================================================================
// Build All 6 Industrial Ribbon Tabs + Quick Access Bar
// ============================================================================
void MainWindow::buildRibbonTabs() {
    // ---------- Quick Access Bar ----------
    m_ribbonBar->addQuickAccessAction(actionOpen);
    simQuickLoadBtn = m_ribbonBar->addQuickAccessButton(
        "Load .marc v2",
        RibbonIcons::icon(RibbonIconId::SimLoadMarc, 16),
        "Open and verify a .marc v2 slice file in the 3D Laser-Melting Simulator");
    connect(simQuickLoadBtn, &QToolButton::clicked, this, &MainWindow::onSimLoadClicked);
    m_ribbonBar->addQuickAccessAction(actionSave);
    m_ribbonBar->addQuickAccessSeparator();
    actionToggleProgressLog->setIcon(RibbonIcons::icon(RibbonIconId::LogPanel, 16));
    m_ribbonBar->addQuickAccessAction(actionToggleProgressLog);
    actionProjectExplorer->setIcon(RibbonIcons::icon(RibbonIconId::ProjectExplorer, 16));
    m_ribbonBar->addQuickAccessAction(actionProjectExplorer);
    actionMachineTelemetryDock->setIcon(RibbonIcons::icon(RibbonIconId::MachineTelemetry, 16));
    m_ribbonBar->addQuickAccessAction(actionMachineTelemetryDock);

    // Always-visible EMERGENCY STOP button in Quick Access Strip
    EmergencyStop = m_ribbonBar->emergencyStopButton();
    connect(EmergencyStop, &QPushButton::clicked, this, &MainWindow::on_EmergencyStop_clicked);

    // Create Ribbon Tabs
    m_tabFileIdx       = m_ribbonBar->addRibbonTab("File");
    m_tabMachineIdx    = m_ribbonBar->addRibbonTab("Machine");
    m_tabProcessIdx    = m_ribbonBar->addRibbonTab("Process");
    m_tabSimulationIdx = m_ribbonBar->addRibbonTab("Simulation");
    m_tabViewIdx       = m_ribbonBar->addRibbonTab("View");
    m_tabHelpIdx       = m_ribbonBar->addRibbonTab("Help");

    // Helper to stack 2 compact buttons vertically inside a RibbonGroup
    auto makeTwoRowCol = [](QWidget* topW, QWidget* botW, QWidget* parent) {
        auto* colHost = new QWidget(parent);
        auto* v = new QVBoxLayout(colHost);
        v->setContentsMargins(0, 2, 0, 2);
        v->setSpacing(3);
        if (topW) v->addWidget(topW);
        if (botW) v->addWidget(botW);
        v->addStretch();
        return colHost;
    };

    // ==================== TAB 1: FILE ====================
    {
        RibbonGroup* grpProj = m_ribbonBar->addGroup(m_tabFileIdx, "Project");
        grpProj->addWidget(RibbonBar::makeLargeActionButton(actionNew, RibbonIcons::icon(RibbonIconId::NewProject), grpProj));
        grpProj->addWidget(RibbonBar::makeLargeActionButton(actionOpen, RibbonIcons::icon(RibbonIconId::OpenProject), grpProj));
        grpProj->addWidget(makeTwoRowCol(
            RibbonBar::makeCompactActionButton(actionSave, RibbonIcons::icon(RibbonIconId::SaveProject, 16), grpProj),
            RibbonBar::makeCompactActionButton(actionSaveAs, RibbonIcons::icon(RibbonIconId::SaveAs, 16), grpProj),
            grpProj));

        RibbonGroup* grpAttach = m_ribbonBar->addGroup(m_tabFileIdx, "Job Files");
        auto* btnAttachMarc = RibbonBar::makeLargeButton(
            "Attach\n.marc", RibbonIcons::icon(RibbonIconId::AttachMarc),
            "Validate and attach a .marc scan file to the active project", grpAttach);
        connect(btnAttachMarc, &QToolButton::clicked, this, &MainWindow::onProjectAttachMarc);
        auto* btnAttachJson = RibbonBar::makeLargeButton(
            "Attach\n.json", RibbonIcons::icon(RibbonIconId::AttachJson),
            "Validate and attach a buildStyles .json configuration to the active project", grpAttach);
        connect(btnAttachJson, &QToolButton::clicked, this, &MainWindow::onProjectAttachJson);
        grpAttach->addWidget(btnAttachMarc);
        grpAttach->addWidget(btnAttachJson);

        RibbonGroup* grpExport = m_ribbonBar->addGroup(m_tabFileIdx, "Export & Workspace");
        grpExport->addWidget(makeTwoRowCol(
            RibbonBar::makeCompactActionButton(actionExport, RibbonIcons::icon(RibbonIconId::ExportFile, 16), grpExport),
            RibbonBar::makeCompactActionButton(actionGenerateSVGs, RibbonIcons::icon(RibbonIconId::GenerateSvg, 16), grpExport),
            grpExport));
        grpExport->addWidget(makeTwoRowCol(
            RibbonBar::makeCompactActionButton(actionPreferences, RibbonIcons::icon(RibbonIconId::Preferences, 16), grpExport),
            RibbonBar::makeCompactActionButton(actionResetParameters, RibbonIcons::icon(RibbonIconId::ResetParams, 16), grpExport),
            grpExport));
        grpExport->addWidget(RibbonBar::makeLargeActionButton(actionExit, RibbonIcons::icon(RibbonIconId::ExitApp), grpExport));
    }

    // ==================== TAB 2: MACHINE (Default Startup Tab) ====================
    {
        RibbonGroup* grpConn = m_ribbonBar->addGroup(m_tabMachineIdx, "Connections");
        auto* btnOpc = RibbonBar::makeLargeButton(
            "Initialize\nOPC", RibbonIcons::icon(RibbonIconId::OpcConnect),
            "Connect to CoDeSys PLC OPC UA Server", grpConn);
        connect(btnOpc, &QToolButton::clicked, this, &MainWindow::on_InitOPC_clicked);
        InitOPC = btnOpc;

        auto* btnScan = RibbonBar::makeLargeButton(
            "Initialize\nScanner", RibbonIcons::icon(RibbonIconId::ScannerInit),
            "Initialize SCANLAB RTC5 scan head (manual diagnostics mode)", grpConn);
        connect(btnScan, &QToolButton::clicked, this, &MainWindow::on_InitScanner_clicked);
        InitScanner = btnScan;

        grpConn->addWidget(btnOpc);
        grpConn->addWidget(btnScan);
        grpConn->addWidget(RibbonBar::makeLargeActionButton(
            actionInitialize, RibbonIcons::icon(RibbonIconId::SystemInit), grpConn));

        RibbonGroup* grpStartup = m_ribbonBar->addGroup(m_tabMachineIdx, "Startup & Pilot Test");
        auto* btnStartup = RibbonBar::makeLargeButton(
            "Machine\nStart Up", RibbonIcons::icon(RibbonIconId::MachineStartUp),
            "Release drive interlocks and send PLC machine startup sequence command", grpStartup);
        connect(btnStartup, &QToolButton::clicked, this, &MainWindow::on_StartUP_clicked);
        StartUP = btnStartup;

        auto* btnPilotTest = RibbonBar::makeLargeButton(
            "Scanner\nTest", RibbonIcons::icon(RibbonIconId::ScannerPilotTest),
            "Acquire RTC5 scanner only, mark squares in 0 W pilot mode at low speed, and release resources",
            grpStartup);
        connect(btnPilotTest, &QToolButton::clicked, this, &MainWindow::onTestSLMProcess_clicked);
        Test_Slm_process = btnPilotTest;

        grpStartup->addWidget(btnStartup);
        grpStartup->addWidget(btnPilotTest);

        RibbonGroup* grpPowder = m_ribbonBar->addGroup(m_tabMachineIdx, "Powder Fill Operation");
        auto* pfFormWidget = new QWidget(grpPowder);
        auto* pfGrid = new QGridLayout(pfFormWidget);
        pfGrid->setContentsMargins(2, 0, 4, 0);
        pfGrid->setHorizontalSpacing(5);
        pfGrid->setVerticalSpacing(3);

        pfGrid->addWidget(new QLabel("dSource:"), 0, 0);
        deltaSource = new QDoubleSpinBox(pfFormWidget);
        deltaSource->setRange(0, 10000);
        deltaSource->setValue(50);
        deltaSource->setDecimals(1);
        deltaSource->setSuffix(" um");
        deltaSource->setFixedWidth(92);
        pfGrid->addWidget(deltaSource, 0, 1);

        pfGrid->addWidget(new QLabel("dSink:"), 0, 2);
        deltaSink = new QDoubleSpinBox(pfFormWidget);
        deltaSink->setRange(0, 10000);
        deltaSink->setValue(50);
        deltaSink->setDecimals(1);
        deltaSink->setSuffix(" um");
        deltaSink->setFixedWidth(92);
        pfGrid->addWidget(deltaSink, 0, 3);

        pfGrid->addWidget(new QLabel("Layers:"), 1, 0);
        noOfStacks = new QDoubleSpinBox(pfFormWidget);
        noOfStacks->setRange(0, 10000);
        noOfStacks->setValue(0);
        noOfStacks->setDecimals(0);
        noOfStacks->setFixedWidth(92);
        pfGrid->addWidget(noOfStacks, 1, 1);

        grpPowder->addWidget(pfFormWidget);

        auto* btnPowder = RibbonBar::makeLargeButton(
            "Start\nPowder Fill", RibbonIcons::icon(RibbonIconId::PowderFill),
            "Validate parameters and execute PLC powder-bed preparation cycles", grpPowder);
        connect(btnPowder, &QToolButton::clicked, this, &MainWindow::on_Prep_Powder_Fill_clicked);
        Prep_Powder_Fill = btnPowder;
        grpPowder->addWidget(btnPowder);
    }

    // ==================== TAB 3: PROCESS (Live SLM Execution) ====================
    {
        RibbonGroup* grpExec = m_ribbonBar->addGroup(m_tabProcessIdx, "Live Build Execution");
        grpExec->addWidget(RibbonBar::makeLargeActionButton(
            actionStart, RibbonIcons::icon(RibbonIconId::ProcessStart), grpExec));
        grpExec->addWidget(RibbonBar::makeLargeActionButton(
            actionPause, RibbonIcons::icon(RibbonIconId::ProcessPause), grpExec));
        grpExec->addWidget(RibbonBar::makeLargeActionButton(
            actionResume, RibbonIcons::icon(RibbonIconId::ProcessResume), grpExec));
        grpExec->addWidget(RibbonBar::makeLargeActionButton(
            actionStop, RibbonIcons::icon(RibbonIconId::ProcessStop), grpExec));

        RibbonGroup* grpCfg = m_ribbonBar->addGroup(m_tabProcessIdx, "Telemetry & SVG Scale");
        grpCfg->addWidget(RibbonBar::makeLargeActionButton(
            actionMachineTelemetryDock, RibbonIcons::icon(RibbonIconId::MachineTelemetry), grpCfg));

        auto* svgBox = new QWidget(grpCfg);
        auto* svgCol = new QVBoxLayout(svgBox);
        svgCol->setContentsMargins(4, 4, 4, 2);
        svgCol->setSpacing(3);
        svgCol->addWidget(new QLabel("Legacy SVG Scale:"));
        svgScaleSpinBox = new QDoubleSpinBox(svgBox);
        svgScaleSpinBox->setRange(1.0, 100.0);
        svgScaleSpinBox->setValue(20.0);
        svgScaleSpinBox->setSuffix(" px/mm");
        svgScaleSpinBox->setFixedWidth(110);
        svgCol->addWidget(svgScaleSpinBox);
        grpCfg->addWidget(svgBox);
    }

    // ==================== TAB 4: SIMULATION (.marc v2 3D Melting) ====================
    {
        RibbonGroup* grpFile = m_ribbonBar->addGroup(m_tabSimulationIdx, "Mode & Slice Job");
        auto* modeHost = new QWidget(grpFile);
        auto* modeCol = new QVBoxLayout(modeHost);
        modeCol->setContentsMargins(2, 4, 4, 2);
        modeCol->setSpacing(4);
        simulationModeToggle = new QCheckBox("Simulation Mode\n(Hardware Bypassed)", modeHost);
        simulationModeToggle->setCursor(Qt::PointingHandCursor);
        simulationModeToggle->setStyleSheet("QCheckBox { font-weight: 700; color: #0F172A; }");
        connect(simulationModeToggle, &QCheckBox::toggled, this, &MainWindow::onSimulationToggleToggled);
        modeCol->addWidget(simulationModeToggle);
        grpFile->addWidget(modeHost);

        simLoadBtn = RibbonBar::makeLargeButton(
            "Load\n.marc v2", RibbonIcons::icon(RibbonIconId::SimLoadMarc),
            "Open, CRC32-verify, and load a .marc v2 build for 3D laser-melting simulation", grpFile);
        connect(simLoadBtn, &QToolButton::clicked, this, &MainWindow::onSimLoadClicked);
        grpFile->addWidget(simLoadBtn);

        simSvgBtn = RibbonBar::makeLargeButton(
            "Export\nv2 SVGs", RibbonIcons::icon(RibbonIconId::GenerateSvg),
            "Export semantic per-layer 2D SVGs from a .marc v2 file", grpFile);
        connect(simSvgBtn, &QToolButton::clicked, this, &MainWindow::onSimSvgClicked);
        grpFile->addWidget(simSvgBtn);

        RibbonGroup* grpPlay = m_ribbonBar->addGroup(m_tabSimulationIdx, "Playback");
        simRunBtn = RibbonBar::makeLargeButton(
            "Play /\nResume", RibbonIcons::icon(RibbonIconId::SimPlay),
            "Run physically-timed 3D laser-melting simulation", grpPlay);
        connect(simRunBtn, &QToolButton::clicked, this, &MainWindow::onSimRunClicked);
        grpPlay->addWidget(simRunBtn);

        simPauseBtn = RibbonBar::makeCompactButton(
            "Pause", RibbonIcons::icon(RibbonIconId::SimPause, 16),
            "Pause simulation at exact instantaneous laser beam position", grpPlay);
        connect(simPauseBtn, &QToolButton::clicked, this, &MainWindow::onSimPauseClicked);

        simStopBtn = RibbonBar::makeCompactButton(
            "Reset", RibbonIcons::icon(RibbonIconId::SimStopReset, 16),
            "Stop playback and reset growing 3D build to Layer 1", grpPlay);
        connect(simStopBtn, &QToolButton::clicked, this, &MainWindow::onSimStopClicked);
        grpPlay->addWidget(makeTwoRowCol(simPauseBtn, simStopBtn, grpPlay));

        simStepBtn = RibbonBar::makeCompactButton(
            "Step Layer", RibbonIcons::icon(RibbonIconId::SimStepLayer, 16),
            "Commit active layer to 3D part and step to the start of the next layer", grpPlay);
        connect(simStepBtn, &QToolButton::clicked, this, &MainWindow::onSimStepClicked);

        simStepBlockBtn = RibbonBar::makeCompactButton(
            "Step Block", RibbonIcons::icon(RibbonIconId::SimStepBlock, 16),
            "Step forward by one ScanBlock within the active layer", grpPlay);
        connect(simStepBlockBtn, &QToolButton::clicked, this, &MainWindow::onSimStepBlockClicked);
        grpPlay->addWidget(makeTwoRowCol(simStepBtn, simStepBlockBtn, grpPlay));

        RibbonGroup* grpSpeed = m_ribbonBar->addGroup(m_tabSimulationIdx, "Scan Speed Multiplier");
        auto* speedWidget = new QWidget(grpSpeed);
        auto* speedGrid = new QGridLayout(speedWidget);
        speedGrid->setContentsMargins(2, 2, 2, 2);
        speedGrid->setHorizontalSpacing(5);
        speedGrid->setVerticalSpacing(3);

        speedGrid->addWidget(new QLabel("Preset:"), 0, 0);
        simSpeedPresetCombo = new QComboBox(speedWidget);
        const double presets[] = {1.0, 2.0, 5.0, 10.0, 25.0, 50.0, 100.0, 250.0, 500.0, 1000.0};
        for (double mult : presets) {
            simSpeedPresetCombo->addItem(QString("%1x").arg(static_cast<int>(mult)), mult);
        }
        simSpeedPresetCombo->setCurrentIndex(3); // 10x default
        simSpeedPresetCombo->setFixedWidth(78);
        connect(simSpeedPresetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &MainWindow::onSimSpeedPresetChanged);
        speedGrid->addWidget(simSpeedPresetCombo, 0, 1);

        speedGrid->addWidget(new QLabel("Custom:"), 1, 0);
        simCustomSpeedSpin = new QDoubleSpinBox(speedWidget);
        simCustomSpeedSpin->setRange(0.1, 5000.0);
        simCustomSpeedSpin->setDecimals(1);
        simCustomSpeedSpin->setSingleStep(5.0);
        simCustomSpeedSpin->setValue(10.0);
        simCustomSpeedSpin->setSuffix(" x");
        simCustomSpeedSpin->setFixedWidth(78);
        connect(simCustomSpeedSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, &MainWindow::onSimCustomMultiplierChanged);
        speedGrid->addWidget(simCustomSpeedSpin, 1, 1);
        grpSpeed->addWidget(speedWidget);

        RibbonGroup* grpVis = m_ribbonBar->addGroup(m_tabSimulationIdx, "Visualization & Logging");
        simShowLaserDotBtn = RibbonBar::makeCompactButton(
            "Red Laser Dot", RibbonIcons::icon(RibbonIconId::LaserDot, 16),
            "Show or hide the active red laser focus spot & molten wake", grpVis);
        simShowLaserDotBtn->setCheckable(true);
        simShowLaserDotBtn->setChecked(true);
        connect(simShowLaserDotBtn, &QToolButton::toggled, this, [this](bool on) {
            if (m_simViewport) m_simViewport->setShowLaserDot(on);
        });

        simShowJumpsBtn = RibbonBar::makeCompactButton(
            "Jump Paths", RibbonIcons::icon(RibbonIconId::JumpPath, 16),
            "Show or hide non-lasing galvo jump vectors and reticle", grpVis);
        simShowJumpsBtn->setCheckable(true);
        simShowJumpsBtn->setChecked(false);
        connect(simShowJumpsBtn, &QToolButton::toggled, this, [this](bool on) {
            if (m_simViewport) m_simViewport->setShowJumpPaths(on);
        });
        grpVis->addWidget(makeTwoRowCol(simShowLaserDotBtn, simShowJumpsBtn, grpVis));

        simShowGrowing3DBtn = RibbonBar::makeCompactButton(
            "Growing 3D Part", RibbonIcons::icon(RibbonIconId::Strata3D, 16),
            "Toggle progressive 3D part growth vs. active layer only", grpVis);
        simShowGrowing3DBtn->setCheckable(true);
        simShowGrowing3DBtn->setChecked(true);
        connect(simShowGrowing3DBtn, &QToolButton::toggled, this, [this](bool on) {
            if (m_simViewport) m_simViewport->setShowGrowing3DPart(on);
        });

        simShowSupportsBtn = RibbonBar::makeCompactButton(
            "Show Supports", RibbonIcons::icon(RibbonIconId::Supports, 16),
            "Show or hide DMLS support structures", grpVis);
        simShowSupportsBtn->setCheckable(true);
        simShowSupportsBtn->setChecked(true);
        connect(simShowSupportsBtn, &QToolButton::toggled, this, [this](bool on) {
            if (m_simViewport) m_simViewport->setShowSupports(on);
        });
        grpVis->addWidget(makeTwoRowCol(simShowGrowing3DBtn, simShowSupportsBtn, grpVis));

        simShowGhostBtn = RibbonBar::makeCompactButton(
            "Unmelted Ghost", RibbonIcons::icon(RibbonIconId::GhostPreview, 16),
            "Preview remaining unmelted scan vectors on the active layer", grpVis);
        simShowGhostBtn->setCheckable(true);
        simShowGhostBtn->setChecked(true);
        connect(simShowGhostBtn, &QToolButton::toggled, this, [this](bool on) {
            if (m_simViewport) m_simViewport->setShowUnmeltedGhost(on);
        });

        auto* verbHost = new QWidget(grpVis);
        auto* verbRow = new QHBoxLayout(verbHost);
        verbRow->setContentsMargins(0, 0, 0, 0);
        verbRow->setSpacing(4);
        verbRow->addWidget(new QLabel("Log:"));
        simVerbosityCombo = new QComboBox(verbHost);
        simVerbosityCombo->addItem("Layer Summary", 0);
        simVerbosityCombo->addItem("Per-Block Detail", 1);
        connect(simVerbosityCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &MainWindow::onSimVerbosityChanged);
        verbRow->addWidget(simVerbosityCombo);

        grpVis->addWidget(makeTwoRowCol(simShowGhostBtn, verbHost, grpVis));
    }

    // ==================== TAB 5: VIEW ====================
    {
        RibbonGroup* grpPanels = m_ribbonBar->addGroup(m_tabViewIdx, "Workspace Panels");
        grpPanels->addWidget(RibbonBar::makeLargeActionButton(
            actionToggleProgressLog, RibbonIcons::icon(RibbonIconId::LogPanel), grpPanels));
        grpPanels->addWidget(RibbonBar::makeLargeActionButton(
            actionProjectExplorer, RibbonIcons::icon(RibbonIconId::ProjectExplorer), grpPanels));
        grpPanels->addWidget(RibbonBar::makeLargeActionButton(
            actionMachineTelemetryDock, RibbonIcons::icon(RibbonIconId::MachineTelemetry), grpPanels));
        grpPanels->addWidget(makeTwoRowCol(
            RibbonBar::makeCompactActionButton(actionTelemetryHud, RibbonIcons::icon(RibbonIconId::TelemetryHud, 16), grpPanels),
            RibbonBar::makeCompactActionButton(actionThermalLegend, RibbonIcons::icon(RibbonIconId::ThermalLegend, 16), grpPanels),
            grpPanels));
        grpPanels->addWidget(makeTwoRowCol(
            RibbonBar::makeCompactActionButton(actionExpandLog, RibbonIcons::icon(RibbonIconId::LogPanel, 16), grpPanels),
            RibbonBar::makeCompactActionButton(actionStatusBar, RibbonIcons::icon(RibbonIconId::StatusBar, 16), grpPanels),
            grpPanels));

        RibbonGroup* grpCam = m_ribbonBar->addGroup(m_tabViewIdx, "3D Camera Presets");
        auto* btnIso = RibbonBar::makeLargeButton(
            "Isometric", RibbonIcons::icon(RibbonIconId::CameraIso),
            "Standard 3D isometric build-plate view", grpCam);
        connect(btnIso, &QToolButton::clicked, this, [this]() { if (m_simViewport) m_simViewport->setViewIsometric(); });
        grpCam->addWidget(btnIso);

        auto* btnTop = RibbonBar::makeLargeButton(
            "Top (2D)", RibbonIcons::icon(RibbonIconId::CameraTop),
            "Orthographic top-down 2D layer inspection view", grpCam);
        connect(btnTop, &QToolButton::clicked, this, [this]() { if (m_simViewport) m_simViewport->setViewTop(); });
        grpCam->addWidget(btnTop);

        auto* btnFront = RibbonBar::makeCompactButton(
            "Front", RibbonIcons::icon(RibbonIconId::CameraFront, 16), "Front elevation view", grpCam);
        connect(btnFront, &QToolButton::clicked, this, [this]() { if (m_simViewport) m_simViewport->setViewFront(); });
        auto* btnSide = RibbonBar::makeCompactButton(
            "Side", RibbonIcons::icon(RibbonIconId::CameraSide, 16), "Right side elevation view", grpCam);
        connect(btnSide, &QToolButton::clicked, this, [this]() { if (m_simViewport) m_simViewport->setViewSide(); });
        grpCam->addWidget(makeTwoRowCol(btnFront, btnSide, grpCam));

        auto* btnFit = RibbonBar::makeCompactButton(
            "Fit Plate", RibbonIcons::icon(RibbonIconId::CameraFit, 16), "Frame full build plate (Double-Click viewport)", grpCam);
        connect(btnFit, &QToolButton::clicked, this, [this]() { if (m_simViewport) m_simViewport->fitToBuildPlate(); });
        auto* btnResetCam = RibbonBar::makeCompactButton(
            "Reset View", RibbonIcons::icon(RibbonIconId::CameraReset, 16), "Reset camera angle and zoom", grpCam);
        connect(btnResetCam, &QToolButton::clicked, this, [this]() { if (m_simViewport) m_simViewport->resetCamera(); });
        grpCam->addWidget(makeTwoRowCol(btnFit, btnResetCam, grpCam));

        RibbonGroup* grpStyle = m_ribbonBar->addGroup(m_tabViewIdx, "Appearance");
        viewShadedStrataBtn = RibbonBar::makeLargeButton(
            "Shaded\nStrata", RibbonIcons::icon(RibbonIconId::Strata3D),
            "Toggle completed 3D layers between Shaded Sintered-Metal Strata and Perimeter Wireframe",
            grpStyle);
        viewShadedStrataBtn->setCheckable(true);
        viewShadedStrataBtn->setChecked(true);
        connect(viewShadedStrataBtn, &QToolButton::toggled, this, &MainWindow::onSimGrowthModeToggled);
        grpStyle->addWidget(viewShadedStrataBtn);

        grpStyle->addWidget(RibbonBar::makeLargeActionButton(
            actionFullScreen, RibbonIcons::icon(RibbonIconId::FullScreen), grpStyle));
    }

    // ==================== TAB 6: HELP ====================
    {
        RibbonGroup* grpHelp = m_ribbonBar->addGroup(m_tabHelpIdx, "Help & About");
        grpHelp->addWidget(RibbonBar::makeLargeActionButton(
            actionDocumentation, RibbonIcons::icon(RibbonIconId::HelpDocs), grpHelp));
        grpHelp->addWidget(RibbonBar::makeLargeActionButton(
            actionCheckUpdates, RibbonIcons::icon(RibbonIconId::CheckUpdates), grpHelp));
        grpHelp->addWidget(RibbonBar::makeLargeActionButton(
            actionAbout, RibbonIcons::icon(RibbonIconId::AboutInfo), grpHelp));
    }

    // Point 1: Default startup Ribbon tab is "Machine"
    m_ribbonBar->setCurrentTab(m_tabMachineIdx);
}

void MainWindow::repositionViewportOverlays() {
    if (!m_simViewport) return;
    if (m_telemetryHud) {
        m_telemetryHud->move(12, 12);
    }
    if (m_thermalLegend) {
        const int x = (std::max)(12, m_simViewport->width() - m_thermalLegend->width() - 12);
        m_thermalLegend->move(x, 12);
    }
}

void MainWindow::saveWorkspaceLayoutSettings() {
    QSettings s("MarcSLM", "VolMarc");
    s.beginGroup("WorkspaceUI");
    s.setValue("windowGeometry", saveGeometry());
    s.setValue("windowState", saveState());
    if (m_ribbonBar) {
        s.setValue("ribbonCollapsed", m_ribbonBar->isCollapsed());
    }
    const bool logVis = actionToggleProgressLog ? actionToggleProgressLog->isChecked() : true;
    s.setValue("progressLogVisible", logVis);
    if (m_centralVerticalSplitter) {
        const QList<int> sizes = logVis ? m_centralVerticalSplitter->sizes() : m_savedSplitterSizes;
        if (sizes.size() == 2 && sizes[1] > 50) {
            s.setValue("splitterTop", sizes[0]);
            s.setValue("splitterBottom", sizes[1]);
        }
    }
    s.endGroup();
}

void MainWindow::restoreWorkspaceLayoutSettings() {
    QSettings s("MarcSLM", "VolMarc");
    s.beginGroup("WorkspaceUI");
    if (s.contains("windowGeometry")) {
        restoreGeometry(s.value("windowGeometry").toByteArray());
    }
    if (s.contains("windowState")) {
        restoreState(s.value("windowState").toByteArray());
    }
    if (m_ribbonBar && s.contains("ribbonCollapsed")) {
        m_ribbonBar->setCollapsed(s.value("ribbonCollapsed").toBool());
    }
    if (s.contains("splitterTop") && s.contains("splitterBottom")) {
        const int topH = (std::max)(220, s.value("splitterTop").toInt());
        const int botH = (std::max)(160, s.value("splitterBottom").toInt());
        m_savedSplitterSizes = {topH, botH};
        if (m_centralVerticalSplitter) {
            m_centralVerticalSplitter->setSizes(m_savedSplitterSizes);
        }
    }
    if (s.contains("progressLogVisible") && actionToggleProgressLog) {
        actionToggleProgressLog->setChecked(s.value("progressLogVisible").toBool());
    }
    s.endGroup();
}

// ============================================================================
// File / Edit / View / Help Slot Implementations
// ============================================================================

void MainWindow::onFileNew() {
    if (!mProjectManager) mProjectManager = new ProjectManager(this);
    if (mProjectManager->createNewProjectInteractive()) {
        if (textEdit) appendLog("✓ New project created successfully");
        if (statusBar()) statusBar()->showMessage("New project created", 3000);
    } else {
        if (textEdit) appendLog("✗ New project creation canceled or failed");
        if (statusBar()) statusBar()->showMessage("Project creation canceled/failed", 3000);
    }
}

void MainWindow::onFileOpen() {
    if (!mProjectManager) mProjectManager = new ProjectManager(this);
    if (mProjectManager->openProjectInteractive()) {
        if (textEdit) appendLog("✓ Project opened successfully");
        if (statusBar()) statusBar()->showMessage("Project opened", 3000);
    } else {
        if (textEdit) appendLog("✗ Project open canceled or failed");
        if (statusBar()) statusBar()->showMessage("Project open canceled/failed", 3000);
    }
}

void MainWindow::onFileSave() {
    appendLog("File -> Save");
    if (statusBar()) statusBar()->showMessage("Project saved", 3000);
}

void MainWindow::onFileSaveAs() {
    QString fileName = QFileDialog::getSaveFileName(this,
        "Save Project As", "", "MarcSLM Projects (*.mslm);;All Files (*)");

    if (!fileName.isEmpty()) {
        appendLog(QString("File -> Save As: %1").arg(fileName));
        if (statusBar()) statusBar()->showMessage(QString("Saved as: %1").arg(fileName), 3000);
    }
}

void MainWindow::onFileExport() {
    QString fileName = QFileDialog::getSaveFileName(this,
        "Export Log", "", "Text Files (*.txt);;All Files (*)");

    if (!fileName.isEmpty()) {
        QFile file(fileName);
        if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream out(&file);
            out << textEdit->toPlainText();
            file.close();
            appendLog(QString("✓ Log exported to: %1").arg(fileName));
            if (statusBar()) statusBar()->showMessage("Log exported successfully", 3000);
        } else {
            QMessageBox::warning(this, "Export Failed",
                "Could not write to file: " + fileName);
        }
    }
}

void MainWindow::shutdownAllResources() {
    if (mIsShuttingDown) {
        return;
    }
    mIsShuttingDown = true;

    if (textEdit) {
        appendLog("=== Application Shutdown Initiated ===");
    }

    // Stop hardware-free simulation workers first
    if (m_simPlayback) {
        m_simPlayback->pause();
    }
    if (mSimulationManager) {
        mSimulationManager->stop();
    }

    // 1. ProcessController::stopProcess() stops streaming threads, resets PLC MakeSurface to Idle,
    //    joins OPC worker thread, disconnects OPCController, and shuts down ScannerController.
    if (mProcessController) {
        if (textEdit) appendLog("Stopping process controller and releasing hardware...");
        mProcessController->stopProcess();
    }

    // 2. Defensive cleanup of individual managers in case any resource remained active
    if (mScanManager) {
        mScanManager->stopProcess();
        mScanManager->setOPCManager(nullptr);
    }

    if (mSLMWorkerManager) {
        mSLMWorkerManager->stopWorkers();
    }

    if (mScannerController && mScannerController->isInitialized()) {
        if (textEdit) appendLog("Shutting down scanner...");
        mScannerController->shutdown();
    }

    if (mOPCController && mOPCController->isInitialized()) {
        if (textEdit) appendLog("Shutting down OPC server...");
        mOPCController->writeStopProcess();
        mOPCController->stop();
    }

    if (textEdit) {
        appendLog("=== Hardware shutdown complete. Exiting application. ===");
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!mExitConfirmed && mProcessController && mProcessController->isActive()) {
        QMessageBox::StandardButton reply = QMessageBox::question(this,
            "Active Process Running",
            "A build process is currently active or paused.\n\n"
            "Stop the process, release all threads and OPC/Scanner resources, and exit?",
            QMessageBox::Yes | QMessageBox::No);
        if (reply != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }

    mExitConfirmed = true;
    saveWorkspaceLayoutSettings();
    shutdownAllResources();
    event->accept();
}

void MainWindow::onFileExit() {
    QMessageBox::StandardButton reply = QMessageBox::question(this,
        "Exit Application",
        "Are you sure you want to exit?\n\n"
        "All active threads and acquired OPC/Scanner resources will be safely released.",
        QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        mExitConfirmed = true;
        saveWorkspaceLayoutSettings();
        shutdownAllResources();
        close();
    }
}

void MainWindow::onEditPreferences() {
    appendLog("Edit -> Preferences");
    QMessageBox::information(this, "Preferences",
        "Preferences dialog will be implemented in future version.\n\n"
        "Current default settings are in use.");
    if (statusBar()) statusBar()->showMessage("Preferences opened", 3000);
}

void MainWindow::onEditClearLog() {
    QMessageBox::StandardButton reply = QMessageBox::question(this,
        "Clear Log",
        "Are you sure you want to clear the system log?",
        QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        textEdit->clear();
        appendLog("=== Log Cleared ===");
        if (statusBar()) statusBar()->showMessage("Log cleared", 3000);
    }
}

void MainWindow::onEditResetParameters() {
    QMessageBox::StandardButton reply = QMessageBox::question(this,
        "Reset Parameters",
        "Reset all parameters to default values?\n\n"
        "This will reset:\n"
        "- Powder fill parameters\n"
        "- SVG scale setting",
        QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        if (deltaSource) deltaSource->setValue(50);
        if (deltaSink) deltaSink->setValue(50);
        if (noOfStacks) noOfStacks->setValue(0);
        if (svgScaleSpinBox) svgScaleSpinBox->setValue(20.0);

        appendLog("✓ All parameters reset to defaults");
        if (statusBar()) statusBar()->showMessage("Parameters reset", 3000);
    }
}

void MainWindow::onViewFullScreen() {
    if (isFullScreen) {
        showNormal();
        isFullScreen = false;
        appendLog("View -> Full Screen Mode Disabled");
        if (statusBar()) statusBar()->showMessage("Normal view", 3000);
    } else {
        showFullScreen();
        isFullScreen = true;
        appendLog("View -> Full Screen Mode Enabled");
        if (statusBar()) statusBar()->showMessage("Full screen mode (Press F11 to exit)", 5000);
    }
}

void MainWindow::onViewStatusBar() {
    if (isStatusBarVisible) {
        statusBar()->hide();
        isStatusBarVisible = false;
        appendLog("View -> Status Bar Hidden");
    } else {
        statusBar()->show();
        isStatusBarVisible = true;
        appendLog("View -> Status Bar Shown");
    }
}

void MainWindow::onToggleProgressLog(bool visible) {
    if (!m_progressLogPanel || !m_centralVerticalSplitter) return;

    if (!visible) {
        const QList<int> cur = m_centralVerticalSplitter->sizes();
        if (cur.size() == 2 && cur[1] > 50) {
            m_savedSplitterSizes = cur;
        }
        m_progressLogPanel->hide();
        if (statusBar()) statusBar()->showMessage("Progress Log hidden (Press Ctrl+L to show)", 3000);
    } else {
        m_progressLogPanel->show();
        if (m_savedSplitterSizes.size() == 2 && m_savedSplitterSizes[1] >= 140) {
            m_centralVerticalSplitter->setSizes(m_savedSplitterSizes);
        } else {
            const int totalH = (std::max)(m_centralVerticalSplitter->height(), 720);
            m_centralVerticalSplitter->setSizes({static_cast<int>(totalH * 0.70),
                                                 static_cast<int>(totalH * 0.30)});
        }
        if (statusBar()) statusBar()->showMessage("Progress Log shown", 2500);
    }
    QTimer::singleShot(0, this, [this]() { repositionViewportOverlays(); });
}

void MainWindow::onViewExpandLog() {
    if (!m_centralVerticalSplitter || !m_progressLogPanel) return;
    if (actionToggleProgressLog && !actionToggleProgressLog->isChecked()) {
        actionToggleProgressLog->setChecked(true);
    }
    const int totalH = (std::max)(m_centralVerticalSplitter->height(), 720);
    if (isLogExpanded) {
        m_centralVerticalSplitter->setSizes({static_cast<int>(totalH * 0.70),
                                             static_cast<int>(totalH * 0.30)});
        isLogExpanded = false;
        if (statusBar()) statusBar()->showMessage("Log height: Standard (30%)", 3000);
    } else {
        m_centralVerticalSplitter->setSizes({static_cast<int>(totalH * 0.40),
                                             static_cast<int>(totalH * 0.60)});
        isLogExpanded = true;
        if (statusBar()) statusBar()->showMessage("Log height: Expanded (60%)", 3000);
    }
}

void MainWindow::onViewGenerateSVGs() {
    using namespace marc;

    if (!mProjectManager || !mProjectManager->hasProject()) {
        QMessageBox::warning(this, "No Project", "Open a project and attach a .marc file first.");
        return;
    }

    const QString marcAbs = mProjectManager->marcAbsolutePath();
    if (marcAbs.isEmpty()) {
        QMessageBox::warning(this, "No MARC Attached", "No .marc file is attached to the current project.");
        return;
    }

#ifdef _WIN32
    std::wstring marcPath = marcAbs.toStdWString();
    std::string err;
    if (!readSlices::isMarcFile(marcPath, &err)) {
        QMessageBox::warning(this, "Invalid File", QString("Not a valid MARC file: %1").arg(QString::fromStdString(err)));
        return;
    }
    readSlices reader;
    if (!reader.open(marcPath)) {
        QMessageBox::critical(this, "Read Failed", "Failed to read MARC file from project.");
        return;
    }
#else
    std::string marcPath = marcAbs.toStdString();
    std::string err;
    if (!readSlices::isMarcFile(marcPath, &err)) {
        QMessageBox::warning(this, "Invalid File", QString("Not a valid MARC file: %1").arg(QString::fromStdString(err)));
        return;
    }
    readSlices reader;
    if (!reader.open(marcPath)) {
        QMessageBox::critical(this, "Read Failed", "Failed to read MARC file from project.");
        return;
    }
#endif

    QDir projectDir = QFileInfo(mProjectManager->currentProject()->buildFilePath()).dir();
    QString outDir = projectDir.filePath("svgOutput");

    writeSVG::Options opt;
    opt.mmWidth = 200.0f;
    opt.mmHeight = 200.0f;
    opt.scale = svgScaleSpinBox ? static_cast<float>(svgScaleSpinBox->value()) : 20.0f;
    opt.zoom = 1.0f;
    opt.offsetX = 0.0f;
    opt.offsetY = 0.0f;
    opt.invertY = true;

    writeSVG writer(opt);
    if (writer.writeAll(reader.layers(), outDir.toStdString())) {
        appendLog(QString("✓ SVGs generated in: %1").arg(outDir));
        if (statusBar()) statusBar()->showMessage("SVG generation complete", 3000);

        QMessageBox msg(this);
        msg.setWindowTitle("SVGs Generated");
        msg.setText(QString("SVG images have been generated in:\n%1").arg(outDir));
        QPushButton* openBtn = msg.addButton("Open Folder", QMessageBox::AcceptRole);
        msg.addButton(QMessageBox::Ok);
        msg.exec();
        if (msg.clickedButton() == openBtn) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(outDir));
        }
    } else {
        QMessageBox::critical(this, "Export Failed", "Failed to generate SVGs");
    }
}

void MainWindow::onHelpDocumentation() {
    QMessageBox::information(this, "Documentation",
        "MarcSLM Machine Control System\n"
        "Version 4.1\n\n"
        "Documentation Topics:\n"
        "• Getting Started\n"
        "• OPC Configuration\n"
        "• Scanner Setup\n"
        "• Process Parameters\n"
        "• 3D .marc v2 Laser-Melting Simulation\n"
        "• Safety Guidelines\n"
        "• Troubleshooting\n\n"
        "For detailed documentation, please refer to docs/USER_GUIDE.md.");

    appendLog("Help -> Documentation opened");
    if (statusBar()) statusBar()->showMessage("Documentation displayed", 3000);
}

void MainWindow::onHelpAbout() {
    QMessageBox::about(this, "About MarcSLM",
        "<h2>MarcSLM Machine Control</h2>"
        "<p><b>Version:</b> 4.1.0</p>"
        "<p><b>Build Date:</b> " __DATE__ "</p>"
        "<p>&nbsp;</p>"
        "<p>Advanced Selective Laser Melting (SLM / DMLS) machine control system.</p>"
        "<p>&nbsp;</p>"
        "<p><b>Features:</b></p>"
        "<ul>"
        "<li>OPC UA communication with CoDeSys PLC</li>"
        "<li>SCANLAB RTC5 scanner control</li>"
        "<li>Real-time 3D .marc v2 laser-melting simulation</li>"
        "<li>Layer-by-layer streaming manufacturing</li>"
        "<li>Safety interlocks and emergency stop</li>"
        "</ul>"
        "<p>&nbsp;</p>"
        "<p><b>Copyright 2024 MarcSLM Technologies</b></p>"
        "<p>All rights reserved.</p>");

    if (statusBar()) statusBar()->showMessage("About displayed", 3000);
}

void MainWindow::onHelpCheckUpdates() {
    appendLog("Help -> Checking for updates...");
    if (statusBar()) statusBar()->showMessage("Checking for updates...", 3000);

    QMessageBox::information(this, "Check for Updates",
        "You are running the latest version.\n\n"
        "Version: 4.1.0\n"
        "No updates available.");

    appendLog("✓ Software is up to date");
}

// ============================================================================
// Live Machine Control Handlers (100% Preserved Behavior & Interlocks)
// ============================================================================

void MainWindow::on_InitOPC_clicked() {
    if (mOPCController->isInitialized()) {
        appendLog("OPC Server is already initialized");
        QMessageBox::information(this, "Info", "OPC Server is already running");
        return;
    }

    if (mOPCController->initialize()) {
        if (!mScannerController->isInitialized()) {
            appendLog("\n=== Auto-initializing Scanner for layer printing ===");
            on_InitScanner_clicked();

            if (mScannerController->isInitialized()) {
                appendLog("✓ Scanner auto-initialized successfully");
                appendLog("✓ System ready for layer-by-layer printing");
            } else {
                appendLog("⚠️ Scanner auto-initialization failed");
                appendLog("⚠️ Please manually click 'Initialize Scanner'");
                QMessageBox::warning(this, "Scanner Init Warning",
                    "Scanner auto-initialization failed.\n"
                    "Please click 'Initialize Scanner' button manually\n"
                    "before starting the printing process.");
            }
        } else {
            appendLog("✓ Scanner already initialized - ready for printing");
        }
    } else {
        QMessageBox::critical(this, "Initialization Failed",
            "Failed to initialize OPC Server.\n"
            "Please check that CoDeSys OPC Server is running.");
    }
}

void MainWindow::on_InitScanner_clicked() {
    if (mScannerController->isInitialized()) {
        appendLog("Scanner is already initialized");
        QMessageBox::information(this, "Info", "Scanner is already running");
        return;
    }

    appendLog("WARNING: Initializing Scanner on UI thread (manual test mode only)");
    appendLog("For production, Scanner will initialize in dedicated consumer thread");

    // Preserved verbatim from existing working tree
    if (0) {
        appendLog("✓ Scanner initialized (test mode)");
        appendLog("✓ Ready for manual diagnostics");
    } else {
        QMessageBox::critical(this, "Initialization Failed",
            "Failed to initialize RTC5 Scanner.\n"
            "Check that:\n"
            "- RTC5 card is installed\n"
            "- RTC5DLL.DLL is present\n"
            "- Correction files are in working directory");
    }
}

void MainWindow::on_StartUP_clicked() {
    if (!mOPCController->isInitialized()) {
        appendLog("WARNING: Initializing OPC on UI thread (manual test mode only)");
        appendLog("For production, OPC initializes in dedicated OPC worker thread");

        if (mOPCController->initialize()) {
            if (textEdit) appendLog("✓ OPC Server initialized (test mode)");
        } else {
            if (textEdit) appendLog("⚠️ OPC Server initialization failed");
            QMessageBox::warning(this, "OPC Init Warning",
                "OPC Server initialization failed.\n"
                "Please check the logs for more details.");
            return;
        }
    }

    if (!mOPCController->isInitialized()) {
        QMessageBox::warning(this, "Error", "OPC not initialized");
        return;
    }

    QMessageBox::StandardButton reply = QMessageBox::question(this,
        "Confirm Startup",
        "This will initialize the machine.\n\n"
        "Ensure:\n"
        "- Build chamber is clear\n"
        "- Powder reservoirs are filled\n"
        "- All safety covers are closed\n\n"
        "Proceed with startup?",
        QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        mOPCController->writeReleaseDriveStops();
        mOPCController->writeStartUp(true);
        appendLog("- Machine startup command sent to PLC");
    }
}

void MainWindow::on_Prep_Powder_Fill_clicked() {
    if (!mOPCController->isInitialized()) {
        if (mOPCController->initialize()) {
            if (textEdit) appendLog("✓ OPC Server initialized successfully");
        } else {
            if (textEdit) appendLog("⚠️ OPC Server initialization failed");
            QMessageBox::warning(this, "OPC Init Warning",
                "OPC Server initialization failed.\n"
                "Please check the logs for more details.");
        }
    }

    if (!mOPCController->isInitialized()) {
        QMessageBox::warning(this, "Error", "OPC not initialized");
        return;
    }

    const int MIN_DELTA = 10;
    const int MAX_DELTA = 300;
    const int MAX_LAYERS = 1000;

    int deltaSourceVal = static_cast<int>(round(deltaSource->value()));
    int deltaSinkVal = static_cast<int>(round(deltaSink->value()));
    int layersVal = static_cast<int>(round(noOfStacks->value()));

    if (deltaSourceVal < MIN_DELTA || deltaSourceVal > MAX_DELTA) {
        QMessageBox::critical(this, "Safety Error",
            QString("Delta Source must be between %1 and %2 microns").arg(MIN_DELTA).arg(MAX_DELTA));
        return;
    }

    if (deltaSinkVal < MIN_DELTA || deltaSinkVal > MAX_DELTA) {
        QMessageBox::critical(this, "Safety Error",
            QString("Delta Sink must be between %1 and %2 microns").arg(MIN_DELTA).arg(MAX_DELTA));
        return;
    }

    if (layersVal <= 0 || layersVal > MAX_LAYERS) {
        QMessageBox::critical(this, "Safety Error",
            QString("Layers must be between 1 and %1").arg(MAX_LAYERS));
        return;
    }

    QMessageBox::StandardButton reply = QMessageBox::question(this,
        "Confirm Operation",
        QString("Start powder fill with:\n"
            "Delta Source: %1 microns\n"
            "Delta Sink: %2 microns\n"
            "Layers: %3\n\n"
            "Continue?").arg(deltaSourceVal).arg(deltaSinkVal).arg(layersVal),
        QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        mOPCController->writePowderFillParameters(layersVal, deltaSourceVal, deltaSinkVal);
    }
}

void MainWindow::on_Lay_Surface_clicked() {
    appendLog("Lay Surface (test mode) Not Implemented");
}

void MainWindow::on_MakeBottomLayers_clicked() {
    // Preserved no-op stub for outgoing Bottom Layer Operation
}

void MainWindow::on_Restart_process_clicked() {
    if (mProcessController->isRunning()) {
        appendLog("ℹ Process already running");
    } else if (mOPCController->isInitialized()) {
        mProcessController->startProcess();
        appendLog("✓ Process monitoring restarted");
    } else {
        appendLog("✗ Cannot restart - OPC not initialized");
        QMessageBox::warning(this, "Warning", "Please initialize OPC first");
    }
}

void MainWindow::on_EmergencyStop_clicked() {
    if (m_simPlayback && m_simPlayback->state() == SimPlaybackController::State::Playing) {
        m_simPlayback->pause();
    }
    mProcessController->emergencyStop();

    appendLog("🚨 EMERGENCY STOP ACTIVATED!");
    QMessageBox::warning(this, "Emergency Stop",
        "All operations stopped!\n"
        "Check machine state before restarting.");

    if (statusBar()) {
        statusBar()->showMessage("EMERGENCY STOP ACTIVATED", 0);
    }
}

void MainWindow::on_RunScannerDiagnostics_clicked() {
    if (!mScannerController->isInitialized()) {
        QMessageBox::warning(this, "Scanner Not Ready",
            "Scanner is not initialized.\nPlease click 'Initialize Scanner' first.");
        appendLog("⚠️ Cannot run diagnostics - scanner not initialized");
        return;
    }

    mScannerController->runDiagnostics();

    QMessageBox::information(this, "Scanner Diagnostics",
        "Diagnostics completed.\nCheck system log for detailed results.");
}

// ============================================================================
// Live Controller Signal Handlers
// ============================================================================

void MainWindow::onOPCDataUpdated(const OPCServerManagerUA::OPCData& data) {
    updateDisplaysFromOPCData(data);
}

void MainWindow::onOPCConnectionLost() {
    appendLog("⚠️ WARNING: OPC UA Connection Lost!");
    QMessageBox::warning(this, "Connection Lost",
        "OPC UA Server connection has been lost.\n"
        "Please check the connection and restart if necessary.");
}

void MainWindow::onScannerLayerCompleted(int layerNumber) {
    appendLog(QString("✓ Scanner completed layer %1").arg(layerNumber));
}

void MainWindow::onProcessStateChanged(int state) {
    const auto procState = static_cast<ProcessController::ProcessState>(state);

    // If a live hardware process starts, pause any running 3D simulation so zero CPU/GPU contention occurs
    if (procState == ProcessController::Starting || procState == ProcessController::Running) {
        if (m_simPlayback && m_simPlayback->state() == SimPlaybackController::State::Playing) {
            m_simPlayback->pause();
        }
    }

    switch (procState) {
        case ProcessController::Starting:
            if (actionStart) actionStart->setEnabled(false);
            if (Test_Slm_process) Test_Slm_process->setEnabled(false);
            if (actionPause) {
                actionPause->setText("Pause");
                actionPause->setEnabled(false);
            }
            if (actionResume) actionResume->setEnabled(false);
            break;

        case ProcessController::Running:
            if (actionStart) actionStart->setEnabled(false);
            if (Test_Slm_process) Test_Slm_process->setEnabled(false);
            if (actionPause) {
                actionPause->setText("Pause");
                actionPause->setEnabled(mProcessController && !mProcessController->isScannerTestActive());
            }
            if (actionResume) {
                actionResume->setText("Resume");
                actionResume->setEnabled(false);
            }
            break;

        case ProcessController::Pausing:
            if (actionStart) actionStart->setEnabled(false);
            if (Test_Slm_process) Test_Slm_process->setEnabled(false);
            if (actionPause) {
                actionPause->setText("Pausing...");
                actionPause->setEnabled(false);
            }
            if (actionResume) actionResume->setEnabled(false);
            break;

        case ProcessController::Paused: {
            if (actionStart) actionStart->setEnabled(false);
            if (Test_Slm_process) Test_Slm_process->setEnabled(false);
            if (actionPause) {
                actionPause->setText("Pause");
                actionPause->setEnabled(false);
            }
            if (actionResume) {
                const int nextLayer = mProcessController ? mProcessController->resumeLayerNumber() : 0;
                if (nextLayer > 0) {
                    actionResume->setText(QString("Resume (L%1)").arg(nextLayer));
                } else {
                    actionResume->setText("Resume");
                }
                actionResume->setEnabled(true);
            }
            break;
        }

        case ProcessController::Idle:
        case ProcessController::Stopping:
        case ProcessController::EmergencyStopped:
        default:
            if (actionStart) actionStart->setEnabled(procState != ProcessController::Stopping);
            if (Test_Slm_process) Test_Slm_process->setEnabled(procState != ProcessController::Stopping);
            if (actionPause) {
                actionPause->setText("Pause");
                actionPause->setEnabled(false);
            }
            if (actionResume) {
                actionResume->setText("Resume");
                actionResume->setEnabled(false);
            }
            break;
    }

    updateSimulationControls();
}

void MainWindow::updateDisplaysFromOPCData(const OPCServerManagerUA::OPCData& data) {
    if (sourceCylPos) sourceCylPos->display(data.sourceCylPosition);
    if (sinkCylPos) sinkCylPos->display(data.sinkCylPosition);
    if (g_sourceCylPos) g_sourceCylPos->display(data.g_sourceCylPosition);
    if (g_sinkCylPos) g_sinkCylPos->display(data.g_sinkCylPosition);
    if (stacksLeft) stacksLeft->display(data.stacksLeft);
    if (Ready2Powder) Ready2Powder->display(data.ready2Powder);
    if (StartUpDone) StartUpDone->display(data.startUpDone);
    if (PowderSurfaceDone_2) PowderSurfaceDone_2->display(data.powderSurfaceDone);
}

void MainWindow::onRunInitialize() {
    appendLog("Run -> Initialize System");

    if (!mOPCController->isInitialized()) {
        on_InitOPC_clicked();
    }
    if (!mScannerController->isInitialized()) {
        on_InitScanner_clicked();
    }
    if (statusBar()) {
        statusBar()->showMessage("System initialization complete", 3000);
    }
}

void MainWindow::onRunStart() {
    appendLog("Run -> Start Process");
    onStartScanProcess_clicked();
}

void MainWindow::onRunPause() {
    appendLog("Run -> Pause");

    if (mProcessController && mProcessController->isRunning()) {
        mProcessController->pauseProcess();
        if (statusBar()) {
            statusBar()->showMessage("Pause requested - completing active layer before holding...", 0);
        }
    } else if (mProcessController && mProcessController->isPausing()) {
        appendLog("ℹ Pause already requested - finishing active layer...");
    } else if (mProcessController && mProcessController->isPaused()) {
        appendLog("ℹ Process is already paused. Use 'Process -> Resume' to continue.");
    } else {
        appendLog("ℹ No active process to pause");
        if (statusBar()) statusBar()->showMessage("No active process", 3000);
    }
}

void MainWindow::onRunResume() {
    appendLog("Run -> Resume Process");

    if (mProcessController && mProcessController->isPaused()) {
        const int nextLayer = mProcessController->resumeLayerNumber();
        mProcessController->resumeProcess();
        if (statusBar()) {
            if (nextLayer > 0) {
                statusBar()->showMessage(QString("Resumed process from layer %1").arg(nextLayer), 5000);
            } else {
                statusBar()->showMessage("Process resumed", 5000);
            }
        }
    } else {
        appendLog("ℹ No paused process to resume");
        if (statusBar()) statusBar()->showMessage("No paused process to resume", 3000);
    }
}

void MainWindow::onRunStop() {
    QMessageBox::StandardButton reply = QMessageBox::question(this,
        "Stop Process",
        "Stop the current process and release all acquired threads, OPC, and Scanner resources?\n\n"
        "This will halt all active operations cleanly.",
        QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        mProcessController->stopProcess();
        appendLog("Run -> Stop - Process stopped and resources released");
        if (statusBar()) statusBar()->showMessage("Process stopped and resources released", 5000);
    }
}

void MainWindow::onRunEmergencyStop() {
    on_EmergencyStop_clicked();
}

// ============================================================================
// Project Management Handlers
// ============================================================================

void MainWindow::onProjectOpen() {
    if (!mProjectManager) {
        mProjectManager = new ProjectManager(this);
    }

    if (mProjectManager->openProjectInteractive()) {
        if (textEdit) appendLog("✓ Project opened successfully");
        if (statusBar()) statusBar()->showMessage("Project opened", 3000);
    } else {
        if (textEdit) appendLog("✗ Project open canceled or failed");
        if (statusBar()) statusBar()->showMessage("Project open canceled/failed", 3000);
    }
}

void MainWindow::onProjectAttachMarc() {
    if (!mProjectManager || !mProjectManager->hasProject()) {
        QMessageBox::warning(this, "No Project",
            "Please open or create a project first before attaching files.");
        return;
    }

    if (mProjectManager->attachMarcInteractive()) {
        if (textEdit) appendLog("✓ MARC file attached successfully");
        if (statusBar()) statusBar()->showMessage("MARC file attached", 3000);
    } else {
        if (textEdit) appendLog("✗ MARC file attachment canceled or failed");
    }
}

void MainWindow::onProjectAttachJson() {
    if (!mProjectManager || !mProjectManager->hasProject()) {
        QMessageBox::warning(this, "No Project",
            "Please open or create a project first before attaching files.");
        return;
    }

    if (mProjectManager->attachJsonInteractive()) {
        if (textEdit) appendLog("✓ JSON config attached successfully");
        if (statusBar()) statusBar()->showMessage("JSON config attached", 3000);
    } else {
        if (textEdit) appendLog("✗ JSON config attachment canceled or failed");
    }
}

void MainWindow::updateProjectExplorer() {
    if (!projectTree || !mProjectManager || !mProjectManager->hasProject()) {
        return;
    }

    projectTree->clear();
    MarcProject* project = mProjectManager->currentProject();
    if (!project) return;

    auto* rootItem = new QTreeWidgetItem(projectTree);
    rootItem->setText(0, project->name());
    rootItem->setExpanded(true);

    auto* buildItem = new QTreeWidgetItem(rootItem);
    buildItem->setText(0, "Build");
    buildItem->setText(1, project->buildFilePath());
    buildItem->setToolTip(1, project->buildFilePath());

    auto* marcItem = new QTreeWidgetItem(rootItem);
    marcItem->setText(0, "MARC");
    QString marcPath = project->marcFilePath();
    if (marcPath.isEmpty()) {
        marcItem->setText(1, "(not attached)");
        marcItem->setForeground(1, QBrush(QColor("#B45309")));
    } else {
        marcItem->setText(1, marcPath);
        marcItem->setToolTip(1, marcPath);
        marcItem->setForeground(1, QBrush(QColor("#15803D")));
    }

    auto* jsonItem = new QTreeWidgetItem(rootItem);
    jsonItem->setText(0, "JSON");
    QString jsonPath = project->jsonFilePath();
    if (jsonPath.isEmpty()) {
        jsonItem->setText(1, "(not attached)");
        jsonItem->setForeground(1, QBrush(QColor("#B45309")));
    } else {
        jsonItem->setText(1, jsonPath);
        jsonItem->setToolTip(1, jsonPath);
        jsonItem->setForeground(1, QBrush(QColor("#15803D")));
    }

    const BuildStatistics& stats = project->statistics();
    if (stats.totalLayers > 0) {
        auto* statsItem = new QTreeWidgetItem(rootItem);
        statsItem->setText(0, "Statistics");

        auto* layersItem = new QTreeWidgetItem(statsItem);
        layersItem->setText(0, "Total Layers");
        layersItem->setText(1, QString::number(stats.totalLayers));

        auto* statusItem = new QTreeWidgetItem(statsItem);
        statusItem->setText(0, "Status");
        statusItem->setText(1, stats.status);

        if (stats.layersCompleted > 0) {
            auto* completedItem = new QTreeWidgetItem(statsItem);
            completedItem->setText(0, "Completed");
            completedItem->setText(1, QString("%1/%2")
                .arg(stats.layersCompleted).arg(stats.totalLayers));
        }
    }

    projectTree->resizeColumnToContents(0);
    projectTree->resizeColumnToContents(1);
}

// ============================================================================
// ScanStreamingManager Signal Handlers (Live SLM Process Only - Point 2)
// ============================================================================
void MainWindow::onScanProcessStatusMessage(const QString& msg) {
    appendLog(msg);
}

void MainWindow::onScanProcessProgress(size_t processed, size_t total) {
    if (buildProgressBar && total > 0) {
        const int pct = static_cast<int>((processed * 100) / total);
        buildProgressBar->setValue(pct);
    }
}

void MainWindow::onLayerInfoUpdated(uint32_t layerNumber, uint32_t totalLayers, float layerHeightMm, float layerThicknessMm) {
    const int thicknessUm = static_cast<int>(std::lround(layerThicknessMm * 1000.0f));
    if (currentLayerLabel) {
        currentLayerLabel->setText(QString("Active Layer: %1 / %2")
            .arg(layerNumber + 1)
            .arg(totalLayers));
    }
    if (layerHeightDisplay) {
        layerHeightDisplay->display(QString::number(layerHeightMm, 'f', 3));
    }
    if (layerThicknessDisplay) {
        layerThicknessDisplay->display(thicknessUm);
    }
    if (layerThicknessMmLabel) {
        layerThicknessMmLabel->setText(QString("(%1 mm)").arg(QString::number(layerThicknessMm, 'f', 3)));
    }
    if (buildProgressBar && totalLayers > 0) {
        const int pct = static_cast<int>(((layerNumber + 1) * 100) / totalLayers);
        buildProgressBar->setValue(pct);
    }
}

void MainWindow::onScanProcessFinished() {
    appendLog("✓✓✓ Streaming process finished successfully!");
    if (buildProgressBar) buildProgressBar->setValue(100);
    if (statusBar()) statusBar()->showMessage("Streaming complete", 3000);
}

void MainWindow::onScanProcessError(const QString& err) {
    appendLog(QString("✗✗✗ Streaming error: %1").arg(err));
    if (statusBar()) statusBar()->showMessage("Streaming error", 3000);
    QMessageBox::critical(this, "Process Error", err);
}

// ============================================================================
// Dual Live SLM Process Mode Handlers (100% Preserved Verbatim)
// ============================================================================

void MainWindow::onTestSLMProcess_clicked() {
    if (mProcessController && mProcessController->isActive()) {
        QMessageBox::information(this, "Process Active",
            "Another process is currently running or paused.\n"
            "Please wait for it to finish or stop it before starting Scanner Test.");
        return;
    }

    QDialog paramDialog(this);
    paramDialog.setWindowTitle("Scanner Test (Fiber Laser Pilot Mode)");
    paramDialog.setMinimumWidth(520);

    QVBoxLayout mainLayout(&paramDialog);
    mainLayout.setSpacing(12);
    mainLayout.setContentsMargins(16, 16, 16, 16);

    QLabel* titleLabel = new QLabel("<b>Configure RTC5 Fiber-Laser Pilot Scanner Test</b>", &paramDialog);
    titleLabel->setStyleSheet("QLabel { color: #0F172A; font-size: 11pt; }");
    mainLayout.addWidget(titleLabel);

    QLabel* modeLabel = new QLabel("Mode: Pilot Square Marking - Scanner Only (No OPC, 0 W IR Laser Power)", &paramDialog);
    modeLabel->setStyleSheet("QLabel { color: #1D4ED8; font-weight: bold; }");
    mainLayout.addWidget(modeLabel);

    QGridLayout formGrid;
    formGrid.setHorizontalSpacing(12);
    formGrid.setVerticalSpacing(10);

    formGrid.addWidget(new QLabel("Number of Squares (Passes):", &paramDialog), 0, 0);
    QSpinBox* countSpinBox = new QSpinBox(&paramDialog);
    countSpinBox->setRange(1, 100);
    countSpinBox->setValue(5);
    countSpinBox->setMinimumHeight(32);
    countSpinBox->setMinimumWidth(160);
    formGrid.addWidget(countSpinBox, 0, 1);

    formGrid.addWidget(new QLabel("Square Size (Build Plate):", &paramDialog), 1, 0);
    QDoubleSpinBox* sizeSpinBox = new QDoubleSpinBox(&paramDialog);
    sizeSpinBox->setRange(5.0, 120.0);
    sizeSpinBox->setValue(30.0);
    sizeSpinBox->setDecimals(1);
    sizeSpinBox->setSingleStep(5.0);
    sizeSpinBox->setSuffix(" mm");
    sizeSpinBox->setMinimumHeight(32);
    sizeSpinBox->setMinimumWidth(160);
    formGrid.addWidget(sizeSpinBox, 1, 1);

    formGrid.addWidget(new QLabel("Pilot Mark Speed (Low Speed):", &paramDialog), 2, 0);
    QDoubleSpinBox* speedSpinBox = new QDoubleSpinBox(&paramDialog);
    speedSpinBox->setRange(5.0, 300.0);
    speedSpinBox->setValue(25.0);
    speedSpinBox->setDecimals(1);
    speedSpinBox->setSingleStep(5.0);
    speedSpinBox->setSuffix(" mm/s");
    speedSpinBox->setToolTip("Physical speed on build plate (30 mm square @ 25 mm/s = 4.8 s per pass)");
    speedSpinBox->setMinimumHeight(32);
    speedSpinBox->setMinimumWidth(160);
    formGrid.addWidget(speedSpinBox, 2, 1);

    formGrid.addWidget(new QLabel("Red Pilot / Guide Beam Pin:", &paramDialog), 3, 0);
    QComboBox* pilotPinCombo = new QComboBox(&paramDialog);
    pilotPinCombo->setMinimumHeight(32);
    pilotPinCombo->addItem("Laser Connector PinOut 1+2 ON (Gate OFF, 0 W)",
                           static_cast<int>(ScannerController::PilotBeamMode::LaserPinOut1_2_GateOff));
    pilotPinCombo->addItem("External Guide Beam (Keep Gate OFF / Unblanked, 0 W)",
                           static_cast<int>(ScannerController::PilotBeamMode::GateOff_ExternalGuide));
    pilotPinCombo->addItem("Laser Connector PinOut 1 ON (Gate OFF, 0 W)",
                           static_cast<int>(ScannerController::PilotBeamMode::LaserPinOut1_GateOff));
    pilotPinCombo->addItem("Laser Connector PinOut 2 ON (Gate OFF, 0 W)",
                           static_cast<int>(ScannerController::PilotBeamMode::LaserPinOut2_GateOff));
    pilotPinCombo->addItem("16-Bit Digital I/O Out 0+1 ON (Gate OFF, 0 W)",
                           static_cast<int>(ScannerController::PilotBeamMode::DigitalIO_Bit0_1));
    pilotPinCombo->addItem("Emission Gate ON at 0 W Power (enable_laser + DA1=0)",
                           static_cast<int>(ScannerController::PilotBeamMode::GateOn_ZeroPower));
    formGrid.addWidget(pilotPinCombo, 3, 1);

    formGrid.addWidget(new QLabel("RTC5 Fiber Laser Mode:", &paramDialog), 4, 0);
    QComboBox* laserModeCombo = new QComboBox(&paramDialog);
    laserModeCombo->setMinimumHeight(32);
    laserModeCombo->addItem("Mode 1 - YAG 1 / Pulsed Fiber (Default)", 1U);
    laserModeCombo->addItem("Mode 4 - Fiber / CW Laser Mode 4", 4U);
    laserModeCombo->addItem("Mode 6 - Fiber Laser Mode 6", 6U);
    formGrid.addWidget(laserModeCombo, 4, 1);

    formGrid.addWidget(new QLabel("Laser Signal Polarity:", &paramDialog), 5, 0);
    QComboBox* polarityCombo = new QComboBox(&paramDialog);
    polarityCombo->setMinimumHeight(32);
    polarityCombo->addItem("0x18 - Active-LOW (LASER1/2 Low-Active)", 0x18U);
    polarityCombo->addItem("0x00 - Active-HIGH (LASER1/2 High-Active)", 0x00U);
    formGrid.addWidget(polarityCombo, 5, 1);

    mainLayout.addLayout(&formGrid);

    QLabel* infoLabel = new QLabel(
        "<b>RTC5 Fiber-Laser Diagnostics & Safety:</b><br>"
        "• Acquires <b>only</b> RTC5 Card 1 (zero OPC connection used or touched)<br>"
        "• Main IR power locked to <b>0 W</b> (`DA1=0`, `write_da_x_list(1,0)`)<br>"
        "• Logs <b>Head A Status</b> (`PowerOK`, `TempOK`, `PosAckX/Y`) and <b>Galvo X/Y Waveform</b><br>"
        "  in the System Log to verify physical galvo travel on every pass<br>"
        "• Resets all pilot pins and releases RTC5 DLL when finished",
        &paramDialog
    );
    infoLabel->setStyleSheet(
        "QLabel { background-color: #E2E8F0; color: #1E293B; padding: 10px; "
        "border: 1px solid #CBD5E1; border-radius: 6px; }"
    );
    mainLayout.addWidget(infoLabel);

    QHBoxLayout buttonLayout;
    buttonLayout.addStretch();

    QPushButton* startBtn = new QPushButton("Start Scanner Test", &paramDialog);
    startBtn->setDefault(true);
    startBtn->setMinimumHeight(36);
    startBtn->setMinimumWidth(160);
    startBtn->setStyleSheet(
        "QPushButton { background-color: #15803D; color: #FFFFFF; font-weight: bold; "
        "border: 1px solid #166534; border-radius: 5px; padding: 6px 14px; }"
        "QPushButton:hover { background-color: #16A34A; }"
    );
    buttonLayout.addWidget(startBtn);

    QPushButton* cancelBtn = new QPushButton("Cancel", &paramDialog);
    cancelBtn->setMinimumHeight(36);
    cancelBtn->setMinimumWidth(100);
    buttonLayout.addWidget(cancelBtn);

    connect(startBtn, &QPushButton::clicked, &paramDialog, &QDialog::accept);
    connect(cancelBtn, &QPushButton::clicked, &paramDialog, &QDialog::reject);

    mainLayout.addSpacing(6);
    mainLayout.addLayout(&buttonLayout);

    if (paramDialog.exec() == QDialog::Accepted) {
        const int repeatCount          = countSpinBox->value();
        const double squareSizeMm      = sizeSpinBox->value();
        const double markSpeedMmPerSec = speedSpinBox->value();
        const int pilotMode            = pilotPinCombo->currentData().toInt();
        const unsigned int laserMode   = laserModeCombo->currentData().toUInt();
        const unsigned int laserCtrl   = polarityCombo->currentData().toUInt();

        if (buildProgressBar) buildProgressBar->setValue(0);
        if (currentLayerLabel) {
            currentLayerLabel->setText(
                QString("Scanner Test: Square 0 / %1 (Pilot Mode)").arg(repeatCount));
        }

        if (mProcessController) {
            mProcessController->startScannerTest(
                repeatCount, squareSizeMm, markSpeedMmPerSec, pilotMode, laserMode, laserCtrl);
        }
    }
}

void MainWindow::onStartScanProcess_clicked() {
    appendLog("Run -> Start Process");

    QString marcPath;
    if (mProjectManager && mProjectManager->hasProject()) {
        marcPath = mProjectManager->marcAbsolutePath();
        if (!marcPath.isEmpty()) {
            appendLog(QString("- Using MARC from project: %1").arg(marcPath));
        }
    }

    if (marcPath.isEmpty()) {
        marcPath = QFileDialog::getOpenFileName(this,
            "Select MARC File for Scanning", "",
            "MARC Files (*.marc);;All Files (*)");

        if (marcPath.isEmpty()) {
            appendLog("- MARC file selection cancelled");
            return;
        }
    }

    QString jsonPath;
    if (mProjectManager && mProjectManager->hasProject()) {
        jsonPath = mProjectManager->jsonAbsolutePath();
        if (!jsonPath.isEmpty()) {
            appendLog(QString("- Using JSON config from project: %1").arg(jsonPath));
        }
    }

    if (jsonPath.isEmpty()) {
        jsonPath = QFileDialog::getOpenFileName(this,
            "Select JSON Configuration File", "",
            "JSON Configuration Files (*.json);;All Files (*)");

        if (jsonPath.isEmpty()) {
            appendLog("- JSON configuration file selection cancelled");
            return;
        }
    }

    QFileInfo jsonFileInfo(jsonPath);
    if (!jsonFileInfo.exists() || !jsonFileInfo.isFile()) {
        QMessageBox::critical(this, "Invalid Configuration File",
            QString("JSON configuration file does not exist:\n%1").arg(jsonPath));
        appendLog(QString("✗ Invalid JSON configuration file: %1").arg(jsonPath));
        return;
    }

    QMessageBox::StandardButton reply = QMessageBox::question(this,
        "Start Production SLM Process",
        QString("Start production SLM process with:\n\n"
            "MARC File: %1\n"
            "JSON Config: %2\n\n"
            "This will:\n"
            " - Initialize OPC in dedicated OPC thread\n"
            " - Initialize Scanner in dedicated Scanner thread\n"
            " - Load scan parameters from JSON configuration\n"
            " - Stream layers from MARC file\n"
            " - Synchronize with OPC for layer creation\n"
            " - Execute RTC5 scanning with parameter switching\n\n"
            "Proceed?")
            .arg(QFileInfo(marcPath).fileName())
            .arg(QFileInfo(jsonPath).fileName()),
        QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        appendLog("- Starting production SLM process...");
        appendLog("- Layer thickness mode: Dynamic per-layer thickness from *.marc file");
        appendLog("- OPC will initialize in OPC worker thread");
        appendLog("- Scanner will initialize in scanner consumer thread");

        if (mProcessController) {
            mProcessController->startProductionSLMProcess(marcPath, jsonPath);
        } else {
            appendLog("ERROR: ProcessController not available");
            QMessageBox::critical(this, "Internal Error",
                "ProcessController is not initialized. Cannot start process.");
        }
    }
}

// ============================================================================
// .marc v2 3D Laser-Melting Simulation Handlers (Hardware-Bypassed)
// ============================================================================

void MainWindow::onSimulationToggleToggled(bool checked) {
    if (m_ribbonBar) {
        m_ribbonBar->setSimulationModeActive(checked);
    }
    if (checked) {
        appendLog("SIMULATION MODE enabled - Scanner & OPC UA completely bypassed.");
    } else {
        if (m_simPlayback && m_simPlayback->state() == SimPlaybackController::State::Playing) {
            m_simPlayback->pause();
        }
        if (mSimulationManager) {
            mSimulationManager->stop();
        }
        appendLog("Simulation Mode disabled.");
    }
    updateSimulationControls();
}

void MainWindow::onSimLoadClicked() {
    if (mProcessController && mProcessController->isActive()) {
        QMessageBox::warning(this, "Live Process Active",
            "Cannot load a 3D simulation while a live machine process is active.");
        return;
    }

    QString startDir;
    if (mProjectManager && mProjectManager->hasProject()) {
        startDir = QFileInfo(mProjectManager->marcAbsolutePath()).absolutePath();
    }
    const QString marcPath = QFileDialog::getOpenFileName(
        this, "Open .marc v2 Build File for 3D Simulation", startDir,
        "MARC v2 Slice Files (*.marc);;All Files (*)");
    if (marcPath.isEmpty()) return;

    if (simulationModeToggle && !simulationModeToggle->isChecked()) {
        simulationModeToggle->setChecked(true);
    }
    if (m_ribbonBar) {
        m_ribbonBar->setCurrentTab(m_tabSimulationIdx);
    }
    if (m_simPlayback) {
        m_simPlayback->loadFile(marcPath);
    }
}

void MainWindow::onSimRunClicked() {
    if (mProcessController && mProcessController->isActive()) return;
    if (!m_simPlayback || !m_simPlayback->hasLoadedJob()) return;
    if (simulationModeToggle && !simulationModeToggle->isChecked()) {
        simulationModeToggle->setChecked(true);
    }
    m_simPlayback->play();
}

void MainWindow::onSimPauseClicked() {
    if (m_simPlayback) m_simPlayback->pause();
}

void MainWindow::onSimStepClicked() {
    if (mProcessController && mProcessController->isActive()) return;
    if (m_simPlayback) m_simPlayback->stepNextLayer();
}

void MainWindow::onSimStepBlockClicked() {
    if (mProcessController && mProcessController->isActive()) return;
    if (m_simPlayback) m_simPlayback->stepNextBlock();
}

void MainWindow::onSimStopClicked() {
    if (m_simPlayback) m_simPlayback->stopAndReset();
}

void MainWindow::onSimSvgClicked() {
    if (mProcessController && mProcessController->isActive()) return;

    QString marcPath;
    if (m_simPlayback && m_simPlayback->hasLoadedJob()) {
        marcPath = m_simPlayback->jobInfo().filePath;
    } else if (mProjectManager && mProjectManager->hasProject()) {
        marcPath = mProjectManager->marcAbsolutePath();
    }
    if (marcPath.isEmpty()) {
        marcPath = QFileDialog::getOpenFileName(this, "Select .marc v2 File", "",
            "MARC Files (*.marc);;All Files (*)");
    }
    if (marcPath.isEmpty()) return;

    const QString outDir = QFileDialog::getExistingDirectory(this, "Select SVG Output Directory");
    if (outDir.isEmpty()) return;
    if (mSimulationManager) {
        mSimulationManager->generateSvgs(marcPath, outDir);
    }
}

void MainWindow::onSimSpeedPresetChanged(int index) {
    if (!simSpeedPresetCombo || index < 0) return;
    const double mult = simSpeedPresetCombo->itemData(index).toDouble();
    if (mult > 0.0) {
        if (simCustomSpeedSpin) {
            const QSignalBlocker block(simCustomSpeedSpin);
            simCustomSpeedSpin->setValue(mult);
        }
        if (m_simPlayback) {
            m_simPlayback->setSpeedMultiplier(mult);
        }
    }
}

void MainWindow::onSimCustomMultiplierChanged(double value) {
    if (value <= 0.0) return;
    if (m_simPlayback) {
        m_simPlayback->setSpeedMultiplier(value);
    }
    if (simSpeedPresetCombo) {
        const QSignalBlocker block(simSpeedPresetCombo);
        int matchIdx = -1;
        for (int i = 0; i < simSpeedPresetCombo->count(); ++i) {
            if (std::abs(simSpeedPresetCombo->itemData(i).toDouble() - value) < 0.05) {
                matchIdx = i;
                break;
            }
        }
        if (matchIdx >= 0) {
            simSpeedPresetCombo->setCurrentIndex(matchIdx);
        }
    }
}

void MainWindow::onSimVerbosityChanged(int index) {
    if (!m_simPlayback || !simVerbosityCombo || index < 0) return;
    const int val = simVerbosityCombo->itemData(index).toInt();
    m_simPlayback->setVerbosity(val == 1
        ? SimPlaybackController::Verbosity::PerBlockDetail
        : SimPlaybackController::Verbosity::LayerSummary);
}

void MainWindow::onSimGrowthModeToggled(bool shadedStrata) {
    if (m_simViewport) {
        m_simViewport->setGrowthRenderMode(shadedStrata
            ? SimViewport3D::GrowthRenderMode::ShadedStrata
            : SimViewport3D::GrowthRenderMode::PerimeterWireframe);
    }
    if (viewShadedStrataBtn) {
        viewShadedStrataBtn->setText(shadedStrata ? "Shaded\nStrata" : "Perimeter\nWireframe");
    }
}

void MainWindow::onScrubSliderMoved(int value) {
    if (!m_simPlayback || !m_simPlayback->hasLoadedJob()) return;
    if (m_simPlayback->state() == SimPlaybackController::State::Playing) {
        m_simPlayback->pause();
    }
    const uint32_t total = m_simPlayback->jobInfo().totalLayers;
    if (m_scrubLayerReadout) {
        m_scrubLayerReadout->setText(QString("Seeking -> Layer %1 / %2")
                                         .arg(value + 1)
                                         .arg(total));
    }
    m_pendingScrubLayer = value;
    m_scrubDebounceTimer.start();
}

void MainWindow::onScrubSliderReleased() {
    if (m_pendingScrubLayer >= 0) {
        m_scrubDebounceTimer.stop();
        onDebouncedScrubSeek();
    }
}

void MainWindow::onDebouncedScrubSeek() {
    if (m_pendingScrubLayer < 0 || !m_simPlayback) return;
    const uint32_t target = static_cast<uint32_t>(m_pendingScrubLayer);
    m_pendingScrubLayer = -1;
    m_simPlayback->seekToLayer(target);
}

void MainWindow::onSimStateChanged(int /*state*/) {
    updateSimulationControls();
}

void MainWindow::onSimLoadProgress(int percent) {
    if (loadVerifyProgress) loadVerifyProgress->setValue(percent);
}

void MainWindow::onSimJobLoaded(const sim::SimJobInfo& info) {
    if (m_simViewport) {
        m_simViewport->setBuildPlateConfig(info.bedWidthMm, info.bedDepthMm, info.gasFlowAngleDeg);
    }
    if (m_telemetryHud) {
        m_telemetryHud->setJobInfo(info);
    }
    if (m_layerScrubSlider) {
        const QSignalBlocker block(m_layerScrubSlider);
        m_layerScrubSlider->setRange(0, info.totalLayers > 0 ? static_cast<int>(info.totalLayers - 1) : 0);
        m_layerScrubSlider->setValue(0);
    }
    updateSimulationControls();
}

void MainWindow::onSimActiveLayerChanged(std::shared_ptr<const sim::CompiledLayerPlayback> layer) {
    if (!layer) return;
    if (m_simViewport) {
        m_simViewport->setActiveLayer(layer);
    }
    if (m_thermalLegend) {
        m_thermalLegend->updateLayerSegmentCounts(layer->segmentVectorCounts);
    }
}

void MainWindow::onSimLayerProgress(int current, int total, float zMm) {
    if (m_layerScrubSlider && m_pendingScrubLayer < 0) {
        const QSignalBlocker block(m_layerScrubSlider);
        m_layerScrubSlider->setValue(current);
    }
    if (m_scrubLayerReadout) {
        m_scrubLayerReadout->setText(
            QString("Layer %1 / %2  (Z = %3 mm)")
                .arg(current + 1)
                .arg(total)
                .arg(static_cast<double>(zMm), 0, 'f', 3));
    }
    if (statusBar()) {
        statusBar()->showMessage(
            QString("3D Simulation: Layer %1 / %2 (Z = %3 mm)")
                .arg(current + 1)
                .arg(total)
                .arg(static_cast<double>(zMm), 0, 'f', 3),
            0);
    }
}

void MainWindow::onSimFinished(bool success, const QString& summary) {
    if (statusBar()) statusBar()->showMessage(summary, 5000);
    if (loadVerifyProgress && success) loadVerifyProgress->setValue(100);
    updateSimulationControls();
}

void MainWindow::onStructuredLinesReady(const QStringList& lines) {
    for (const QString& line : lines) {
        appendLog(line);
    }
}

void MainWindow::updateSimulationControls() {
    const bool liveActive = mProcessController && mProcessController->isActive();
    const bool simEnabled = simulationModeToggle && simulationModeToggle->isChecked();
    const bool hasJob = m_simPlayback && m_simPlayback->hasLoadedJob();
    const auto st = m_simPlayback ? m_simPlayback->state() : SimPlaybackController::State::Idle;
    const bool isPlaying = (st == SimPlaybackController::State::Playing);
    const bool isBusyLoading = (st == SimPlaybackController::State::Loading ||
                                st == SimPlaybackController::State::Verifying ||
                                st == SimPlaybackController::State::Seeking);

    if (simulationModeToggle) simulationModeToggle->setEnabled(!isPlaying && !isBusyLoading && !liveActive);
    if (simLoadBtn) simLoadBtn->setEnabled(!liveActive && !isBusyLoading);
    if (simQuickLoadBtn) simQuickLoadBtn->setEnabled(!liveActive && !isBusyLoading);
    if (simSvgBtn) simSvgBtn->setEnabled(!liveActive);

    if (simRunBtn) simRunBtn->setEnabled(simEnabled && hasJob && !isPlaying && !isBusyLoading && !liveActive);
    if (simPauseBtn) simPauseBtn->setEnabled(simEnabled && hasJob && isPlaying);
    if (simStepBtn) simStepBtn->setEnabled(simEnabled && hasJob && !isPlaying && !isBusyLoading && !liveActive);
    if (simStepBlockBtn) simStepBlockBtn->setEnabled(simEnabled && hasJob && !isPlaying && !isBusyLoading && !liveActive);
    if (simStopBtn) simStopBtn->setEnabled(simEnabled && hasJob && !isBusyLoading && !liveActive);
    if (m_layerScrubSlider) m_layerScrubSlider->setEnabled(simEnabled && hasJob && !isBusyLoading && !liveActive);

    if (m_timelinePlayPauseBtn) {
        m_timelinePlayPauseBtn->setEnabled(simEnabled && hasJob && !isBusyLoading && !liveActive);
        m_timelinePlayPauseBtn->setText(isPlaying ? "Pause" : "Play");
        m_timelinePlayPauseBtn->setIcon(RibbonIcons::icon(
            isPlaying ? RibbonIconId::SimPause : RibbonIconId::SimPlay, 16));
    }
}
