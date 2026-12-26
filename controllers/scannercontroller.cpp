#include "scannercontroller.h"
#include "logformatter.h"
#include <QTextEdit>
#include <QLCDNumber>
#include <QLabel>
#include <QMessageBox>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <vector>

namespace {
QString describePilotBeamMode(ScannerController::PilotBeamMode mode) {
    switch (mode) {
        case ScannerController::PilotBeamMode::LaserPinOut1_2_GateOff:
            return "Laser Connector PinOut 1+2 ON (set_laser_pin_out=0x03, Emission Gate OFF, 0 W)";
        case ScannerController::PilotBeamMode::GateOff_ExternalGuide:
            return "Emission Gate OFF (Keep External Red Guide Beam Unblanked, 0 W)";
        case ScannerController::PilotBeamMode::LaserPinOut1_GateOff:
            return "Laser Connector PinOut 1 ON (set_laser_pin_out=0x01, Emission Gate OFF, 0 W)";
        case ScannerController::PilotBeamMode::LaserPinOut2_GateOff:
            return "Laser Connector PinOut 2 ON (set_laser_pin_out=0x02, Emission Gate OFF, 0 W)";
        case ScannerController::PilotBeamMode::DigitalIO_Bit0_1:
            return "16-Bit Digital I/O Out 0+1 ON (write_io_port_mask=0x0003, Emission Gate OFF, 0 W)";
        case ScannerController::PilotBeamMode::GateOn_ZeroPower:
            return "Emission Gate ON at 0 W Power (enable_laser + DA1=0)";
        default:
            return "Pilot Mode (0 W)";
    }
}
} // namespace

ScannerController::ScannerController(QTextEdit* logWidget, QObject* parent)
    : QObject(parent)
    , mScanner(new Scanner())
    , mLogWidget(logWidget)
    , mLayersProcessed(0)
{
    // Forward worker-thread logMessage signals safely onto the GUI thread via QueuedConnection
    connect(this, &ScannerController::logMessage,
            this, &ScannerController::log,
            Qt::QueuedConnection);

    // Suppress internal mScanner callback from arbitrary threads to avoid blocking
    mScanner->setLogCallback([](const std::string&) {
        // Intentional no-op on standalone mScanner
    });
}

ScannerController::~ScannerController() {
    stopPilotSquareTest();

    if (mScanner) {
        mScanner->shutdown();
        delete mScanner;
        mScanner = nullptr;
    }
}

void ScannerController::log(const QString& message) {
    if (mLogWidget) {
        LogFormatter::append(mLogWidget, message);
    }
    emit statusMessage(message);
}

bool ScannerController::initialize() {
    log("Initializing RTC5 Scanner...");

    Scanner::Config config;
    config.cardNumber = 1;
    config.listMemory = 10000;
    config.markSpeed = 250.0;
    config.jumpSpeed = 1000.0;
    config.laserMode = 1;
    config.analogOutValue = 0;
    config.analogOutStandby = 0;

    if (mScanner->initialize(config)) {
        log("✓ Scanner initialized successfully");
        log("✓ Configuration: 20mm square, zero power, pilot mode");
        log("  • Laser power: 0 W (safe pilot mode)");
        log("  • Mark speed: 250 bits/ms");
        log("  • Jump speed: 1000 bits/ms");

        mLayersProcessed = 0;
        return true;
    } else {
        log("✗ Failed to initialize Scanner");
        emit errorMessage("Failed to initialize RTC5 Scanner.\n"
                         "Check that:\n"
                         "- RTC5 card is installed\n"
                         "- RTC5DLLx64.DLL is present\n"
                         "- RTC5Out.out, RTC5RBF.rbf, RTC5Dat.dat are in working directory");
        return false;
    }
}

bool ScannerController::isInitialized() const {
    return mScanner && mScanner->isInitialized();
}

void ScannerController::shutdown() {
    stopPilotSquareTest();

    if (mScanner && mScanner->isInitialized()) {
        mScanner->shutdown();
        log("Scanner shutdown complete");
    }
}

// ============================================================================
// Isolated Fiber-Laser Pilot-Mode Scanner Test (No OPC, Full RTC5 Diagnostics)
// ============================================================================

