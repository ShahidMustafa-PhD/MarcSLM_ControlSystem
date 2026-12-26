#include "processcontroller.h"
#include "logformatter.h"
#include "opccontroller.h"
#include "scannercontroller.h"
#include "scanstreamingmanager.h"
#include "controllers/slm_worker_manager.h"
#include "opcserver/opcserverua.h"
#include <QTextEdit>
#include <QDebug>

ProcessController::ProcessController(OPCController* opcCtrl,
                                     ScannerController* scanCtrl,
                                     QTextEdit* logWidget,
                                     ScanStreamingManager* scanMgr,
                                     QObject* parent)
    : QObject(parent)
    , mOPCController(opcCtrl)
    , mScannerController(scanCtrl)
    , mScanManager(scanMgr)
    , mSLMWorkerManager(nullptr)  // NEW: lazy initialized in startProductionSLMProcess
    , mLogWidget(logWidget)
    , mState(Idle)
    , mPollingInterval(500)  // 500ms default
    , mPreviousPowderSurfaceDone(false)
    , mCurrentLayerNumber(0)
{
    // Connect OPC data updates
    connect(mOPCController, &OPCController::dataUpdated,
            this, &ProcessController::onOPCDataUpdated);
    
    // Connect scanner layer completion & isolated pilot test completion
    if (mScannerController) {
        connect(mScannerController, &ScannerController::layerCompleted,
                this, &ProcessController::onScannerLayerCompleted);
        connect(mScannerController, &ScannerController::pilotTestFinished,
                this, &ProcessController::onScannerTestFinished,
                Qt::QueuedConnection);
    }
    
    // Setup timer
    mTimer.setInterval(mPollingInterval);
    connect(&mTimer, &QTimer::timeout, this, &ProcessController::onTimerTick);
}

ProcessController::~ProcessController() {
    if (mTimer.isActive()) {
        mTimer.stop();
    }
    // mSLMWorkerManager destroyed automatically (unique_ptr)
}

void ProcessController::log(const QString& message) {
    if (mLogWidget) {
        LogFormatter::append(mLogWidget, message);
    }
    emit statusMessage(message);
}

void ProcessController::setState(ProcessState newState) {
    if (mState != newState) {
        mState = newState;
        emit stateChanged(newState);
    }
}

void ProcessController::setPollingInterval(int milliseconds) {
    mPollingInterval = milliseconds;
    if (mTimer.isActive()) {
        mTimer.setInterval(milliseconds);
    }
}

void ProcessController::startProcess() {
    if (mState == Running) {
        log("- Process already running");
        return;
    }
    
    if (!mOPCController->isInitialized()) {
        log("- Cannot start process - OPC not initialized");
        return;
    }
    
    log("- Starting process monitoring...");
    setState(Running);
    
    mTimer.start();
    mCurrentLayerNumber = 0;
    mPreviousPowderSurfaceDone = false;
    mLastHandledSweepSequence = mOPCController ? mOPCController->currentData().completedSweepSequence : 0;
    
    emit processStarted();
}

void ProcessController::pauseProcess() {
    if (mState == Pausing) {
        log("- Pause already requested; waiting for active layer to complete");
        return;
    }
    if (mState == Paused) {
        log("- Process is already paused");
        return;
    }
    if (mState != Running) {
        log("- Process is not running");
        return;
    }

    if (mScanManager && mScanManager->isRunning()) {
        log("- Pause requested: completing current layer before pausing...");
        setState(Pausing);
        mScanManager->requestPause();
    } else {
        log("- Process paused");
        setState(Paused);
        mTimer.stop();
        emit processPaused();
    }
}

void ProcessController::onScanPausedAtLayer(int nextLayerNumber, int completedLayers, int totalLayers) {
    mResumeLayerNumber = nextLayerNumber;
    mCompletedLayers = completedLayers;
    mTotalLayers = totalLayers;

    if (mState == Pausing || mState == Running) {
        setState(Paused);
    }

    log(QString("- Process paused cleanly after layer %1/%2. Next layer to execute: %3")
        .arg(completedLayers).arg(totalLayers).arg(nextLayerNumber));

    emit processPaused();
    emit processPausedAtLayer(nextLayerNumber, completedLayers, totalLayers);
}

