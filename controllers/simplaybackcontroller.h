#pragma once
// ============================================================================
// simplaybackcontroller.h - Hardware-free .marc v2 streaming physics playback
// ============================================================================
// Strictly decoupled from live machine control: includes ZERO scanner, RTC5,
// or OPC UA headers. Streams .marc v2 layers via a bounded 2-layer lookahead
// worker thread and drives a 60 Hz speed-multiplier physics clock on the UI
// thread for smooth 3D laser-melting visualization and live telemetry.
// ============================================================================

#include <QObject>
#include <QElapsedTimer>
#include <QString>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "controllers/simlayercompiler.h"
#include "io/MarcFormatV2.hpp"
#include "io/marcv2jobvalidator.h"

namespace sim {

struct SimJobInfo {
    QString filePath;
    QString printerId;
    QString materialId;
    QString slicerVersion;
    uint32_t totalLayers = 0;
    uint32_t partCount = 0;
    uint32_t paramSetCount = 0;
    float bedWidthMm = 200.0f;
    float bedDepthMm = 200.0f;
    float gasFlowAngleDeg = 90.0f;
    float nominalLayerThicknessMm = 0.05f;
    float maxZHeightMm = 0.0f;
    uint32_t tier1Stride = 1u;
    float tier1SimplifyTolMm = 0.15f;
};

struct SimTelemetrySnapshot {
    bool hasJob = false;
    bool isPlaying = false;
    bool isLasing = false;
    bool isPointExposure = false;

    uint32_t layerIndex = 0;      // 0-based
    uint32_t totalLayers = 0;
    float zHeightMm = 0.0f;
    float layerThicknessMm = 0.0f;

    float laserPowerW = 0.0f;
    float scanSpeedMmS = 0.0f;
    float jumpSpeedMmS = 0.0f;
    float focusMm = 0.0f;
    float vedJPerMm3 = 0.0f;
    uint32_t laserMode = 0;       // 0=CW, 1=Support, 2=Point

    uint32_t partId = 0;
    QString partName;
    uint32_t paramSetId = 0;
    QString segmentLabel;
    QString segmentColorHex;
    QString categoryName;

    double speedMultiplier = 1.0;
    double effectiveScanSpeedMmS = 0.0;
    double layerSimTimeSec = 0.0;
    double layerTotalTimeSec = 0.0;
    double cumulativeSimTimeSec = 0.0;
    double elapsedWallTimeSec = 0.0;

    float laserX = 0.0f;
    float laserY = 0.0f;
};

struct SimFrameRenderState {
    uint32_t layerIndex = 0;
    float zHeightMm = 0.0f;
    uint32_t revealedMarkVertices = 0;
    uint32_t revealedJumpVertices = 0;

    bool hasPartialMark = false;
    SimLineVertex partialMarkA{};
    SimLineVertex partialMarkB{};

    bool hasPartialJump = false;
    SimLineVertex partialJumpA{};
    SimLineVertex partialJumpB{};

    bool hasLaserSpot = false;
    bool isLasing = false;
    bool isPointExposure = false;
    float laserX = 0.0f;
    float laserY = 0.0f;
    float laserZ = 0.0f;

    bool recoaterActive = false;
    float recoaterProgress = 0.0f; // 0..1 across build plate

    std::vector<SimLineVertex> hotTrailVertices; // GL_LINES fading hot wake behind laser tip
};

} // namespace sim

Q_DECLARE_METATYPE(sim::SimJobInfo)
Q_DECLARE_METATYPE(sim::SimTelemetrySnapshot)
Q_DECLARE_METATYPE(std::shared_ptr<const sim::CompiledLayerPlayback>)
Q_DECLARE_METATYPE(std::vector<sim::Tier1LayerStrata>)

class SimPlaybackController : public QObject {
    Q_OBJECT

public:
    enum class State {
        Idle = 0,
        Loading,
        Verifying,
        Ready,
        Playing,
        Paused,
        Seeking,
        Error
    };
    Q_ENUM(State)

    enum class Verbosity {
        LayerSummary = 0,
        PerBlockDetail = 1
    };

    // Hard Tier-1 geometry budget (128 MB) to guarantee bounded memory on 1,500+ layer builds
    static constexpr std::size_t MAX_TIER1_BUDGET_BYTES = 128ull * 1024ull * 1024ull;

    explicit SimPlaybackController(QObject* parent = nullptr);
    ~SimPlaybackController() override;

    SimPlaybackController(const SimPlaybackController&) = delete;
    SimPlaybackController& operator=(const SimPlaybackController&) = delete;