bool ScannerController::startPilotSquareTest(int repeatCount, double squareSizeMm, double markSpeedMmPerSec) {
    PilotTestOptions opts;
    opts.repeatCount = repeatCount;
    opts.squareSizeMm = squareSizeMm;
    opts.markSpeedMmPerSec = markSpeedMmPerSec;
    return startPilotSquareTest(opts);
}

bool ScannerController::startPilotSquareTest(const PilotTestOptions& opts) {
    std::lock_guard<std::mutex> lk(mPilotTestMutex);

    if (mPilotTestRunning.load()) {
        log("WARNING: Scanner Test is already running");
        return false;
    }

    // Reap any previous finished worker thread before launching a new run
    if (mPilotTestThread.joinable()) {
        mPilotTestThread.join();
    }

    if (opts.repeatCount < 1 || opts.repeatCount > 500) {
        log("ERROR: Invalid Scanner Test repetition count (must be 1..500)");
        return false;
    }
    if (opts.squareSizeMm < 1.0 || opts.squareSizeMm > 150.0) {
        log("ERROR: Invalid Scanner Test square size (must be 1..150 mm)");
        return false;
    }
    if (opts.markSpeedMmPerSec < 1.0 || opts.markSpeedMmPerSec > 1000.0) {
        log("ERROR: Invalid Scanner Test mark speed (must be 1..1000 mm/s)");
        return false;
    }

    // Pre-acquisition safety: If standalone mScanner was previously initialized on the GUI thread,
    // release it first so the worker thread becomes the sole RTC5 card owner and refcount returns to 0 on exit.
    if (mScanner && mScanner->isInitialized()) {
        log("Releasing prior UI-thread scanner handle before starting worker-thread Scanner Test...");
        mScanner->shutdown();
    }

    mPilotAbortRequested.store(false);
    mPilotTestRunning.store(true);

    mPilotTestThread = std::thread(
        &ScannerController::pilotSquareWorkerFunc,
        this,
        opts
    );

    return true;
}

void ScannerController::stopPilotSquareTest() {
    mPilotAbortRequested.store(true);

    std::lock_guard<std::mutex> lk(mPilotTestMutex);
    if (mPilotTestThread.joinable() && mPilotTestThread.get_id() != std::this_thread::get_id()) {
        mPilotTestThread.join();
    }
    mPilotTestRunning.store(false);
}

