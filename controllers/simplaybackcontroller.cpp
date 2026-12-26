#include "simplaybackcontroller.h"
#include "io/thermalsegmentpalette.h"

#include <QMetaType>

#include <algorithm>
#include <cmath>

namespace {

std::string readFixedChars(const char* src, std::size_t maxLen) {
    std::string s;
    s.reserve(maxLen);
    for (std::size_t i = 0; i < maxLen; ++i) {
        if (src[i] == '\0') break;
        s.push_back(src[i]);
    }
    return s;
}

const char* geometryCategoryLabel(Marc::GeometryCategory cat) noexcept {
    using Marc::GeometryCategory;
    switch (cat) {
        case GeometryCategory::Hatch:    return "Hatch";
        case GeometryCategory::Polyline: return "Polyline";
        case GeometryCategory::Polygon:  return "Polygon";
        case GeometryCategory::Point:    return "Point";
        case GeometryCategory::Circle:   return "Circle";
        default:                         return "Vector";
    }
}

} // namespace

SimPlaybackController::SimPlaybackController(QObject* parent)
    : QObject(parent) {
    qRegisterMetaType<sim::SimJobInfo>("sim::SimJobInfo");
    qRegisterMetaType<sim::SimTelemetrySnapshot>("sim::SimTelemetrySnapshot");
    qRegisterMetaType<std::shared_ptr<const sim::CompiledLayerPlayback>>(
        "std::shared_ptr<const sim::CompiledLayerPlayback>");
    qRegisterMetaType<std::vector<sim::Tier1LayerStrata>>(
        "std::vector<sim::Tier1LayerStrata>");

    m_frameTimer.setInterval(16); // ~60 FPS physics & render clock
    connect(&m_frameTimer, &QTimer::timeout, this, &SimPlaybackController::onFrameTick);
    m_telemetryThrottleClock.start();

    m_workerThread = std::thread(&SimPlaybackController::workerLoop, this);
}

SimPlaybackController::~SimPlaybackController() {
    m_frameTimer.stop();
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_shuttingDown.store(true);
        m_epoch.fetch_add(1);
    }
    m_cv.notify_all();
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
}

void SimPlaybackController::setState(State s) {
    if (m_state != s) {
        m_state = s;
        emit stateChanged(static_cast<int>(m_state));
    }
}

void SimPlaybackController::setSpeedMultiplier(double multiplier) {
    m_speedMultiplier = (std::max)(0.1, (std::min)(5000.0, multiplier));
    if (m_activeLayer) {
        evaluateFrameAtTime(static_cast<float>(m_layerSimTimeSec), /*forceTelemetry=*/true);
    }
}

void SimPlaybackController::setVerbosity(Verbosity v) {
    m_verbosity = v;
    m_throttledNoticeLogged = false;
}

void SimPlaybackController::loadFile(const QString& marcPath) {
    if (marcPath.isEmpty()) return;

    m_frameTimer.stop();
    m_activeLayer.reset();
    m_lookaheadQueue.clear();
    m_hasJob = false;
    m_layerSimTimeSec = 0.0;
    m_completedLayersSimTimeSec = 0.0;
    m_elapsedWallTimeSec = 0.0;
    m_currentLayerIdx = 0;
    m_inRecoaterPause = false;
    m_throttledNoticeLogged = false;

    emit tier1Cleared();
    emit loadProgress(5);
    setState(State::Loading);

    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_epoch.fetch_add(1);
        m_taskKind = WorkerTaskKind::OpenFile;
        m_taskFilePath = marcPath;
        m_guiBufferedCount = 0;
    }
    m_cv.notify_all();
}

void SimPlaybackController::play() {
    if (!m_hasJob || !m_activeLayer) return;

    // If already at the end of the final layer, restart from Layer 0 cleanly
    if (m_currentLayerIdx + 1 >= m_jobInfo.totalLayers &&
        m_layerSimTimeSec >= static_cast<double>(m_activeLayer->totalDurationSec)) {
        m_autoPlayAfterSeek = true;
        seekToLayer(0);
        return;
    }

    m_frameClock.restart();
    if (!m_frameTimer.isActive()) {
        m_frameTimer.start();
    }
    setState(State::Playing);
    emit logLine(QString("SIM: Playback running at %1x physical scan speed (Layer %2/%3).")
                     .arg(m_speedMultiplier, 0, 'f', (m_speedMultiplier < 10.0 ? 1 : 0))
                     .arg(m_currentLayerIdx + 1)
                     .arg(m_jobInfo.totalLayers));
    evaluateFrameAtTime(static_cast<float>(m_layerSimTimeSec), /*forceTelemetry=*/true);
}

void SimPlaybackController::pause() {
    if (m_state != State::Playing) return;
    m_frameTimer.stop();
    setState(State::Paused);
    emit logLine(QString("SIM: Playback paused at Layer %1/%2 (t = %3 s).")
                     .arg(m_currentLayerIdx + 1)
                     .arg(m_jobInfo.totalLayers)
                     .arg(m_layerSimTimeSec, 0, 'f', 3));
    evaluateFrameAtTime(static_cast<float>(m_layerSimTimeSec), /*forceTelemetry=*/true);
}