void ProcessController::resumeProcess() {
    if (mState != Paused) {
        log("- Process is not paused (cannot resume)");
        return;
    }

    // Ensure background OPC telemetry polling is active
    if (mSLMWorkerManager) {
        OPCServerManagerUA* workerOPC = mSLMWorkerManager->getOPCManager();
        if (workerOPC && workerOPC->isInitialized() && !workerOPC->isPolling()) {
            workerOPC->startPolling(250);
        }
    } else if (mOPCController && mOPCController->isInitialized()) {
        mOPCController->startPolling(250);
    }

    if (mScanManager && mScanManager->isRunning()) {
        const int nextLayer = (mResumeLayerNumber > 0)
            ? mResumeLayerNumber
            : static_cast<int>(mScanManager->nextLayerToResume());
        log(QString("- Resuming process cleanly from layer %1...").arg(nextLayer));
        setState(Running);
        mScanManager->resumeProcess();
        emit processResumed();
        return;
    }

    // Fallback cold-resume if streaming threads had exited while MARC/JSON paths & layer index are known
    if (!mMarcFilePath.isEmpty() && !mConfigJsonPath.isEmpty() && mResumeLayerNumber > 1) {
        mStartLayerIndex = static_cast<size_t>(mResumeLayerNumber - 1);
        log(QString("- Restarting production stream from saved layer %1...").arg(mResumeLayerNumber));
        setState(Idle);
        startProductionSLMProcess(mMarcFilePath, mConfigJsonPath);
        emit processResumed();
        return;
    }

    log("- Process resumed");
    setState(Running);
    mTimer.start();
    emit processResumed();
}

void ProcessController::stopProcess() {
    const bool pilotTestRunning =
        mIsScannerTestActive || (mScannerController && mScannerController->isPilotTestRunning());

    const bool hasActiveResources =
        (mState != Idle) ||
        pilotTestRunning ||
        (mScanManager && mScanManager->isRunning()) ||
        (mSLMWorkerManager != nullptr) ||
        (mOPCController && mOPCController->isInitialized()) ||
        (mScannerController && mScannerController->isInitialized());

    if (!hasActiveResources) {
        log("- Process already stopped and all resources released");
        return;
    }

    // Isolated fast-path: if ONLY the standalone Scanner Test is running (no production build active),
    // stop and release ONLY the RTC5 scanner test without disturbing any manual OPC connection.
    if (pilotTestRunning && (!mScanManager || !mScanManager->isRunning()) && !mSLMWorkerManager) {
        log("- Stopping Scanner Test and releasing RTC5 scanner resources...");
        setState(Stopping);
        if (mScannerController) {
            mScannerController->stopPilotSquareTest();
        }
        mIsScannerTestActive = false;
        setState(Idle);
        log("- Scanner Test stopped and all RTC5 scanner resources released cleanly");
        emit processStopped();
        return;
    }

    log("- Stopping process and releasing all acquired hardware/thread resources...");
    mTimer.stop();
    if (mState != Idle && mState != EmergencyStopped) {
        setState(Stopping);
    }

    // 0. Stop isolated Scanner Test worker if active
    if (mScannerController) {
        mScannerController->stopPilotSquareTest();
    }
    mIsScannerTestActive = false;

    // 1. Stop and join producer/consumer streaming threads FIRST (releases RTC5 scanner in consumer thread)
    if (mScanManager) {
        mScanManager->stopProcess();
        mScanManager->setOPCManager(nullptr);
    }

    // 2. Return PLC MakeSurface state machine cleanly to Idle (State 0) before closing OPC sessions
    if (mSLMWorkerManager) {
        OPCServerManagerUA* workerOPC = mSLMWorkerManager->getOPCManager();
        if (workerOPC && workerOPC->isInitialized()) {
            workerOPC->writeStopProcess();
        }
    }
    if (mOPCController && mOPCController->isInitialized()) {
        mOPCController->writeStopProcess();
    }

    // 3. Stop and join production OPC worker thread (do NOT restart local OPC polling)
    shutdownOPCWorker(false);

    // 4. Stop and disconnect manual/GUI OPCController connection & polling thread
    if (mOPCController && mOPCController->isInitialized()) {
        mOPCController->stop();
    }

    // 5. Shut down standalone diagnostic ScannerController if initialized
    if (mScannerController && mScannerController->isInitialized()) {
        mScannerController->shutdown();
    }

    mPreviousPowderSurfaceDone = false;
    mLastHandledSweepSequence = 0;
    mCurrentLayerNumber = 0;
    mResumeLayerNumber = 0;
    mCompletedLayers = 0;
    mTotalLayers = 0;
    mStartLayerIndex = 0;

    setState(Idle);
    log("- All threads terminated and OPC/Scanner resources released cleanly");
    emit processStopped();
}