void ScannerController::pilotSquareWorkerFunc(PilotTestOptions opts) {
    // Match exact machine calibration in ScanStreamingManager::CoordCalib & file2RTC::Calib:
    // Full 20-bit field (-524287 .. +524287) maps across 163.4 mm -> 6417.2215 bits/mm
    constexpr double FIELD_SIZE_MM = 163.4;
    constexpr long   MAX_BITS_20   = 524287L;
    constexpr double BITS_PER_MM   = (2.0 * static_cast<double>(MAX_BITS_20)) / FIELD_SIZE_MM;

    const long halfSideBits = (std::max)(1000L, (std::min)(500000L,
        static_cast<long>(std::lround((opts.squareSizeMm * 0.5) * BITS_PER_MM))));
    const double markSpeedBitsPerMs = (opts.markSpeedMmPerSec * BITS_PER_MM) / 1000.0;
    const double jumpSpeedBitsPerMs = (std::max)(1500.0, markSpeedBitsPerMs * 4.0);
    const double jumpSpeedMmPerSec  = (jumpSpeedBitsPerMs * 1000.0) / BITS_PER_MM;

    emit logMessage("========================================================================");
    emit logMessage("SCANNER TEST (FIBER LASER PILOT MODE) STARTING — NO OPC ACQUIRED");
    emit logMessage("========================================================================");
    emit logMessage(QString("• Pilot Beam Control: %1").arg(describePilotBeamMode(opts.pilotMode)));
    emit logMessage(QString("• RTC5 Laser Config: Mode=%1, LaserControl=0x%2, Analog DA1=0 (0 W)")
                    .arg(opts.laserMode)
                    .arg(QString::number(opts.laserControl, 16).toUpper()));
    emit logMessage(QString("• Square Geometry: %1 mm x %1 mm (+/- %2 bits @ %3 bits/mm, center 0,0)")
                    .arg(QString::number(opts.squareSizeMm, 'f', 1))
                    .arg(halfSideBits)
                    .arg(QString::number(BITS_PER_MM, 'f', 1)));
    emit logMessage(QString("• Pilot Speeds: Mark=%1 mm/s (%2 bits/ms), Jump=%3 mm/s (%4 bits/ms)")
                    .arg(QString::number(opts.markSpeedMmPerSec, 'f', 1))
                    .arg(QString::number(markSpeedBitsPerMs, 'f', 1))
                    .arg(QString::number(jumpSpeedMmPerSec, 'f', 0))
                    .arg(QString::number(jumpSpeedBitsPerMs, 'f', 0)));
    emit logMessage(QString("• Repetitions: %1 square(s)").arg(opts.repeatCount));

    try {
        const std::string cwdStr = std::filesystem::current_path().string();
        emit logMessage(QString("• Runtime Working Directory: %1").arg(QString::fromStdString(cwdStr)));
    } catch (...) {}

    bool testSucceeded = false;
    QString summary;
    bool digitalIoTouched = false;

    {
        Scanner testScanner;

        // Wire low-level Scanner RTC5 messages directly into GUI System Log (thread-safe QueuedConnection)
        testScanner.setLogCallback([this](const std::string& msg) {
            emit logMessage(QString::fromStdString("  [RTC5] " + msg));
        });

        // Configure native 20-bit RTC5 mode parameters (Demo6.cpp native RTC5 timing units: [1/64 us] and [1/2 us])
        Scanner::Config cfg;
        cfg.cardNumber       = 1;
        cfg.listMemory       = 10000;
        cfg.laserMode        = opts.laserMode;
        cfg.laserControl     = opts.laserControl;
        cfg.analogOutChannel = 1;
        cfg.analogOutValue   = 0;        // Strictly 0 W main IR power
        cfg.analogOutStandby = 0;        // Strictly 0 W standby power
        cfg.laserStandbyPower = 0;
        cfg.warmUpTime       = 5000;     // 50 ms [10 us] timing preset list
        cfg.laserHalfPeriod  = 50 * 64;  // 50 us [1/64 us] = 10 kHz (native RTC5 mode requires >= 104)
        cfg.laserPulseWidth  = 5 * 64;   // 5 us [1/64 us]
        cfg.firstPulseKiller = 200 * 64; // 200 us [1/64 us]
        cfg.laserOnDelay     = 100 * 2;  // 100 us [1/2 us]
        cfg.laserOffDelay    = 100 * 2;  // 100 us [1/2 us]
        cfg.jumpDelay        = 250 / 10; // 250 us [10 us]
        cfg.markDelay        = 100 / 10; // 100 us [10 us]
        cfg.polygonDelay     = 50 / 10;  // 50 us [10 us]
        cfg.markSpeed        = markSpeedBitsPerMs;
        cfg.jumpSpeed        = jumpSpeedBitsPerMs;

        emit logMessage("[Scanner Test] Acquiring RTC5 DLL and initializing Card 1...");

        if (!testScanner.initialize(cfg)) {
            summary = "Failed to initialize RTC5 Scanner (check System Log [RTC5] lines above for exact error code).";
            emit logMessage("ERROR: [Scanner Test] " + summary);
        } else {
            // ========== PHASE 1 HARDWARE TELEMETRY & HEAD VERIFICATION ==========
            const UINT dllVer    = get_dll_version ? get_dll_version() : 0U;
            const UINT rtcVer    = get_rtc_version ? get_rtc_version() : 0U;
            const UINT hexVer    = get_hex_version ? get_hex_version() : 0U;
            const UINT serialNo  = get_serial_number ? get_serial_number() : 0U;
            const UINT rtcMode   = get_rtc_mode ? get_rtc_mode() : 99U;
            const UINT headStat  = get_head_status ? get_head_status(1U) : 0U;
            const UINT startStop = get_startstop_info ? get_startstop_info() : 0U;
            const UINT pinIn     = get_laser_pin_in ? get_laser_pin_in() : 0U;
            const UINT ioPortVal = read_io_port ? read_io_port() : 0U;
            const UINT initErr   = get_last_error ? get_last_error() : 0U;

            emit logMessage(QString("✓ [RTC5 Hardware] Card #1 Serial=%1 | DLL=v%2 | DSP=v%3 | FPGA=v%4 | RTC_Mode=%5 (%6)")
                            .arg(serialNo).arg(dllVer).arg(rtcVer).arg(hexVer).arg(rtcMode)
                            .arg(rtcMode == 0U ? "Native 20-bit RTC5" : "16-bit RTC4 Compatibility"));

            const bool headPowerOk = (headStat & 0x80U) != 0U;
            const bool headTempOk  = (headStat & 0x40U) != 0U;
            const bool posAckX     = (headStat & 0x08U) != 0U;
            const bool posAckY     = (headStat & 0x10U) != 0U;
            emit logMessage(QString("• [Scan Head A] Status=0x%1 (PowerOK=%2, TempOK=%3, PosAckX=%4, PosAckY=%5)")
                            .arg(QString::number(headStat, 16).toUpper())
                            .arg(headPowerOk ? "1" : "0")
                            .arg(headTempOk  ? "1" : "0")
                            .arg(posAckX     ? "1" : "0")
                            .arg(posAckY     ? "1" : "0"));
            if (!headPowerOk) {
                emit logMessage("WARNING: [Scan Head A] PowerOK bit (0x80) is 0! Verify scan head 24V/+-15V power supply & XY2-100 cable.");
            }

            emit logMessage(QString("• [RTC5 I/O] LaserPinIn=0x%1 | 16BitIOPort=0x%2 | StartStop=0x%3 | LastErr=%4")
                            .arg(QString::number(pinIn, 16).toUpper())
                            .arg(QString::number(ioPortVal, 16).toUpper())
                            .arg(QString::number(startStop, 16).toUpper())
                            .arg(initErr));

            // Probe whether scan head is digital intelliSCAN (Demo7.cpp pattern) to select best sampling signals
            bool hasIntelliScan = false;
            if (control_command && get_value) {
                control_command(1U, 1U, 0x0500U); // SendStatus on X
                Sleep(2);
                const LONG s1 = get_value(1U);
                control_command(1U, 1U, 0x0522U); // SendFirmWare on X
                Sleep(2);
                const LONG s2 = get_value(1U);
                if (s1 != s2) {
                    hasIntelliScan = true;
                    control_command(1U, 1U, 0x0501U); // Restore SendRealPos X
                    control_command(1U, 2U, 0x0501U); // Restore SendRealPos Y
                    emit logMessage("✓ [Scan Head A] Digital intelliSCAN head detected (sampling real galvo feedback channels 1 & 2)");
                } else {
                    emit logMessage("• [Scan Head A] Standard XY2-100 head mode (sampling DSP commanded channels SampleX=7 & SampleY=8)");
                }
            }

            // ========== CONFIGURE FIBER-LASER PILOT / GUIDE BEAM OUTPUTS ==========
            // Always force main IR analog output DA1 and DA2 to 0 (0 W)
            if (write_da_x) {
                write_da_x(1U, 0U);
                write_da_x(2U, 0U);
            }
            if (set_laser_pin_out) {
                set_laser_pin_out(0U);
            }

            switch (opts.pilotMode) {
                case PilotBeamMode::LaserPinOut1_2_GateOff:
                    testScanner.disableLaser(); // Keep LASERON off so fiber laser doesn't blank red guide diode
                    if (set_laser_pin_out) set_laser_pin_out(0x03U);
                    emit logMessage("✓ [Pilot Output] Asserted RTC5 LASER_PIN_OUT = 0x03 (PinOut 1 & 2 ON), Emission Gate OFF, DA1=0");
                    break;

                case PilotBeamMode::GateOff_ExternalGuide:
                    testScanner.disableLaser();
                    if (set_laser_pin_out) set_laser_pin_out(0x00U);
                    emit logMessage("✓ [Pilot Output] Emission Gate OFF (LASERON disabled so external red guide stays ON), DA1=0");
                    break;

                case PilotBeamMode::LaserPinOut1_GateOff:
                    testScanner.disableLaser();
                    if (set_laser_pin_out) set_laser_pin_out(0x01U);
                    emit logMessage("✓ [Pilot Output] Asserted RTC5 LASER_PIN_OUT = 0x01 (PinOut 1 ON), Emission Gate OFF, DA1=0");
                    break;

                case PilotBeamMode::LaserPinOut2_GateOff:
                    testScanner.disableLaser();
                    if (set_laser_pin_out) set_laser_pin_out(0x02U);
                    emit logMessage("✓ [Pilot Output] Asserted RTC5 LASER_PIN_OUT = 0x02 (PinOut 2 ON), Emission Gate OFF, DA1=0");
                    break;

                case PilotBeamMode::DigitalIO_Bit0_1:
                    testScanner.disableLaser();
                    if (write_io_port_mask) {
                        write_io_port_mask(0x0003U, 0x0003U);
                        digitalIoTouched = true;
                    }
                    emit logMessage("✓ [Pilot Output] Asserted 16-bit Digital I/O Bits 0 & 1 (0x0003), Emission Gate OFF, DA1=0");
                    break;

                case PilotBeamMode::GateOn_ZeroPower:
                    testScanner.startScanning(); // Calls enable_laser()
                    emit logMessage("✓ [Pilot Output] Emission Gate ON (enable_laser) with Analog DA1=0 (0 W)");
                    break;
            }

            // 4 corners of the square centered at build-plate origin (0, 0)
            const Scanner::Point p0(-halfSideBits, -halfSideBits); // Bottom-Left
            const Scanner::Point p1( halfSideBits, -halfSideBits); // Bottom-Right
            const Scanner::Point p2( halfSideBits,  halfSideBits); // Top-Right
            const Scanner::Point p3(-halfSideBits,  halfSideBits); // Top-Left

            const double perimeterMm = 4.0 * opts.squareSizeMm;
            const double expectedSec = (opts.markSpeedMmPerSec > 0.5) ? (perimeterMm / opts.markSpeedMmPerSec) : 30.0;
            const UINT squareTimeoutMs = static_cast<UINT>((std::max)(30000.0, (expectedSec * 1000.0) + 15000.0));

            const UINT trigSigX = hasIntelliScan ? 1U : 7U; // 1=StatusAX (real), 7=SampleX (commanded)
            const UINT trigSigY = hasIntelliScan ? 2U : 8U; // 2=StatusAY (real), 8=SampleY (commanded)

            int completedSquares = 0;
            bool loopAbortedOrFailed = false;

            for (int rep = 1; rep <= opts.repeatCount; ++rep) {
                if (mPilotAbortRequested.load()) {
                    summary = QString("Scanner Test stopped by user after %1/%2 square(s).")
                              .arg(completedSquares).arg(opts.repeatCount);
                    emit logMessage("WARNING: [Scanner Test] " + summary);
                    loopAbortedOrFailed = true;
                    break;
                }

                // 1. Wait for List 1 idle & reset input pointer to (1, 0) via SCANLAB load_list(1, 0)
                if (!testScanner.prepareListForLayer()) {
                    summary = QString("load_list(1, 0) failed on square %1/%2.").arg(rep).arg(opts.repeatCount);
                    emit logMessage("ERROR: [Scanner Test] " + summary);
                    loopAbortedOrFailed = true;
                    break;
                }

                // 2. Queue PURE LIST COMMANDS ONLY (no immediate control commands mixed into list building!)
                if (!testScanner.setLaserPowerList(0U) ||
                    !testScanner.setMarkSpeedList(markSpeedBitsPerMs) ||
                    !testScanner.setJumpSpeedList(jumpSpeedBitsPerMs)) {
                    summary = QString("Failed to queue list speed/0W parameters on square %1/%2.").arg(rep).arg(opts.repeatCount);
                    emit logMessage("ERROR: [Scanner Test] " + summary);
                    loopAbortedOrFailed = true;
                    break;
                }

                // Start RTC5 DSP waveform capture (100 * 10us = 1.0 ms sample interval)
                if (set_trigger) {
                    set_trigger(100U, trigSigX, trigSigY);
                }

                // 3. Queue continuous 4-edge closed square (jump_abs to p0, then 4 continuous mark_abs edges)
                if (!testScanner.jumpTo(p0) ||
                    !testScanner.markTo(p1) ||
                    !testScanner.markTo(p2) ||
                    !testScanner.markTo(p3) ||
                    !testScanner.markTo(p0)) {
                    summary = QString("Failed to queue RTC5 jump_abs/mark_abs vectors on square %1/%2.").arg(rep).arg(opts.repeatCount);
                    emit logMessage("ERROR: [Scanner Test] " + summary);
                    loopAbortedOrFailed = true;
                    break;
                }

                if (set_trigger) {
                    set_trigger(0U, trigSigX, trigSigY);
                }

                const UINT inPtrBeforeExec = testScanner.getInputPointer();

                // 4. Close list (set_end_of_list) and start hardware execution (execute_list(1))
                const auto passStart = std::chrono::steady_clock::now();
                if (!testScanner.executeList()) {
                    summary = QString("RTC5 execute_list(1) failed on square %1/%2.").arg(rep).arg(opts.repeatCount);
                    emit logMessage("ERROR: [Scanner Test] " + summary);
                    loopAbortedOrFailed = true;
                    break;
                }

                // 5. Wait for hardware list execution to complete
                if (!testScanner.waitForListCompletion(squareTimeoutMs, &mPilotAbortRequested)) {
                    if (mPilotAbortRequested.load()) {
                        summary = QString("Scanner Test aborted immediately during square %1/%2.")
                                  .arg(rep).arg(opts.repeatCount);
                        emit logMessage("WARNING: [Scanner Test] " + summary);
                    } else {
                        summary = QString("RTC5 execution timed out on square %1/%2.").arg(rep).arg(opts.repeatCount);
                        emit logMessage("ERROR: [Scanner Test] " + summary);
                    }
                    loopAbortedOrFailed = true;
                    break;
                }

                const auto passElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - passStart).count();

                // 6. Read DSP output pointer & recorded X/Y waveform to prove actual galvo travel
                UINT outList = 0U, outPos = 0U;
                if (get_out_pointer) {
                    get_out_pointer(&outList, &outPos);
                }

                UINT measBusy = 0U, measCount = 0U;
                LONG minX = 0, maxX = 0, minY = 0, maxY = 0;
                if (measurement_status && get_waveform) {
                    measurement_status(&measBusy, &measCount);
                    const UINT fetchCount = (std::min)(measCount, 16384U);
                    if (fetchCount > 0U) {
                        std::vector<LONG> waveX(fetchCount, 0);
                        std::vector<LONG> waveY(fetchCount, 0);
                        get_waveform(1U, fetchCount, reinterpret_cast<ULONG_PTR>(waveX.data()));
                        get_waveform(2U, fetchCount, reinterpret_cast<ULONG_PTR>(waveY.data()));
                        const auto mmX = std::minmax_element(waveX.begin(), waveX.end());
                        const auto mmY = std::minmax_element(waveY.begin(), waveY.end());
                        minX = *mmX.first;  maxX = *mmX.second;
                        minY = *mmY.first;  maxY = *mmY.second;
                    }
                }

                completedSquares = rep;
                emit pilotTestProgress(completedSquares, opts.repeatCount);
                emit logMessage(QString("✓ [Scanner Test] Square %1/%2 complete in %3 ms (expected ~%4 ms) | InPos=%5, OutPos=%6 | Galvo Waveform(%7 pts): X=[%8..%9], Y=[%10..%11] bits")
                                .arg(completedSquares)
                                .arg(opts.repeatCount)
                                .arg(passElapsedMs)
                                .arg(static_cast<long long>(std::lround(expectedSec * 1000.0)))
                                .arg(inPtrBeforeExec)
                                .arg(outPos)
                                .arg(measCount)
                                .arg(minX).arg(maxX)
                                .arg(minY).arg(maxY));

                if (passElapsedMs < 50 || (measCount > 0U && maxX == minX && maxY == minY)) {
                    emit logMessage("WARNING: [Scanner Test] Pass completed anomalously fast or with zero X/Y travel — check RTC5 error bits and firmware!");
                }
            }

            // Park scanner mirrors cleanly back at build-plate center (0, 0) if not aborted
            if (!mPilotAbortRequested.load() && testScanner.isInitialized()) {
                if (testScanner.prepareListForLayer()) {
                    testScanner.setJumpSpeedList(jumpSpeedBitsPerMs);
                    testScanner.jumpTo(Scanner::Point(0, 0));
                    if (testScanner.executeList()) {
                        testScanner.waitForListCompletion(5000, &mPilotAbortRequested);
                    }
                }
            }

            // Guaranteed full cleanup of ALL auxiliary pilot pins, analog outputs, laser gate, and RTC5 DLL
            emit logMessage("[Scanner Test] Resetting pilot outputs, disabling laser signals, and releasing RTC5 DLL...");
            if (set_laser_pin_out) {
                set_laser_pin_out(0U);
            }
            if (digitalIoTouched && write_io_port_mask) {
                write_io_port_mask(0U, 0x0003U);
            }
            if (write_da_x) {
                write_da_x(1U, 0U);
                write_da_x(2U, 0U);
            }
            testScanner.disableLaser();
            testScanner.shutdown();
            emit logMessage("✓ [Scanner Test] RTC5 Scanner & DLL resources completely released");

            if (!loopAbortedOrFailed && completedSquares == opts.repeatCount) {
                testSucceeded = true;
                summary = QString("Scanner Test complete: marked %1 pilot square(s) (%2 mm @ %3 mm/s) and released all scanner resources.")
                          .arg(completedSquares)
                          .arg(QString::number(opts.squareSizeMm, 'f', 1))
                          .arg(QString::number(opts.markSpeedMmPerSec, 'f', 1));
            }
        }
    }

    emit logMessage("========================================================================");
    if (testSucceeded) {
        emit logMessage("✓ " + summary);
    } else {
        emit logMessage("[Scanner Test] Finished: " + summary);
    }
    emit logMessage("========================================================================");

    mPilotTestRunning.store(false);
    emit pilotTestFinished(testSucceeded, summary);
}