void SimPlaybackController::stopAndReset() {
    m_frameTimer.stop();
    m_inRecoaterPause = false;
    m_autoPlayAfterSeek = false;
    if (!m_hasJob) {
        setState(State::Idle);
        return;
    }
    emit logLine("SIM: Resetting simulation to Layer 1.");
    seekToLayer(0);
}

void SimPlaybackController::stepNextBlock() {
    if (!m_hasJob || !m_activeLayer) return;
    if (m_state == State::Playing) {
        pause();
    }

    const auto& segs = m_activeLayer->segments;
    const auto& blocks = m_activeLayer->blocks;
    if (segs.empty() || blocks.empty()) {
        stepNextLayer();
        return;
    }

    // Find active segment at current layer time
    auto it = std::upper_bound(
        segs.begin(), segs.end(), static_cast<float>(m_layerSimTimeSec),
        [](float t, const sim::SimSegment& s) { return t < s.startTimeSec + s.durationSec; });

    if (it == segs.end()) {
        stepNextLayer();
        return;
    }

    const uint32_t curBlock = it->blockIdx;
    if (curBlock + 1 < blocks.size()) {
        const uint32_t nextFirstSeg = blocks[curBlock + 1].firstSegmentIdx;
        if (nextFirstSeg < segs.size()) {
            m_layerSimTimeSec = static_cast<double>(segs[nextFirstSeg].startTimeSec);
            logBlockTransitionsUpTo(nextFirstSeg);
        } else {
            m_layerSimTimeSec = static_cast<double>(m_activeLayer->totalDurationSec);
        }
    } else {
        m_layerSimTimeSec = static_cast<double>(m_activeLayer->totalDurationSec);
    }

    setState(State::Paused);
    evaluateFrameAtTime(static_cast<float>(m_layerSimTimeSec), /*forceTelemetry=*/true);
}

void SimPlaybackController::stepNextLayer() {
    if (!m_hasJob || !m_activeLayer) return;
    if (m_state == State::Playing) {
        m_frameTimer.stop();
    }

    // If current layer is not finished, jump to end of current layer or advance directly to next layer
    if (m_currentLayerIdx + 1 < m_jobInfo.totalLayers) {
        commitCompletedLayerToTier1(*m_activeLayer);
        m_completedLayersSimTimeSec += static_cast<double>(m_activeLayer->totalDurationSec);

        if (!m_lookaheadQueue.empty() &&
            m_lookaheadQueue.front()->layerIndex == m_currentLayerIdx + 1) {
            auto nextLayer = m_lookaheadQueue.front();
            m_lookaheadQueue.pop_front();
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                if (m_guiBufferedCount > 0) --m_guiBufferedCount;
            }
            m_cv.notify_all();
            applyActiveLayer(std::move(nextLayer));
            setState(State::Paused);
        } else {
            m_autoPlayAfterSeek = false;
            seekToLayer(m_currentLayerIdx + 1);
        }
    } else {
        m_layerSimTimeSec = static_cast<double>(m_activeLayer->totalDurationSec);
        setState(State::Paused);
        evaluateFrameAtTime(static_cast<float>(m_layerSimTimeSec), /*forceTelemetry=*/true);
    }
}

void SimPlaybackController::seekToLayer(uint32_t targetLayerIdx) {
    if (!m_hasJob || m_jobInfo.totalLayers == 0) return;
    const uint32_t clamped = (std::min)(targetLayerIdx, m_jobInfo.totalLayers - 1u);

    m_frameTimer.stop();
    m_inRecoaterPause = false;
    m_lookaheadQueue.clear();
    m_layerSimTimeSec = 0.0;
    m_completedLayersSimTimeSec = 0.0;
    setState(State::Seeking);
    emit tier1Cleared();

    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_epoch.fetch_add(1);
        m_taskKind = WorkerTaskKind::SeekToLayer;
        m_taskTargetLayer = clamped;
        m_guiBufferedCount = 0;
    }
    m_cv.notify_all();
}

void SimPlaybackController::requestStreamFrom(uint32_t nextLayerIdx) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_workerStreamCursor = nextLayerIdx;
        m_taskKind = WorkerTaskKind::StreamNext;
    }
    m_cv.notify_all();
}

void SimPlaybackController::commitCompletedLayerToTier1(const sim::CompiledLayerPlayback& completed) {
    if (m_jobInfo.tier1Stride > 1u && (completed.layerIndex % m_jobInfo.tier1Stride) != 0u) {
        return;
    }
    if (completed.tier1Strata.wireVertices.empty() && completed.tier1Strata.quadVertices.empty()) {
        return;
    }
    std::vector<sim::Tier1LayerStrata> single;
    single.push_back(completed.tier1Strata);
    emit tier1StrataAppended(single);
}