void ProcessController::emergencyStop() {
    log("-- EMERGENCY STOP ACTIVATED!");
    mTimer.stop();
    setState(EmergencyStopped);

    // 1. Immediately send Emergency Stop to PLC on ALL active OPC connections (production worker & manual)
    if (mSLMWorkerManager) {
        OPCServerManagerUA* workerOPC = mSLMWorkerManager->getOPCManager();
        if (workerOPC && workerOPC->isInitialized()) {
            workerOPC->writeEmergencyStop();
        }
    }
    if (mOPCController && mOPCController->isInitialized()) {
        mOPCController->writeEmergencyStop();
    }

    // 2. Immediately abort laser list execution, disable laser, shut down RTC5, and join streaming/test threads
    if (mScannerController) {
        mScannerController->stopPilotSquareTest();
    }
    mIsScannerTestActive = false;

    if (mScanManager) {
        mScanManager->emergencyStop();
        mScanManager->setOPCManager(nullptr);
    }

    // 3. Gracefully terminate OPC worker thread and close its OPC UA session
    if (mSLMWorkerManager) {
        mSLMWorkerManager->emergencyStop();
    }

    // 4. Stop and disconnect manual OPCController polling & session
    if (mOPCController) {
        mOPCController->stop();
    }

    // 5. Shut down standalone ScannerController if initialized
    if (mScannerController && mScannerController->isInitialized()) {
        mScannerController->shutdown();
    }

    mPreviousPowderSurfaceDone = false;
    mLastHandledSweepSequence = 0;
    mCurrentLayerNumber = 0;
    mResumeLayerNumber = 0;
    mCompletedLayers = 0;
    mTotalLayers = 0;
    mStartLayerIndex = 0;

    log("-- Emergency Stop complete: laser OFF, PLC stopped, all threads & OPC/Scanner resources released");
    emit emergencyStopActivated();
}

// ============================================================================
// INDUSTRIAL SLM PRODUCTION PROCESS (SLICE-FILE DRIVEN WITH OPC)
// ============================================================================