// ============================================================================
// Legacy Standalone Diagnostic Helpers
// ============================================================================

bool ScannerController::runDiagnostics() {
    if (!isInitialized()) {
        log("WARNING: Cannot run diagnostics - scanner not initialized");
        emit errorMessage("Scanner is not initialized.\nPlease initialize scanner first.");
        return false;
    }

    log("\n=== Running Scanner Diagnostics ===");

    Scanner::ScannerStatus status = mScanner->getDetailedStatus();

    log(QString("Scanner Status:"));
    log(QString("  • Busy: %1").arg(status.isBusy ? "Yes" : "No"));
    log(QString("  • List Position: %1").arg(status.listPosition));
    log(QString("  • Input Pointer: %1").arg(status.inputPointer));
    log(QString("  • Error Code: %1").arg(status.error));

    if (status.error != 0) {
        log(QString("  WARNING: Error detected: %1").arg(mScanner->getErrorMessage().c_str()));
        emit scannerError(status.error, QString::fromStdString(mScanner->getErrorMessage()));
    } else {
        log("  ✓ No errors detected");
    }

    log("\nTesting Basic Operations:");

    UINT listSpace = mScanner->getListSpace();
    log(QString("  • Available List Space: %1").arg(listSpace));

    long x = 0, y = 0;
    if (mScanner->getCurrentPosition(x, y)) {
        log(QString("  • Current Position: X=%1, Y=%2").arg(x).arg(y));
    } else {
        log("  WARNING: Could not read current position");
    }

    log("\n=== Diagnostics Complete ===\n");
    return true;
}