void SimPlaybackController::applyActiveLayer(std::shared_ptr<const sim::CompiledLayerPlayback> layer) {
    m_activeLayer = std::move(layer);
    if (!m_activeLayer) return;

    m_currentLayerIdx = m_activeLayer->layerIndex;
    m_layerSimTimeSec = 0.0;
    m_lastLoggedBlockIdx = 0xFFFFFFFFu;

    emit activeLayerChanged(m_activeLayer);
    emit layerProgress(static_cast<int>(m_currentLayerIdx),
                       static_cast<int>(m_jobInfo.totalLayers),
                       m_activeLayer->zHeightMm);

    emit logLine(QString("SIM: Layer %1/%2 | Z = %3 mm | dZ = %4 mm | Blocks = %5 | ScanTime = %6 s")
                     .arg(m_currentLayerIdx + 1)
                     .arg(m_jobInfo.totalLayers)
                     .arg(static_cast<double>(m_activeLayer->zHeightMm), 0, 'f', 3)
                     .arg(static_cast<double>(m_activeLayer->layerThicknessMm), 0, 'f', 3)
                     .arg(m_activeLayer->blocks.size())
                     .arg(static_cast<double>(m_activeLayer->totalDurationSec), 0, 'f', 2));

    evaluateFrameAtTime(0.0f, /*forceTelemetry=*/true);
}

void SimPlaybackController::logBlockTransitionsUpTo(uint32_t segIdx) {
    if (!m_activeLayer || m_verbosity != Verbosity::PerBlockDetail) return;

    if (m_speedMultiplier >= 25.0) {
        if (!m_throttledNoticeLogged) {
            m_throttledNoticeLogged = true;
            emit logLine("SIM: Per-block log output auto-throttled while speed multiplier >= 25x to preserve 60 FPS UI.");
        }
        return;
    }

    if (m_activeLayer->segments.empty()) return;
    const uint32_t clampedSeg = (std::min)(segIdx, static_cast<uint32_t>(m_activeLayer->segments.size() - 1));
    const uint32_t targetBlock = m_activeLayer->segments[clampedSeg].blockIdx;
    if (targetBlock == m_lastLoggedBlockIdx || targetBlock >= m_activeLayer->blocks.size()) {
        return;
    }

    const uint32_t startBlk = (m_lastLoggedBlockIdx == 0xFFFFFFFFu) ? targetBlock : (m_lastLoggedBlockIdx + 1u);
    // Cap per-frame block logs to at most 4 lines per frame
    const uint32_t firstToLog = (targetBlock > startBlk + 3u) ? (targetBlock - 3u) : startBlk;
    for (uint32_t bi = firstToLog; bi <= targetBlock && bi < m_activeLayer->blocks.size(); ++bi) {
        const sim::SimBlockMeta& bm = m_activeLayer->blocks[bi];
        emit logLine(QString("SIM:   [Block #%1] Part %2 ('%3') | %4 (%5) | P=%6 W | Vscan=%7 mm/s | Vjump=%8 mm/s")
                         .arg(bm.scanOrder)
                         .arg(bm.partId)
                         .arg(QString::fromStdString(bm.partName))
                         .arg(QString::fromStdString(bm.segmentLabel))
                         .arg(geometryCategoryLabel(bm.category))
                         .arg(static_cast<double>(bm.laserPowerW), 0, 'f', 1)
                         .arg(static_cast<double>(bm.scanSpeedMmS), 0, 'f', 0)
                         .arg(static_cast<double>(bm.jumpSpeedMmS), 0, 'f', 0));
    }
    m_lastLoggedBlockIdx = targetBlock;
}

