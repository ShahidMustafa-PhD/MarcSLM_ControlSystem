#ifndef SCANNERCONTROLLER_H
#define SCANNERCONTROLLER_H

#include <QObject>
#include <atomic>
#include <thread>
#include <mutex>
#include "Scanner.h"

class QTextEdit;
class QLCDNumber;
class QLabel;

/**
 * @brief ScannerController - Handles all RTC5 Scanner operations
 * 
 * Responsibilities:
 * - Scanner initialization and configuration
 * - Laser control and parameters
 * - Drawing operations (pilot squares, vectors)
 * - Layer-by-layer scanning coordination
 * - Status monitoring and diagnostics
 */
class ScannerController : public QObject {
    Q_OBJECT

public:
    explicit ScannerController(QTextEdit* logWidget, QObject* parent = nullptr);
    ~ScannerController();

    // Initialization
    bool initialize();
    bool isInitialized() const;
    void shutdown();
    
    // Scanner Operations
    bool runDiagnostics();
    bool drawPilotSquare(long centerX, long centerY, long sizeHalf);
    bool performLayerScanningTest();

    // Isolated Pilot-Mode Scanner Test (acquires RTC5 on worker thread, marks N squares at low speed, releases all resources)
    enum class PilotBeamMode {
        LaserPinOut1_2_GateOff = 0, // set_laser_pin_out(0x03) ON + disable_laser() + DA1=0 (RTC5 Laser Connector PinOut 1 & 2)
        GateOff_ExternalGuide  = 1, // disable_laser() + set_laser_pin_out(0) + DA1=0 (keeps external guide beam unblanked)
        LaserPinOut1_GateOff   = 2, // set_laser_pin_out(0x01) ON + disable_laser() + DA1=0 (RTC5 Laser Connector PinOut 1)
        LaserPinOut2_GateOff   = 3, // set_laser_pin_out(0x02) ON + disable_laser() + DA1=0 (RTC5 Laser Connector PinOut 2)
        DigitalIO_Bit0_1       = 4, // write_io_port_mask(0x0003, 0x0003) + disable_laser() + DA1=0 (Extension 1 Digital Out 0 & 1)
        GateOn_ZeroPower       = 5  // enable_laser() + write_da_x_list(1, 0) + DA1=0 (LASERON gate active at 0 W power)
    };

    struct PilotTestOptions {
        int repeatCount = 5;
        double squareSizeMm = 30.0;
        double markSpeedMmPerSec = 25.0; // Physical build-plate speed in mm/s
        PilotBeamMode pilotMode = PilotBeamMode::LaserPinOut1_2_GateOff;
        UINT laserMode = 1;              // RTC5 set_laser_mode: 1=YAG1, 4=Fiber/CW Mode 4, 6=Fiber Mode 6
        UINT laserControl = 0x18;        // RTC5 set_laser_control: 0x18=Active-LOW (Bits 3&4), 0x00=Active-HIGH
    };

    bool startPilotSquareTest(const PilotTestOptions& opts);
    bool startPilotSquareTest(int repeatCount, double squareSizeMm, double markSpeedMmPerSec);
    void stopPilotSquareTest();
    bool isPilotTestRunning() const { return mPilotTestRunning.load(); }
    
    // Configuration
    void setLaserPower(UINT power);
    void setSpeeds(double markSpeed, double jumpSpeed);
    void setWobble(bool enable, UINT amplitude, double frequency);
    
    // Status & Monitoring
    void updateStatusDisplay(QLCDNumber* display, QLabel* errorLabel);
    Scanner::ScannerStatus getStatus();
    
    // Layer tracking
    int layersProcessed() const { return mLayersProcessed; }
    void resetLayerCount() { mLayersProcessed = 0; }
    int maxPilotLayers() const { return MAX_PILOT_LAYERS; }

    // Add this line:
    void emitLogMessage(const QString& msg);
signals:
    void layerCompleted(int layerNumber);
    void scannerError(UINT errorCode, const QString& message);
    void statusMessage(const QString& msg);
    void errorMessage(const QString& msg);
    void logMessage(const QString& msg);
    void pilotTestProgress(int currentSquare, int totalSquares);
    void pilotTestFinished(bool success, const QString& summary);

private:
    Scanner* mScanner;
    QTextEdit* mLogWidget;
    int mLayersProcessed;

    // Isolated pilot-mode scanner test worker state
    std::thread mPilotTestThread;
    std::mutex mPilotTestMutex;
    std::atomic<bool> mPilotTestRunning{false};
    std::atomic<bool> mPilotAbortRequested{false};
    void pilotSquareWorkerFunc(PilotTestOptions opts);
    
    static constexpr int MAX_PILOT_LAYERS = 20;
    
    void log(const QString& message);
    void handleError();
};

#endif // SCANNERCONTROLLER_H