bool ScannerController::drawPilotSquare(long centerX, long centerY, long sizeHalf) {
    if (!isInitialized()) {
        log("WARNING: Cannot draw pilot square - scanner not initialized");
        return false;
    }

    if (!mScanner->prepareListForLayer()) {
        log("✗ Failed to prepare RTC5 list for pilot square");
        return false;
    }

    Scanner::Point points[5] = {
        Scanner::Point(centerX - sizeHalf, centerY - sizeHalf),
        Scanner::Point(centerX + sizeHalf, centerY - sizeHalf),
        Scanner::Point(centerX + sizeHalf, centerY + sizeHalf),
        Scanner::Point(centerX - sizeHalf, centerY + sizeHalf),
        Scanner::Point(centerX - sizeHalf, centerY - sizeHalf)
    };

    if (!mScanner->jumpTo(points[0])) {
        log("✗ Failed to jump to square start corner");
        return false;
    }

    for (int i = 1; i < 5; i++) {
        if (!mScanner->markTo(points[i])) {
            log(QString("✗ Failed to mark to point %1").arg(i));
            return false;
        }
    }

    if (!mScanner->executeList()) {
        log("✗ Failed to execute scanner list");
        return false;
    }

    return true;
}

bool ScannerController::performLayerScanningTest() {
    if (!isInitialized()) {
        log("WARNING: Scanner not ready for layer scanning");
        return false;
    }

    log(QString("• Layer %1: Drawing pilot square (zero power)").arg(mLayersProcessed + 1));

    const long SQUARE_HALF_SIZE = 10000;
    const long CENTER_X = 0;
    const long CENTER_Y = 0;

    if (drawPilotSquare(CENTER_X, CENTER_Y, SQUARE_HALF_SIZE)) {
        if (mScanner->waitForListCompletion(15000)) {
            mLayersProcessed++;
            log(QString("✓ Layer %1 completed successfully").arg(mLayersProcessed));
            log(QString("  • Total layers processed: %1/%2")
                .arg(mLayersProcessed).arg(MAX_PILOT_LAYERS));

            emit layerCompleted(mLayersProcessed);
            return true;
        } else {
            log("✗ Scanner timeout waiting for completion");
            handleError();
            return false;
        }
    } else {
        log("✗ Failed to draw pilot square");
        handleError();
        return false;
    }
}