void SimPlaybackController::onFrameTick() {
    if (m_state != State::Playing || !m_activeLayer) return;

    const qint64 nsec = m_frameClock.nsecsElapsed();
    m_frameClock.restart();
    const double dtReal = (std::max)(0.0, (std::min)(0.05, static_cast<double>(nsec) * 1e-9));
    m_elapsedWallTimeSec += dtReal;

    // Optional brief recoater visual sweep between layers (active when multiplier <= 100x)
    if (m_inRecoaterPause) {
        m_recoaterElapsedRealSec += dtReal;
        constexpr double kRecoaterSweepRealSec = 0.12;
        if (m_recoaterElapsedRealSec < kRecoaterSweepRealSec) {
            sim::SimFrameRenderState recoaterFrame{};
            recoaterFrame.layerIndex = m_currentLayerIdx;
            recoaterFrame.zHeightMm = m_activeLayer->zHeightMm;
            recoaterFrame.revealedMarkVertices = static_cast<uint32_t>(m_activeLayer->markVertices.size());
            recoaterFrame.revealedJumpVertices = static_cast<uint32_t>(m_activeLayer->jumpVertices.size());
            recoaterFrame.recoaterActive = true;
            recoaterFrame.recoaterProgress = static_cast<float>(m_recoaterElapsedRealSec / kRecoaterSweepRealSec);
            emit frameUpdated(recoaterFrame);
            return;
        }
        m_inRecoaterPause = false;
    }

    double remainingSimAdvance = dtReal * m_speedMultiplier;
    int layersAdvancedThisFrame = 0;
    constexpr int kMaxLayersPerFrame = 8;

    while (remainingSimAdvance > 0.0 && m_activeLayer && layersAdvancedThisFrame < kMaxLayersPerFrame) {
        const double layerDur = static_cast<double>(m_activeLayer->totalDurationSec);
        const double timeLeftInLayer = (std::max)(0.0, layerDur - m_layerSimTimeSec);

        if (remainingSimAdvance < timeLeftInLayer) {
            m_layerSimTimeSec += remainingSimAdvance;
            remainingSimAdvance = 0.0;
            break;
        }

        // Current layer finishes!
        m_layerSimTimeSec = layerDur;
        remainingSimAdvance -= timeLeftInLayer;

        if (m_currentLayerIdx + 1 >= m_jobInfo.totalLayers) {
            // Final layer of build completed!
            commitCompletedLayerToTier1(*m_activeLayer);
            m_completedLayersSimTimeSec += layerDur;
            evaluateFrameAtTime(static_cast<float>(layerDur), /*forceTelemetry=*/true);
            m_frameTimer.stop();
            setState(State::Ready);
            const QString summary = QString("Simulation complete (%1 layers, simulated laser time %2 s)")
                                        .arg(m_jobInfo.totalLayers)
                                        .arg(m_completedLayersSimTimeSec, 0, 'f', 1);
            emit logLine("SIM: [OK] " + summary);
            emit finished(true, summary);
            return;
        }

        // Check if lookahead queue has next layer ready
        if (m_lookaheadQueue.empty() ||
            m_lookaheadQueue.front()->layerIndex != m_currentLayerIdx + 1) {
            // Wait cleanly at end of current layer for background I/O (zero UI freeze)
            evaluateFrameAtTime(static_cast<float>(layerDur), /*forceTelemetry=*/false);
            return;
        }

        commitCompletedLayerToTier1(*m_activeLayer);
        m_completedLayersSimTimeSec += layerDur;

        auto nextLayer = m_lookaheadQueue.front();
        m_lookaheadQueue.pop_front();
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_guiBufferedCount > 0) --m_guiBufferedCount;
        }
        m_cv.notify_all();

        if (m_speedMultiplier <= 100.0 && layersAdvancedThisFrame == 0) {
            // Show brief recoater blade sweep before revealing new layer
            applyActiveLayer(std::move(nextLayer));
            m_inRecoaterPause = true;
            m_recoaterElapsedRealSec = 0.0;
            return;
        }

        applyActiveLayer(std::move(nextLayer));
        ++layersAdvancedThisFrame;
    }

    evaluateFrameAtTime(static_cast<float>(m_layerSimTimeSec), /*forceTelemetry=*/false);
}