void ProcessController::startProductionSLMProcess(const QString& marcFilePath, const QString& configJsonPath) {
    // ========== DEFENSIVE CHECKS ==========
    //
    // Validate all required pointers before proceeding.
    // This prevents nullptr dereferences when signals are processed asynchronously.
    //
    
    if (mState == Starting || mState == Running || mState == Pausing) {
        log("- Process already running");
        return;
    }
    if (mState == Paused) {
        log("- Process is currently paused. Use 'Run -> Resume Process' to continue or 'Run -> Stop' to reset.");
        return;
    }
    if (mState == Stopping) {
        log("- Process is currently stopping; please wait.");
        return;
    }

    if (!mScanManager) {
        log("- CRITICAL: ScanStreamingManager not initialized");
        return;
    }

    if (marcFilePath.isEmpty()) {
        log("- No MARC file selected. Open a project with slice file first.");
        return;
    }

    if (configJsonPath.isEmpty()) {
        log("ERROR: No JSON configuration file selected. Attach config.json to project first.");
        return;
    }

    // ========== VALIDATE OPC CONTROLLER ==========
    //
    // OPC controller must be available before creating OPC worker.
    // This is created in MainWindow, so should always exist.
    //
    if (!mOPCController) {
        log("- CRITICAL: OPCController not initialized");
        return;
    }

    log("========================================================================");
    log("INDUSTRIAL SLM PRODUCTION PROCESS STARTING");
    log("========================================================================");
    log(QString("MARC file: %1").arg(marcFilePath));
    log(QString("JSON config: %1").arg(configJsonPath));
    log("Architecture: OPC Worker + Producer/Consumer Threads");
    log("Synchronization: Per-layer handshake");
    log("");

    // ========== STORE PATHS FOR SIGNAL HANDLERS ==========
    //
    // Store as member variables so onSystemReady() can access them.
    // These are called asynchronously via Qt::QueuedConnection.
    //
    mMarcFilePath = marcFilePath;
    mConfigJsonPath = configJsonPath;
    mPreviousPowderSurfaceDone = false;
    mLastHandledSweepSequence = 0;
    mCurrentLayerNumber = static_cast<int>(mStartLayerIndex);
    if (mStartLayerIndex == 0) {
        mResumeLayerNumber = 0;
        mCompletedLayers = 0;
        mTotalLayers = 0;
    }

    // ========== STEP 1: Create SLMWorkerManager if not exists =========
    //
    // CRITICAL FIX: Check if already created and disconnect old signals
    // to prevent re-entrancy and double connection of signals.
    //
    if (mSLMWorkerManager) {
        // Already created - disconnect old signals to prevent duplicates
        disconnect(mSLMWorkerManager.get(), nullptr, this, nullptr);
    } else {
        // First time - create it
        log("[INIT] Creating SLMWorkerManager (OPC worker only)...");
        mSLMWorkerManager = std::make_unique<SLMWorkerManager>(this);
        log("[INIT] SLMWorkerManager created (OPC only)");
    }

    // ========== CONNECT SYSTEM READINESS SIGNAL ==========
    //
    // Connect fresh (after disconnecting above) to avoid double-connection.
    // Qt::QueuedConnection ensures onSystemReady() runs in GUI thread.
    //
    connect(mSLMWorkerManager.get(), &SLMWorkerManager::systemReady,
            this, &ProcessController::onSystemReady, Qt::QueuedConnection);

    // ========== CONNECT ERROR SIGNAL ==========
    //
    // If OPC initialization fails, catch the error and initiate cleanup.
    //
    connect(mSLMWorkerManager.get(), &SLMWorkerManager::systemError,
            this, &ProcessController::onScanProcessError, Qt::QueuedConnection);

    // ========== STEP 2: Connect ScanStreamingManager signals ==========
    //
    // These signals indicate the state of the streaming process.
    // Use disconnect first to prevent double-connection.
    //
    if (mScanManager) {
        // Cleanup old connections
        disconnect(mScanManager, &ScanStreamingManager::finished, this, nullptr);
        disconnect(mScanManager, &ScanStreamingManager::pausedAtLayer, this, nullptr);
        disconnect(mScanManager, &ScanStreamingManager::layerExecuted, this, nullptr);
        disconnect(mScanManager, QOverload<const QString&>::of(&ScanStreamingManager::error), this, nullptr);

        connect(mScanManager, &ScanStreamingManager::finished,
                this, &ProcessController::onScanProcessFinished, Qt::QueuedConnection);
        connect(mScanManager, &ScanStreamingManager::pausedAtLayer,
                this, &ProcessController::onScanPausedAtLayer, Qt::QueuedConnection);
        connect(mScanManager, &ScanStreamingManager::layerExecuted,
                this, [this](uint32_t layerNum) {
                    mCurrentLayerNumber = static_cast<int>(layerNum);
                }, Qt::QueuedConnection);
        connect(mScanManager, &ScanStreamingManager::error,
                this, &ProcessController::onScanProcessError, Qt::QueuedConnection);
    }

    // ========== STEP 3: Start OPC worker thread ==========
    //
    // This spawns the OPC worker thread (std::thread).
    // OPCWorker::initialize() runs in that thread asynchronously.
    // We return immediately below (non-blocking startup).
    //
    log("[STEP 1] Starting OPC worker thread...");
    setState(Starting);

    // DEFENSIVE CHECK: Verify mSLMWorkerManager still exists
    if (!mSLMWorkerManager) {
        log("- CRITICAL: SLMWorkerManager was destroyed unexpectedly");
        onScanProcessError("SLMWorkerManager initialization failed");
        return;
    }

    mSLMWorkerManager->startWorkers();

    log("[STEP 1] OPC worker thread spawned - waiting for initialization...");
    log("[NOTE] Initialization continues asynchronously in worker thread");
    log("[NOTE] GUI remains responsive while OPC initializes");
    log("");

    // ========== RETURN TO EVENT LOOP ==========
    //
    // This method returns immediately. Process startup is asynchronous.
    // When OPC is ready, systemReady() signal fires and onSystemReady() is called.
    // GUI remains responsive during this entire process.
   // startProcess();// added by shahid
}