void ScannerController::setLaserPower(UINT power) {
    if (!isInitialized()) {
        log("WARNING: Cannot set laser power - scanner not initialized");
        return;
    }

    if (mScanner->setLaserPowerList(power)) {
        log(QString("✓ Laser power set to %1").arg(power));
    } else {
        log("✗ Failed to set laser power");
    }
}

void ScannerController::setSpeeds(double markSpeed, double jumpSpeed) {
    if (!isInitialized()) {
        log("WARNING: Cannot set speeds - scanner not initialized");
        return;
    }

    if (mScanner->setMarkSpeedList(markSpeed) &&
        mScanner->setJumpSpeedList(jumpSpeed)) {
        log(QString("✓ Speeds updated: Mark=%1, Jump=%2")
            .arg(markSpeed).arg(jumpSpeed));
    } else {
        log("✗ Failed to set speeds");
    }
}

void ScannerController::setWobble(bool enable, UINT amplitude, double frequency) {
    if (!isInitialized()) {
        log("WARNING: Cannot configure wobble - scanner not initialized");
        return;
    }

    if (enable) {
        if (mScanner->setWobble(amplitude, static_cast<UINT>(amplitude * 0.6), frequency)) {
            log(QString("✓ Wobble enabled: %1 microns @ %2 Hz")
                .arg(amplitude).arg(frequency));
        } else {
            log("✗ Failed to enable wobble");
        }
    } else {
        if (mScanner->disableWobble()) {
            log("✓ Wobble disabled");
        } else {
            log("✗ Failed to disable wobble");
        }
    }
}