void SimPlaybackController::evaluateFrameAtTime(float layerTimeSec, bool forceTelemetry) {
    if (!m_activeLayer) return;

    sim::SimFrameRenderState frame{};
    frame.layerIndex = m_activeLayer->layerIndex;
    frame.zHeightMm = m_activeLayer->zHeightMm;
    const float z = m_activeLayer->zHeightMm;

    const auto& segs = m_activeLayer->segments;
    const auto& blocks = m_activeLayer->blocks;

    if (segs.empty()) {
        emit frameUpdated(frame);
        return;
    }

    uint32_t activeSegIdx = 0;
    float segU = 1.0f;

    if (layerTimeSec <= 0.0f) {
        activeSegIdx = 0;
        segU = 0.0f;
    } else if (layerTimeSec >= m_activeLayer->totalDurationSec) {
        activeSegIdx = static_cast<uint32_t>(segs.size() - 1);
        segU = 1.0f;
    } else {
        auto it = std::upper_bound(
            segs.begin(), segs.end(), layerTimeSec,
            [](float t, const sim::SimSegment& s) { return t < s.startTimeSec + s.durationSec; });
        if (it == segs.end()) {
            activeSegIdx = static_cast<uint32_t>(segs.size() - 1);
            segU = 1.0f;
        } else {
            activeSegIdx = static_cast<uint32_t>(std::distance(segs.begin(), it));
            const float dt = (std::max)(it->durationSec, 1e-6f);
            segU = (std::max)(0.0f, (std::min)(1.0f, (layerTimeSec - it->startTimeSec) / dt));
        }
    }

    logBlockTransitionsUpTo(activeSegIdx);

    const sim::SimSegment& curSeg = segs[activeSegIdx];
    const bool isJump = (curSeg.flags & sim::SIM_SEG_FLAG_JUMP) != 0u;
    const bool isPoint = (curSeg.flags & sim::SIM_SEG_FLAG_POINT) != 0u;
    const bool isSupport = (curSeg.flags & sim::SIM_SEG_FLAG_SUPPORT) != 0u;

    if (activeSegIdx > 0) {
        frame.revealedMarkVertices = segs[activeSegIdx - 1].markVertexEnd;
        frame.revealedJumpVertices = segs[activeSegIdx - 1].jumpVertexEnd;
    } else {
        frame.revealedMarkVertices = 0;
        frame.revealedJumpVertices = 0;
    }

    const float tipX = curSeg.x0 + segU * (curSeg.x1 - curSeg.x0);
    const float tipY = curSeg.y0 + segU * (curSeg.y1 - curSeg.y0);

    if (segU >= 0.9999f) {
        frame.revealedMarkVertices = curSeg.markVertexEnd;
        frame.revealedJumpVertices = curSeg.jumpVertexEnd;
    } else if (segU > 0.0001f) {
        if (isJump) {
            frame.hasPartialJump = true;
            const uint32_t fbits = (1u << sim::SIM_JUMP_SEGMENT_BIT) |
                                   (isSupport ? (1u << sim::SIM_SUPPORT_HIDE_BIT) : 0u);
            frame.partialJumpA = sim::SimLineVertex{curSeg.x0, curSeg.y0, z, curSeg.rgba, fbits};
            frame.partialJumpB = sim::SimLineVertex{tipX, tipY, z, curSeg.rgba, fbits};
        } else if (!isPoint) {
            frame.hasPartialMark = true;
            const uint32_t fbits = (1u << curSeg.segmentBit) |
                                   (isSupport ? (1u << sim::SIM_SUPPORT_HIDE_BIT) : 0u);
            frame.partialMarkA = sim::SimLineVertex{curSeg.x0, curSeg.y0, z, curSeg.rgba, fbits};
            frame.partialMarkB = sim::SimLineVertex{tipX, tipY, z, curSeg.rgba, fbits};
        }
    }

    frame.hasLaserSpot = (layerTimeSec > 0.0f && layerTimeSec < m_activeLayer->totalDurationSec) ||
                         (m_state == State::Paused);
    frame.isLasing = !isJump;
    frame.isPointExposure = isPoint;
    frame.laserX = tipX;
    frame.laserY = tipY;
    frame.laserZ = z;

    // Build short glowing hot-trail along last ~4.5 mm of melted path behind active laser tip
    if (frame.hasLaserSpot && frame.isLasing && !isPoint) {
        constexpr float kMaxTrailMm = 4.5f;
        float remMm = kMaxTrailMm;
        frame.hotTrailVertices.reserve(16);

        auto pushTrailSeg = [&](float ax, float ay, float bx, float by, float alphaHead, float alphaTail) {
            const uint8_t aH = static_cast<uint8_t>((std::max)(0.0f, (std::min)(255.0f, alphaHead * 255.0f)));
            const uint8_t aT = static_cast<uint8_t>((std::max)(0.0f, (std::min)(255.0f, alphaTail * 255.0f)));
            // White-orange hot tail -> bright orange-red
            const uint32_t colTail = marc::packRgba(255, 110, 30, aT);
            const uint32_t colHead = marc::packRgba(255, 225, 150, aH);
            frame.hotTrailVertices.push_back(sim::SimLineVertex{ax, ay, z + 0.008f, colTail, 0u});
            frame.hotTrailVertices.push_back(sim::SimLineVertex{bx, by, z + 0.008f, colHead, 0u});
        };

        // Current partial segment first
        {
            const float dx = tipX - curSeg.x0;
            const float dy = tipY - curSeg.y0;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len > 1e-4f) {
                const float take = (std::min)(len, remMm);
                const float frac = take / len;
                const float sx = tipX - dx * frac;
                const float sy = tipY - dy * frac;
                const float aHead = 0.95f;
                const float aTail = 0.95f * (1.0f - take / kMaxTrailMm);
                pushTrailSeg(sx, sy, tipX, tipY, aHead, aTail);
                remMm -= take;
            }
        }

        // Walk up to 6 preceding segments while still continuous / lasing
        int backSteps = 0;
        uint32_t idx = activeSegIdx;
        while (remMm > 0.05f && idx > 0 && backSteps < 6) {
            --idx;
            ++backSteps;
            const sim::SimSegment& ps = segs[idx];
            if ((ps.flags & (sim::SIM_SEG_FLAG_JUMP | sim::SIM_SEG_FLAG_POINT)) != 0u) break;
            const float dx = ps.x1 - ps.x0;
            const float dy = ps.y1 - ps.y0;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len <= 1e-4f) continue;
            const float aHead = 0.95f * (remMm / kMaxTrailMm);
            const float take = (std::min)(len, remMm);
            const float frac = take / len;
            const float sx = ps.x1 - dx * frac;
            const float sy = ps.y1 - dy * frac;
            remMm -= take;
            const float aTail = 0.95f * (remMm / kMaxTrailMm);
            pushTrailSeg(sx, sy, ps.x1, ps.y1, aHead, aTail);
        }
    }

    emit frameUpdated(frame);

    // Emit HUD telemetry at ~30 Hz (every 33 ms) or whenever forced
    if (forceTelemetry || m_telemetryThrottleClock.elapsed() >= 33) {
        m_telemetryThrottleClock.restart();
        sim::SimTelemetrySnapshot snap{};
        snap.hasJob = m_hasJob;
        snap.isPlaying = (m_state == State::Playing);
        snap.isLasing = frame.isLasing && frame.hasLaserSpot;
        snap.isPointExposure = isPoint;
        snap.layerIndex = m_activeLayer->layerIndex;
        snap.totalLayers = m_jobInfo.totalLayers;
        snap.zHeightMm = m_activeLayer->zHeightMm;
        snap.layerThicknessMm = m_activeLayer->layerThicknessMm;
        snap.speedMultiplier = m_speedMultiplier;
        snap.layerSimTimeSec = static_cast<double>(layerTimeSec);
        snap.layerTotalTimeSec = static_cast<double>(m_activeLayer->totalDurationSec);
        snap.cumulativeSimTimeSec = m_completedLayersSimTimeSec + static_cast<double>(layerTimeSec);
        snap.elapsedWallTimeSec = m_elapsedWallTimeSec;
        snap.laserX = tipX;
        snap.laserY = tipY;

        if (curSeg.blockIdx < blocks.size()) {
            const sim::SimBlockMeta& bm = blocks[curSeg.blockIdx];
            snap.laserPowerW = snap.isLasing ? bm.laserPowerW : 0.0f;
            snap.scanSpeedMmS = bm.scanSpeedMmS;
            snap.jumpSpeedMmS = bm.jumpSpeedMmS;
            snap.focusMm = bm.focusMm;
            snap.vedJPerMm3 = bm.vedJPerMm3;
            snap.laserMode = bm.laserMode;
            snap.partId = bm.partId;
            snap.partName = QString::fromStdString(bm.partName);
            snap.paramSetId = bm.paramSetId;
            snap.segmentLabel = QString::fromStdString(bm.segmentLabel);
            snap.segmentColorHex = QString::fromStdString(bm.segmentColorHex);
            snap.categoryName = QString::fromLatin1(geometryCategoryLabel(bm.category));
            snap.effectiveScanSpeedMmS = static_cast<double>(
                snap.isLasing ? bm.scanSpeedMmS : bm.jumpSpeedMmS) * m_speedMultiplier;
        }

        emit telemetryUpdated(snap);
    }
}