void ProcessController::onSystemReady() {
    // ========== INDUSTRIAL SLM: OPC READY, START STREAMING ==========
    //
    // At this point, OPC is fully initialized and ready.
    // Now we can start the Producer/Consumer streaming process.
    //

    if (mState != Starting) {
        log("-- ERROR: Got systemReady signal in unexpected state");
        return;
    }

    log("[STEP 1] - OPC worker thread initialized");
    log("[STEP 1] - OPC server ready (COM connection established)");
    log("");

    // ========== CRITICAL FIX: VALIDATE ALL POINTERS ==========
    //
    // Before accessing pointers, verify they still exist.
    // In asynchronous signal handlers, pointers can become invalid.
    //
    
    if (!mSLMWorkerManager) {
        log("-- ERROR: SLMWorkerManager is null (object was destroyed)");
        onScanProcessError("Internal error: SLMWorkerManager destroyed during startup");
        return;
    }

    OPCServerManagerUA* opcManager = mSLMWorkerManager->getOPCManager();
    if (!opcManager) {
        log("-- ERROR: Failed to get OPC manager from worker thread");
        onScanProcessError("OPC initialization failed in worker thread");
        return;
    }

    // ========== CRITICAL FIX: VALIDATE mScanManager ==========
    //
    // mScanManager is created in MainWindow but used here via signal handler.
    // Verify it still exists and is valid.
    //
    if (!mScanManager) {
        log("-- ERROR: ScanStreamingManager is null");
        onScanProcessError("Internal error: ScanStreamingManager not initialized");
        shutdownOPCWorker();
        return;
    }

    // ========== CRITICAL FIX: VALIDATE STORED PATHS ==========
    //
    // mMarcFilePath and mConfigJsonPath are set in startProductionSLMProcess()
    // and accessed here (asynchronously). Validate they're not empty.
    //
    if (mMarcFilePath.isEmpty()) {
        log("-- ERROR: MARC file path is empty");
        onScanProcessError("Internal error: MARC file path not set");
        shutdownOPCWorker();
        return;
    }

    if (mConfigJsonPath.isEmpty()) {
        log("-- ERROR: JSON configuration path is empty");
        onScanProcessError("Internal error: JSON configuration path not set");
        shutdownOPCWorker();
        return;
    }

    // ========== PASS OPC MANAGER TO SCANNING MANAGER ==========
    //
    // Now that we've validated mScanManager exists, pass the OPC pointer.
    //
    log("[STEP 2] Passing OPC manager reference to ScanStreamingManager...");
    mScanManager->setOPCManager(opcManager);
    log("[STEP 2] - OPC manager reference set");

    // Pause local OPCController polling while production worker OPC is active
    if (mOPCController) {
        mOPCController->stopPolling();
    }

    // Wire production worker OPC telemetry & logs -> ProcessController -> MainWindow (thread-safe queued)
    disconnect(opcManager, &OPCServerManagerUA::dataUpdated, this, nullptr);
    disconnect(opcManager, &OPCServerManagerUA::logMessage, this, nullptr);
    disconnect(opcManager, &OPCServerManagerUA::connectionLost, this, nullptr);
    connect(opcManager, &OPCServerManagerUA::dataUpdated,
            this, &ProcessController::onWorkerOPCDataUpdated, Qt::QueuedConnection);
    connect(opcManager, &OPCServerManagerUA::logMessage,
            this, [this](const QString& msg) {
                log("[OPC Worker] " + msg);
            }, Qt::QueuedConnection);
    connect(opcManager, &OPCServerManagerUA::connectionLost,
            this, [this]() {
                log("-- WARNING: Production OPC UA worker connection lost!");
            }, Qt::QueuedConnection);
    opcManager->startPolling(250);
    log("[STEP 2] - Production OPC background polling & log forwarding started (250ms interval)");
    log("");

    // ========== START PRODUCER/CONSUMER STREAMING ==========
    //
    // Convert QString to wstring for the streaming manager.
    // ScanStreamingManager::startProcess() creates:
    // • Producer thread (reads MARC file)
    // • Consumer thread (owns Scanner, executes commands)
    //
    log("[STEP 3] Starting Producer/Consumer threads...");
    log("[STEP 3] • Producer: Opens MARC file, reads layers sequentially");
    log("[STEP 3] • Consumer: Loads config.json, owns Scanner, executes layers");
    log("");

    std::wstring marcPath = mMarcFilePath.toStdWString();
    std::wstring configPath = mConfigJsonPath.toStdWString();

    // ========== CRITICAL FIX: VALIDATE BEFORE CALLING ==========
    //
    // Final check: mScanManager is still valid before calling its method.
    // Even though we checked above, another thread could theoretically delete it.
    // Defensive programming practice.
    //
    if (!mScanManager) {
        log("-- ERROR: ScanStreamingManager became null before startProcess()");
        onScanProcessError("Internal error: ScanStreamingManager destroyed");
        shutdownOPCWorker();
        setState(Idle);
        return;
    }

    const size_t launchLayerIdx = mStartLayerIndex;
    mStartLayerIndex = 0;

    if (mScanManager->startProcess(marcPath, configPath, launchLayerIdx)) {
        setState(Running);
        
        // Telemetry & layer-ready polling runs in opcManager's background thread (250ms),
        // delivering updates to ProcessController and MainWindow via Qt::QueuedConnection
        // without blocking the GUI thread.

        log("[STEP 3] - Producer thread started (reading *.marc)");
        log("[STEP 3] - Consumer thread started (owns Scanner, loads config.json)");
        log("");
        log("========================================================================");
        log("PRODUCTION SLM PROCESS ACTIVE");
        log("========================================================================");
        log("Layer synchronization mode:");
        log("  1. Producer enqueues block from MARC");
        log("  2. Consumer waits for OPC layer-ready signal");
        log("  3. GUI polls OPC, detects powder surface complete");
        log("  4. ProcessController calls notifyPLCPrepared()");
        log("  5. Consumer wakes and executes layer on Scanner");
        log("  6. Consumer applies BuildStyle parameters per segment");
        log("  7. Consumer notifies OPC: layer complete");
        log("  8. Repeat for next layer");
        log("========================================================================");
        log("");

        emit processStarted();
    } else {
        log("- FAILED: ScanStreamingManager could not start streaming");
        onScanProcessError("ScanStreamingManager failed to start production process");
        shutdownOPCWorker();
        setState(Idle);
    }
}

