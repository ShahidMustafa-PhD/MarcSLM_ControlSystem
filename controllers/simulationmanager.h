#pragma once
// ============================================================================
// simulationmanager.h - Hardware-bypassed .marc v2 simulation / test executor.
// ============================================================================
// Loads, CRC-verifies, validates, and steps through .marc v2 builds with ZERO
// scanner or OPC UA involvement. This class deliberately includes NEITHER
// scanner/Scanner.h NOR opcserver/opcserverua.h, so by construction no galvo
// board can be initialized, no laser can be armed, and no PLC command can be
// issued while simulation is active.
// ============================================================================

#include <QObject>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "io/MarcFormatV2.hpp"
#include "io/marcv2jobvalidator.h"

class SimulationManager : public QObject {
    Q_OBJECT

public:
    enum class State { Idle, Loading, Verifying, Ready, Running, Paused, Stopping, Error };
    Q_ENUM(State)

    enum class Verbosity { Summary, PerBlockDetailed, FullVerbose };
    enum class Pacing { Instant, DelayPerLayerMs, SingleLayerStep };

    explicit SimulationManager(QObject* parent = nullptr);
    ~SimulationManager() override;

    // GUI-thread entry points.
    void loadAndVerify(const QString& marcPath);
    void run();
    void pause();
    void resume();
    void stepNextLayer();
    void stop();
    void generateSvgs(const QString& marcPath, const QString& outputDir);

    void setPacing(Pacing p, int delayMs = 0);
    void setVerbosity(Verbosity v);
    bool isActive() const;
    State state() const { return mState.load(); }

signals:
    void stateChanged(int state);
    void logLine(const QString& line);
    void loadProgress(int percent);
    void layerProgress(int currentLayer, int totalLayers, float zHeightMm);
    void finished(bool success, const QString& summary);

private:
    enum class Command { None, LoadAndVerify, Run, GenerateSvgs };

    void workerMain();
    void doLoadAndVerify();
    void doRun();
    void doGenerateSvgs();
    bool processOneLayer(uint32_t layerIdx, int totalLayers);
    void emitLog(const QString& line);

    // Threading & command dispatch.
    std::thread mWorker;
    std::mutex mMutex;
    std::condition_variable mCv;
    Command mCommand = Command::None;

    // Control flags (atomics, polled by the worker).
    std::atomic<State> mState{State::Idle};
    std::atomic<bool> mShuttingDown{false};
    std::atomic<bool> mStopRequested{false};
    std::atomic<bool> mPauseRequested{false};
    std::atomic<bool> mPaused{false};
    std::atomic<bool> mStepRequested{false};
    std::atomic<Pacing> mPacing{Pacing::Instant};
    std::atomic<int> mDelayMs{0};
    std::atomic<int> mVerbosity{static_cast<int>(Verbosity::Summary)};

    // Request payload (guarded by mMutex).
    QString mMarcPath;
    QString mSvgOutDir;

    // Worker-owned, accessed only on the worker thread.
    std::unique_ptr<Marc::MarcV2Reader> mReader;
    Marc::MachineSafetyLimits mLimits;
    Marc::MarcV2JobValidator mValidator;
};