// ============================================================================
// Background Worker Thread Slots (Queued to GUI Thread)
// ============================================================================

void SimPlaybackController::onWorkerJobOpened(uint64_t epoch,
                                              bool ok,
                                              const QString& errMsg,
                                              const sim::SimJobInfo& info) {
    if (epoch != m_epoch.load()) return;

    if (!ok) {
        m_hasJob = false;
        setState(State::Error);
        emit logLine(QString("ERROR: %1").arg(errMsg));
        emit finished(false, errMsg);
        return;
    }

    m_hasJob = true;
    m_jobInfo = info;
    emit loadProgress(100);
    emit jobLoaded(m_jobInfo);
    emit logLine(QString("SIM: [OK] Loaded .marc v2 '%1' | %2 layers | %3 parts | %4 param sets | Bed %5 x %6 mm")
                     .arg(info.filePath)
                     .arg(info.totalLayers)
                     .arg(info.partCount)
                     .arg(info.paramSetCount)
                     .arg(static_cast<double>(info.bedWidthMm), 0, 'f', 0)
                     .arg(static_cast<double>(info.bedDepthMm), 0, 'f', 0));

    // Immediately kick off streaming from Layer 0
    requestStreamFrom(0);
}

void SimPlaybackController::onWorkerLookaheadLayer(
    uint64_t epoch,
    std::shared_ptr<const sim::CompiledLayerPlayback> compiled) {
    if (epoch != m_epoch.load() || !compiled) return;

    if (!m_activeLayer) {
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_guiBufferedCount > 0) --m_guiBufferedCount;
        }
        m_cv.notify_all();
        applyActiveLayer(std::move(compiled));
        if (m_state == State::Loading || m_state == State::Verifying || m_state == State::Seeking) {
            setState(State::Ready);
        }
        return;
    }

    m_lookaheadQueue.push_back(std::move(compiled));
}

void SimPlaybackController::onWorkerSeekStrataBatch(
    uint64_t epoch,
    const std::vector<sim::Tier1LayerStrata>& batch) {
    if (epoch != m_epoch.load() || batch.empty()) return;
    emit tier1StrataAppended(batch);
}

void SimPlaybackController::onWorkerSeekCompleted(
    uint64_t epoch,
    bool ok,
    const QString& errMsg,
    std::shared_ptr<const sim::CompiledLayerPlayback> targetLayer) {
    if (epoch != m_epoch.load()) return;

    if (!ok || !targetLayer) {
        setState(State::Error);
        emit logLine(QString("ERROR: Seek failed - %1").arg(errMsg));
        return;
    }

    const uint32_t nextIdx = targetLayer->layerIndex + 1u;
    applyActiveLayer(std::move(targetLayer));
    requestStreamFrom(nextIdx);

    if (m_autoPlayAfterSeek) {
        m_autoPlayAfterSeek = false;
        play();
    } else {
        setState(State::Paused);
    }
}

// ============================================================================
// Background I/O & Layer Compiler Thread
// ============================================================================