// ========== Called when ScanStreamingManager::finished() signal received ==========
//
// This slot is triggered when Consumer thread finishes the last layer.
// At this point:
// • All layers have been scanned
// • Producer thread has exited (MARC exhausted)
// • Consumer thread is about to exit (queue empty)
// • We need to clean up OPC worker
//
void ProcessController::onScanProcessFinished() {
    if (mState != Running && mState != Pausing) {
        return;  // Ignore if not running
    }

    mTimer.stop();

    log("");
    log("========================================================================");
    log("PRODUCTION SLM PROCESS COMPLETED");
    log("========================================================================");
    log("[CLEANUP] All layers processed successfully");

    // Join finished streaming threads before tearing down OPC worker
    if (mScanManager) {
        mScanManager->stopProcess();
        mScanManager->setOPCManager(nullptr);
    }

    // Return PLC MakeSurface state cleanly to Idle (0)
    if (mSLMWorkerManager) {
        OPCServerManagerUA* workerOPC = mSLMWorkerManager->getOPCManager();
        if (workerOPC && workerOPC->isInitialized()) {
            workerOPC->writeStopProcess();
        }
    }

    log("[CLEANUP] Shutting down OPC worker thread...");
    setState(Idle);
    mPreviousPowderSurfaceDone = false;
    mResumeLayerNumber = 0;
    mStartLayerIndex = 0;

    shutdownOPCWorker(true);

    log("[CLEANUP] - OPC worker thread shut down");
    log("[CLEANUP] - All threads terminated");
    log("[CLEANUP] - All resources released");
    log("========================================================================");
    log("");

    emit processStopped();
}

// ========== Called when error occurs in OPC or Streaming ==========
//
// This slot handles errors from:
// • SLMWorkerManager::systemError (OPC init failure)
// • ScanStreamingManager::error (Producer/Consumer error)
//
// All error paths must clean up properly to avoid dangling threads.
//
void ProcessController::onScanProcessError(const QString& message) {
    // ========== ERROR HANDLER - CLEANUP ALL THREADS ==========
    //
    // Ensures that on any error, all threads are properly shut down.
    // This is critical for robustness (prevents zombie threads).
    //
    // CRITICAL FIX: Validate pointers before using them in error cleanup.
    //

    log("-- ERROR: " + message);
    log("[CLEANUP] Initiating error recovery...");

    mTimer.stop();
    setState(Idle);

    if (mScanManager) {
        mScanManager->stopProcess();
        mScanManager->setOPCManager(nullptr);
        log("[CLEANUP] - Stopped Producer/Consumer threads");
    } else {
        log("[CLEANUP] - ScanStreamingManager not active (already stopped)");
    }

    if (mSLMWorkerManager) {
        OPCServerManagerUA* workerOPC = mSLMWorkerManager->getOPCManager();
        if (workerOPC && workerOPC->isInitialized()) {
            workerOPC->writeStopProcess();
        }
    }

    shutdownOPCWorker(true);
    mPreviousPowderSurfaceDone = false;
    log("[CLEANUP] - Stopped OPC worker thread");

    log("[CLEANUP] - Error recovery complete");
    log("");

    emit error(message);
}