void ScannerController::updateStatusDisplay(QLCDNumber* display, QLabel* errorLabel) {
    if (!isInitialized() || !display || !errorLabel) {
        return;
    }

    Scanner::ScannerStatus status = mScanner->getDetailedStatus();

    display->display(static_cast<int>(status.error));

    if (status.error != 0) {
        errorLabel->setText(QString::fromStdString(mScanner->getErrorMessage()));
        errorLabel->setStyleSheet("QLabel { color: #F44336; font-size: 9pt; }");
    } else {
        errorLabel->setText("No errors");
        errorLabel->setStyleSheet("QLabel { color: #4CAF50; font-size: 9pt; }");
    }
}

Scanner::ScannerStatus ScannerController::getStatus() {
    if (isInitialized()) {
        return mScanner->getDetailedStatus();
    }

    Scanner::ScannerStatus status;
    status.isBusy = 0;
    status.listPosition = 0;
    status.inputPointer = 0;
    status.error = 9999;  // Not initialized
    status.encoderX = 0;
    status.encoderY = 0;
    return status;
}

void ScannerController::handleError() {
    if (!mScanner) {
        return;
    }

    UINT errorCode = mScanner->getLastError();
    std::string errorMsg = mScanner->getErrorMessage();

    log(QString("WARNING: Scanner Error %1: %2")
        .arg(errorCode)
        .arg(QString::fromStdString(errorMsg)));

    emit scannerError(errorCode, QString::fromStdString(errorMsg));

    if (mScanner->resetError()) {
        log("✓ Scanner error cleared");
    } else {
        log("WARNING: Could not clear scanner error - may require reinitialization");
    }
}

void ScannerController::emitLogMessage(const QString& msg) {
    emit logMessage(msg);
}