    // GUI-thread control API
    void loadFile(const QString& marcPath);
    void play();
    void pause();
    void stopAndReset();
    void stepNextLayer();
    void stepNextBlock();
    void seekToLayer(uint32_t targetLayerIdx);

    void setSpeedMultiplier(double multiplier);
    double speedMultiplier() const noexcept { return m_speedMultiplier; }

    void setVerbosity(Verbosity v);
    Verbosity verbosity() const noexcept { return m_verbosity; }

    State state() const noexcept { return m_state; }
    bool hasLoadedJob() const noexcept { return m_hasJob; }
    bool isActive() const noexcept {
        return m_state == State::Loading || m_state == State::Verifying ||
               m_state == State::Playing || m_state == State::Paused ||
               m_state == State::Seeking;
    }
    const sim::SimJobInfo& jobInfo() const noexcept { return m_jobInfo; }
    uint32_t currentLayerIndex() const noexcept { return m_currentLayerIdx; }

signals:
    void stateChanged(int newState);
    void loadProgress(int percent);
    void logLine(const QString& message);
    void jobLoaded(const sim::SimJobInfo& info);
    void tier1Cleared();
    void tier1StrataAppended(const std::vector<sim::Tier1LayerStrata>& strataBatch);
    void activeLayerChanged(std::shared_ptr<const sim::CompiledLayerPlayback> layer);
    void frameUpdated(const sim::SimFrameRenderState& frameState);
    void telemetryUpdated(const sim::SimTelemetrySnapshot& telemetry);
    void layerProgress(int currentLayer, int totalLayers, float zHeightMm);
    void finished(bool success, const QString& summary);

private slots:
    void onFrameTick();
    void onWorkerJobOpened(uint64_t epoch, bool ok, const QString& errMsg, const sim::SimJobInfo& info);
    void onWorkerLookaheadLayer(uint64_t epoch, std::shared_ptr<const sim::CompiledLayerPlayback> compiled);
    void onWorkerSeekStrataBatch(uint64_t epoch, const std::vector<sim::Tier1LayerStrata>& batch);
    void onWorkerSeekCompleted(uint64_t epoch, bool ok, const QString& errMsg,
                               std::shared_ptr<const sim::CompiledLayerPlayback> targetLayer);

private:
    enum class WorkerTaskKind { None, OpenFile, StreamNext, SeekToLayer };

    void workerLoop();
    void requestStreamFrom(uint32_t nextLayerIdx);
    void setState(State s);
    void applyActiveLayer(std::shared_ptr<const sim::CompiledLayerPlayback> layer);
    void commitCompletedLayerToTier1(const sim::CompiledLayerPlayback& completed);
    void evaluateFrameAtTime(float layerTimeSec, bool forceTelemetry);
    void logBlockTransitionsUpTo(uint32_t segIdx);

    // GUI-thread playback state
    State m_state = State::Idle;
    bool m_hasJob = false;
    sim::SimJobInfo m_jobInfo{};
    double m_speedMultiplier = 10.0;
    Verbosity m_verbosity = Verbosity::LayerSummary;

    QTimer m_frameTimer;
    QElapsedTimer m_frameClock;
    QElapsedTimer m_telemetryThrottleClock;

    std::shared_ptr<const sim::CompiledLayerPlayback> m_activeLayer;
    std::deque<std::shared_ptr<const sim::CompiledLayerPlayback>> m_lookaheadQueue;
    uint32_t m_currentLayerIdx = 0;
    uint32_t m_lastLoggedBlockIdx = 0xFFFFFFFFu;
    bool m_throttledNoticeLogged = false;

    double m_layerSimTimeSec = 0.0;
    double m_completedLayersSimTimeSec = 0.0;
    double m_elapsedWallTimeSec = 0.0;
    bool m_inRecoaterPause = false;
    double m_recoaterElapsedRealSec = 0.0;
    bool m_autoPlayAfterSeek = false;

    // Background I/O worker synchronization
    std::thread m_workerThread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::atomic<bool> m_shuttingDown{false};
    std::atomic<uint64_t> m_epoch{1};

    WorkerTaskKind m_taskKind = WorkerTaskKind::None;
    QString m_taskFilePath;
    uint32_t m_taskTargetLayer = 0;
    uint32_t m_workerStreamCursor = 0;
    uint32_t m_guiBufferedCount = 0; // # of lookahead layers currently queued on GUI

    // Owned exclusively by m_workerThread
    std::unique_ptr<Marc::MarcV2Reader> m_reader;
    Marc::MachineSafetyLimits m_safetyLimits;
    Marc::MarcV2JobValidator m_validator;
};