void ProcessController::shutdownOPCWorker(bool resumeLocalOPC) {
    if (!mSLMWorkerManager) {
        return;
    }

    qDebug() << "ProcessController::shutdownOPCWorker() - Requesting OPC shutdown...";
    mSLMWorkerManager->stopWorkers();
    qDebug() << "ProcessController::shutdownOPCWorker() - OPC shutdown complete";

    // Only resume local OPCController background polling when requested (not on full Stop/E-Stop/Exit)
    if (resumeLocalOPC && mOPCController && mOPCController->isInitialized()) {
        mOPCController->startPolling(250);
    }
}

// ========== ISOLATED PILOT-MODE SCANNER TEST (NO OPC, NO MARC) ==========
void ProcessController::startScannerTest(int repeatCount,
                                         double squareSizeMm,
                                         double markSpeedMmPerSec,
                                         int pilotBeamMode,
                                         unsigned int laserMode,
                                         unsigned int laserControl) {
    if (mState == Starting || mState == Running || mState == Pausing || mState == Paused || mState == Stopping) {
        log("- Cannot start Scanner Test while another process is active or paused");
        return;
    }
    if ((mScanManager && mScanManager->isRunning()) || mIsScannerTestActive) {
        log("- Cannot start Scanner Test while scanner is already in use");
        return;
    }
    if (!mScannerController) {
        log("-- ERROR: ScannerController not initialized");
        emit error("ScannerController is not available");
        return;
    }

    ScannerController::PilotTestOptions opts;
    opts.repeatCount       = repeatCount;
    opts.squareSizeMm      = squareSizeMm;
    opts.markSpeedMmPerSec = markSpeedMmPerSec;
    opts.pilotMode         = static_cast<ScannerController::PilotBeamMode>(pilotBeamMode);
    opts.laserMode         = laserMode;
    opts.laserControl      = laserControl;

    if (mScannerController->startPilotSquareTest(opts)) {
        mIsScannerTestActive = true;
        setState(Running);
        emit processStarted();
    } else {
        mIsScannerTestActive = false;
        log("-- Failed to start Scanner Test");
        emit error("Failed to start Scanner Test (check System Log for details)");
    }
}

void ProcessController::onScannerTestFinished(bool success, const QString& summary) {
    Q_UNUSED(success);
    Q_UNUSED(summary);

    // Reap the finished worker thread cleanly so no joinable thread remains
    if (mScannerController) {
        mScannerController->stopPilotSquareTest();
    }
    mIsScannerTestActive = false;

    // Only transition ProcessController back to Idle if no production MARC stream is active
    if (!mScanManager || !mScanManager->isRunning()) {
        if (mState == Running || mState == Stopping) {
            setState(Idle);
            emit processStopped();
        }
    }
}

// ========== LEGACY: TEST PROCESS MODE (NO OPC) ==========
void ProcessController::startTestSLMProcess(float layerThickness, size_t layerCount) {
    if (mState == Starting || mState == Running || mState == Pausing || mState == Paused) {
        log("- Process already active");
        return;
    }

    if (!mScanManager) {
        log("-- ScanStreamingManager not initialized");
        return;
    }

    log(QString("- Starting TEST SLM Process (%1 layers @ %2 mm)").arg(layerCount).arg(layerThickness));
    log("- Mode: Synthetic layers - NO SLICE FILE, NO OPC");

    if (mScanManager) {
        disconnect(mScanManager, &ScanStreamingManager::finished, this, nullptr);
        disconnect(mScanManager, &ScanStreamingManager::pausedAtLayer, this, nullptr);
        connect(mScanManager, &ScanStreamingManager::finished,
                this, &ProcessController::onScanProcessFinished, Qt::QueuedConnection);
        connect(mScanManager, &ScanStreamingManager::pausedAtLayer,
                this, &ProcessController::onScanPausedAtLayer, Qt::QueuedConnection);
    }
    
    // Start test process (synthetic layers, no OPC, no worker threads)
    if (mScanManager->startTestProcess(layerThickness, layerCount)) {
        setState(Running);
        emit processStarted();
        log("- TEST mode activated: synthetic layers without OPC integration");
    } else {
        log("-- Failed to start test SLM process");
        emit error("Test SLM startup failed");
    }
}