void SimPlaybackController::workerLoop() {
    for (;;) {
        WorkerTaskKind task = WorkerTaskKind::None;
        uint64_t epoch = 0;
        QString filePath;
        uint32_t targetLayer = 0;
        uint32_t streamIdx = 0;

        {
            std::unique_lock<std::mutex> lk(m_mutex);
            m_cv.wait(lk, [this] {
                if (m_shuttingDown.load()) return true;
                if (m_taskKind == WorkerTaskKind::OpenFile || m_taskKind == WorkerTaskKind::SeekToLayer) {
                    return true;
                }
                if (m_taskKind == WorkerTaskKind::StreamNext && m_reader &&
                    m_workerStreamCursor < m_reader->header().totalLayers &&
                    m_guiBufferedCount < 2u) {
                    return true;
                }
                return false;
            });

            if (m_shuttingDown.load()) break;

            epoch = m_epoch.load();
            task = m_taskKind;
            if (task == WorkerTaskKind::OpenFile) {
                filePath = m_taskFilePath;
                m_taskKind = WorkerTaskKind::None;
            } else if (task == WorkerTaskKind::SeekToLayer) {
                targetLayer = m_taskTargetLayer;
                m_taskKind = WorkerTaskKind::None;
            } else if (task == WorkerTaskKind::StreamNext) {
                streamIdx = m_workerStreamCursor++;
                ++m_guiBufferedCount;
                if (m_reader && m_workerStreamCursor >= m_reader->header().totalLayers) {
                    m_taskKind = WorkerTaskKind::None;
                }
            }
        }

        if (task == WorkerTaskKind::OpenFile) {
            emit logLine(QString("SIM: Opening and verifying .marc v2: %1").arg(filePath));
            auto reader = std::make_unique<Marc::MarcV2Reader>();
            if (!reader->open(filePath.toStdString(), /*verifyFullFileCrc=*/true)) {
                const QString err = QString::fromStdString(reader->lastError());
                QMetaObject::invokeMethod(
                    this, [this, epoch, err] { onWorkerJobOpened(epoch, false, err, sim::SimJobInfo{}); },
                    Qt::QueuedConnection);
                continue;
            }

            if (epoch != m_epoch.load()) continue;
            emit loadProgress(55);

            std::vector<std::string> errors;
            std::vector<std::string> warnings;
            if (!m_validator.validate(*reader, m_safetyLimits, errors, warnings)) {
                const QString err = errors.empty()
                    ? QString("Validation failed")
                    : QString::fromStdString(errors.front());
                for (const std::string& e : errors) {
                    emit logLine(QString("ERROR: %1").arg(QString::fromStdString(e)));
                }
                QMetaObject::invokeMethod(
                    this, [this, epoch, err] { onWorkerJobOpened(epoch, false, err, sim::SimJobInfo{}); },
                    Qt::QueuedConnection);
                continue;
            }
            for (const std::string& w : warnings) {
                emit logLine(QString("WARNING: %1").arg(QString::fromStdString(w)));
            }

            const Marc::MarcHeaderV2& hdr = reader->header();
            sim::SimJobInfo info{};
            info.filePath = filePath;
            info.printerId = QString::fromStdString(readFixedChars(hdr.printerId, sizeof(hdr.printerId)));
            info.materialId = QString::fromStdString(readFixedChars(hdr.materialId, sizeof(hdr.materialId)));
            info.slicerVersion = QString::fromStdString(readFixedChars(hdr.slicerVersion, sizeof(hdr.slicerVersion)));
            info.totalLayers = hdr.totalLayers;
            info.partCount = hdr.partCount;
            info.paramSetCount = hdr.paramSetCount;
            info.bedWidthMm = (hdr.bedWidth > 10.0f) ? hdr.bedWidth : 200.0f;
            info.bedDepthMm = (hdr.bedDepth > 10.0f) ? hdr.bedDepth : 200.0f;
            info.gasFlowAngleDeg = hdr.gasFlowAngleDeg;
            info.nominalLayerThicknessMm = (hdr.layerThickness > 1e-4f) ? hdr.layerThickness : 0.05f;
            if (!reader->layerIndex().empty()) {
                info.maxZHeightMm = reader->layerIndex().back().zHeight;
            }

            // Adaptive Tier-1 memory safeguard for massive multi-thousand-layer builds:
            // Estimate ~75 KB worst-case Tier-1 strata per layer; adjust tolerance & stride to stay < 128 MB
            const std::size_t estBytes = static_cast<std::size_t>(info.totalLayers) * 75ull * 1024ull;
            if (estBytes > MAX_TIER1_BUDGET_BYTES) {
                info.tier1Stride = static_cast<uint32_t>(
                    (estBytes + MAX_TIER1_BUDGET_BYTES - 1ull) / MAX_TIER1_BUDGET_BYTES);
                info.tier1SimplifyTolMm = 0.30f;
            } else if (info.totalLayers > 800u) {
                info.tier1Stride = 1u;
                info.tier1SimplifyTolMm = 0.22f;
            } else {
                info.tier1Stride = 1u;
                info.tier1SimplifyTolMm = 0.14f;
            }

            m_reader = std::move(reader);
            QMetaObject::invokeMethod(
                this, [this, epoch, info] { onWorkerJobOpened(epoch, true, QString(), info); },
                Qt::QueuedConnection);

        } else if (task == WorkerTaskKind::StreamNext) {
            if (!m_reader || epoch != m_epoch.load()) continue;

            Marc::LayerV2 rawLayer;
            if (!m_reader->readLayer(streamIdx, rawLayer)) {
                emit logLine(QString("ERROR: Layer %1 read failed: %2")
                                 .arg(streamIdx)
                                 .arg(QString::fromStdString(m_reader->lastError())));
                continue;
            }
            if (epoch != m_epoch.load()) continue;

            auto compiled = std::make_shared<sim::CompiledLayerPlayback>();
            sim::SimLayerCompiler::CompileOptions opts{};
            opts.perimeterSimplifyTolMm = (m_reader->header().totalLayers > 800u) ? 0.22f : 0.14f;
            opts.fallbackThicknessMm = (m_reader->header().layerThickness > 1e-4f)
                ? m_reader->header().layerThickness
                : 0.05f;
            std::string compErr;
            if (!sim::SimLayerCompiler::compileLayer(*m_reader, streamIdx, rawLayer, *compiled, opts, compErr)) {
                emit logLine(QString("ERROR: %1").arg(QString::fromStdString(compErr)));
                continue;
            }

            // Scale Tier-1 strata extrusion height if layer-stride subsampling is active
            if (m_reader->header().totalLayers > 0) {
                const std::size_t estBytes =
                    static_cast<std::size_t>(m_reader->header().totalLayers) * 75ull * 1024ull;
                if (estBytes > MAX_TIER1_BUDGET_BYTES) {
                    const uint32_t stride = static_cast<uint32_t>(
                        (estBytes + MAX_TIER1_BUDGET_BYTES - 1ull) / MAX_TIER1_BUDGET_BYTES);
                    if (stride > 1u) {
                        sim::SimLayerCompiler::extractTier1StrataOnly(
                            streamIdx, rawLayer, compiled->tier1Strata, 0.30f,
                            compiled->layerThicknessMm * static_cast<float>(stride));
                    }
                }
            }

            QMetaObject::invokeMethod(
                this,
                [this, epoch, compiled] { onWorkerLookaheadLayer(epoch, compiled); },
                Qt::QueuedConnection);

        } else if (task == WorkerTaskKind::SeekToLayer) {
            if (!m_reader || epoch != m_epoch.load()) continue;

            const uint32_t total = m_reader->header().totalLayers;
            if (targetLayer >= total) continue;

            const std::size_t estBytes = static_cast<std::size_t>(total) * 75ull * 1024ull;
            const uint32_t stride = (estBytes > MAX_TIER1_BUDGET_BYTES)
                ? static_cast<uint32_t>((estBytes + MAX_TIER1_BUDGET_BYTES - 1ull) / MAX_TIER1_BUDGET_BYTES)
                : 1u;
            const float tol = (stride > 1u) ? 0.30f : ((total > 800u) ? 0.22f : 0.14f);
            const float nomDz = (m_reader->header().layerThickness > 1e-4f)
                ? m_reader->header().layerThickness
                : 0.05f;

            // Rebuild Tier-1 growing part stack for layers 0 .. targetLayer - 1 in 32-layer batches
            std::vector<sim::Tier1LayerStrata> batch;
            batch.reserve(32);
            Marc::LayerV2 raw;
            bool cancelled = false;

            for (uint32_t li = 0; li < targetLayer; li += stride) {
                if (epoch != m_epoch.load() || m_shuttingDown.load()) {
                    cancelled = true;
                    break;
                }
                if (!m_reader->readLayer(li, raw)) {
                    const QString err = QString::fromStdString(m_reader->lastError());
                    QMetaObject::invokeMethod(
                        this, [this, epoch, err] { onWorkerSeekCompleted(epoch, false, err, nullptr); },
                        Qt::QueuedConnection);
                    cancelled = true;
                    break;
                }
                const float dz = (raw.header.layerThickness > 1e-4f ? raw.header.layerThickness : nomDz) *
                                 static_cast<float>(stride);
                sim::Tier1LayerStrata strata;
                sim::SimLayerCompiler::extractTier1StrataOnly(li, raw, strata, tol, dz);
                if (!strata.wireVertices.empty() || !strata.quadVertices.empty()) {
                    batch.push_back(std::move(strata));
                }
                if (batch.size() >= 32u) {
                    auto toSend = std::move(batch);
                    batch.clear();
                    batch.reserve(32);
                    QMetaObject::invokeMethod(
                        this, [this, epoch, toSend] { onWorkerSeekStrataBatch(epoch, toSend); },
                        Qt::QueuedConnection);
                }
            }
            if (cancelled) continue;

            if (!batch.empty()) {
                auto toSend = std::move(batch);
                QMetaObject::invokeMethod(
                    this, [this, epoch, toSend] { onWorkerSeekStrataBatch(epoch, toSend); },
                    Qt::QueuedConnection);
            }

            if (epoch != m_epoch.load()) continue;

            // Now read & compile the target active layer at full fidelity
            if (!m_reader->readLayer(targetLayer, raw)) {
                const QString err = QString::fromStdString(m_reader->lastError());
                QMetaObject::invokeMethod(
                    this, [this, epoch, err] { onWorkerSeekCompleted(epoch, false, err, nullptr); },
                    Qt::QueuedConnection);
                continue;
            }

            auto compiled = std::make_shared<sim::CompiledLayerPlayback>();
            sim::SimLayerCompiler::CompileOptions opts{};
            opts.perimeterSimplifyTolMm = tol;
            opts.fallbackThicknessMm = nomDz;
            std::string compErr;
            if (!sim::SimLayerCompiler::compileLayer(*m_reader, targetLayer, raw, *compiled, opts, compErr)) {
                const QString err = QString::fromStdString(compErr);
                QMetaObject::invokeMethod(
                    this, [this, epoch, err] { onWorkerSeekCompleted(epoch, false, err, nullptr); },
                    Qt::QueuedConnection);
                continue;
            }

            QMetaObject::invokeMethod(
                this, [this, epoch, compiled] { onWorkerSeekCompleted(epoch, true, QString(), compiled); },
                Qt::QueuedConnection);
        }
    }
}