void ProcessController::onTimerTick() {
    if (mState != Running) {
        return;
    }

    // Background polling threads on OPCServerManagerUA handle live reads without blocking the GUI thread.
    // Only fall back to synchronous read if background polling is somehow inactive.
    if (mSLMWorkerManager) {
        OPCServerManagerUA* workerOPC = mSLMWorkerManager->getOPCManager();
        if (workerOPC && workerOPC->isInitialized()) {
            if (!workerOPC->isPolling()) {
                workerOPC->startPolling(250);
            }
            return;
        }
    }

    if (mOPCController && mOPCController->isInitialized()) {
        OPCServerManagerUA* localOPC = mOPCController->getOPCServerManager();
        if (localOPC && !localOPC->isPolling()) {
            localOPC->startPolling(250);
        }
    }
}

void ProcessController::onWorkerOPCDataUpdated(const OPCServerManagerUA::OPCData& data) {
    // Always forward live telemetry to GUI (cylinder positions, stacksLeft, status flags)
    emit opcDataUpdated(data);

    // Run production layer-ready handshake logic
    onOPCDataUpdated(data);
}

void ProcessController::onOPCDataUpdated(const OPCServerManagerUA::OPCData& data) {
    // Allow handshake completion during both Running and Pausing (so active layer finishes cleanly before pause)
    if (mState != Running && mState != Pausing) {
        return;
    }

    // Primary handshake: monotonic completed-sweep sequence number from OPCServerManagerUA.
    // Guarantees zero missed transitions across back-to-back layers regardless of 250ms polling alignment.
    if (data.completedSweepSequence > mLastHandledSweepSequence) {
        mLastHandledSweepSequence = data.completedSweepSequence;
        mPreviousPowderSurfaceDone = true;
        log(QString("✅ PLC sweep #%1 detected (layer %2 ready, Z_Stacks=%3)")
            .arg(data.completedSweepSequence)
            .arg(mCurrentLayerNumber + 1)
            .arg(data.stacksLeft));
        handlePowderSurfaceComplete();
        return;
    }

    // Fallback boolean edge detector (only used if sequence counter is unused / 0)
    if (data.completedSweepSequence == 0 && mLastHandledSweepSequence == 0) {
        bool currentPowderSurfaceDone = (data.powderSurfaceDone != 0);
        if (!mPreviousPowderSurfaceDone && currentPowderSurfaceDone) {
            log(QString("✅ Rising edge detected: LaySurface_Done TRUE (layer %1 ready)")
                .arg(mCurrentLayerNumber + 1));
            handlePowderSurfaceComplete();
        }
        mPreviousPowderSurfaceDone = currentPowderSurfaceDone;
    }
}

void ProcessController::handlePowderSurfaceComplete() {
    log(QString("🟢 Layer %1: PLC preparation complete!").arg(mCurrentLayerNumber + 1));
    emit layerPreparedByPLC();
    
    // ========== CRITICAL FIX: NOTIFY STREAMING MANAGER ==========
    // This wakes the consumer thread that's waiting on mCvPLCNotified
    if (mScanManager) {
        mScanManager->notifyPLCPrepared();
        log(QString("→ Layer %1: Consumer thread notified (PLC ready)").arg(mCurrentLayerNumber + 1));
    } else {
        log("⚠️ WARNING: ScanStreamingManager is null, cannot notify");
    }
    
    // Perform laser scanning if scanner is initialized
    /*if (mScannerController && mScannerController->isInitialized()) {
        int layersProcessed = mScannerController->layersProcessed();
        int maxLayers = mScannerController->maxPilotLayers();
        
        if (layersProcessed < maxLayers) {
            log(QString("- Starting scanner for layer %1").arg(layersProcessed + 1));
            
            if (mScannerController->performLayerScanningTest()) {
                // Success - layerCompleted signal will be emitted by scanner
            } else {
                log("- Scanner operation failed");
            }
        } else {
            log(QString("- All pilot layers completed (%1/%2). Scanning disabled.")
                .arg(layersProcessed).arg(maxLayers));
        }
    } else {
        log("-- Scanner not initialized - skipping laser scan");
        log("Click 'Initialize Scanner' to enable pilot square drawing");
    }*/
}

void ProcessController::onScannerLayerCompleted(int layerNumber) {
    mCurrentLayerNumber = layerNumber;
    log(QString("- Scanner completed layer %1").arg(layerNumber));
    emit layerScanned(layerNumber);
}
