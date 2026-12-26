#include "simulationmanager.h"

#include <chrono>
#include <filesystem>
#include <sstream>

#include "io/marcv2svg.h"
#include "io/thermalsegmentpalette.h"

using namespace std::chrono_literals;

namespace {

// Bounded copy of a fixed-size disk string field (may not be NUL-terminated).
std::string fixedString(const char* p, size_t maxLen) {
    std::string out;
    out.reserve(maxLen);
    for (size_t i = 0; i < maxLen; ++i) {
        if (p[i] == '\0') break;
        out.push_back(p[i]);
    }
    return out;
}

const char* categoryName(Marc::GeometryCategory cat) {
    using Marc::GeometryCategory;
    switch (cat) {
        case GeometryCategory::Hatch:    return "Hatch";
        case GeometryCategory::Polyline: return "Polyline";
        case GeometryCategory::Polygon:  return "Polygon";
        case GeometryCategory::Point:    return "Point";
        case GeometryCategory::Circle:   return "Circle";
        default:                          return "Unknown";
    }
}

std::string blockFlags(uint32_t flags) {
    std::ostringstream oss;
    bool any = false;
    if (flags & Marc::MARC_BLOCK_FLAG_IS_SUPPORT)    { oss << (any ? "|" : "") << "IS_SUPPORT"; any = true; }
    if (flags & Marc::MARC_BLOCK_FLAG_CLOSED_LOOP)   { oss << (any ? "|" : "") << "CLOSED_LOOP"; any = true; }
    if (flags & Marc::MARC_BLOCK_FLAG_BIDIRECTIONAL) { oss << (any ? "|" : "") << "BIDIRECTIONAL"; any = true; }
    return any ? oss.str() : std::string("-");
}

} // namespace

SimulationManager::SimulationManager(QObject* parent)
    : QObject(parent) {
    mWorker = std::thread(&SimulationManager::workerMain, this);
}

SimulationManager::~SimulationManager() {
    {
        std::lock_guard<std::mutex> lk(mMutex);
        mShuttingDown.store(true);
        mStopRequested.store(true);
        mPauseRequested.store(false);
    }
    mCv.notify_all();
    if (mWorker.joinable()) {
        mWorker.join();
    }
}

void SimulationManager::loadAndVerify(const QString& marcPath) {
    {
        std::lock_guard<std::mutex> lk(mMutex);
        mMarcPath = marcPath;
        mCommand = Command::LoadAndVerify;
    }
    mCv.notify_all();
}

void SimulationManager::run() {
    {
        std::lock_guard<std::mutex> lk(mMutex);
        mCommand = Command::Run;
    }
    mCv.notify_all();
}

void SimulationManager::generateSvgs(const QString& marcPath, const QString& outputDir) {
    {
        std::lock_guard<std::mutex> lk(mMutex);
        mMarcPath = marcPath;
        mSvgOutDir = outputDir;
        mCommand = Command::GenerateSvgs;
    }
    mCv.notify_all();
}

void SimulationManager::pause() {
    {
        std::lock_guard<std::mutex> lk(mMutex);
        mPauseRequested.store(true);
    }
    mCv.notify_all();
}

void SimulationManager::resume() {
    {
        std::lock_guard<std::mutex> lk(mMutex);
        mPauseRequested.store(false);
        mStepRequested.store(false);
    }
    mCv.notify_all();
}

void SimulationManager::stepNextLayer() {
    {
        std::lock_guard<std::mutex> lk(mMutex);
        mStepRequested.store(true);
        mPauseRequested.store(false);
    }
    mCv.notify_all();
}

void SimulationManager::stop() {
    {
        std::lock_guard<std::mutex> lk(mMutex);
        mStopRequested.store(true);
        mPauseRequested.store(false);
    }
    mCv.notify_all();
}

void SimulationManager::setPacing(Pacing p, int delayMs) {
    mPacing.store(p);
    mDelayMs.store(delayMs > 0 ? delayMs : 0);
}

void SimulationManager::setVerbosity(Verbosity v) {
    mVerbosity.store(static_cast<int>(v));
}

bool SimulationManager::isActive() const {
    const State s = mState.load();
    return s == State::Loading || s == State::Verifying ||
           s == State::Running || s == State::Paused;
}

void SimulationManager::emitLog(const QString& line) {
    emit logLine(line);
}

void SimulationManager::workerMain() {
    for (;;) {
        Command cmd = Command::None;
        {
            std::unique_lock<std::mutex> lk(mMutex);
            mCv.wait(lk, [this] { return mCommand != Command::None || mShuttingDown.load(); });
            if (mShuttingDown.load()) {
                break;
            }
            cmd = mCommand;
            mCommand = Command::None;
        }

        if (cmd == Command::LoadAndVerify) {
            doLoadAndVerify();
        } else if (cmd == Command::Run) {
            doRun();
        } else if (cmd == Command::GenerateSvgs) {
            doGenerateSvgs();
        }
    }
}

void SimulationManager::doLoadAndVerify() {
    mStopRequested.store(false);
    mPauseRequested.store(false);
    mPaused.store(false);
    mStepRequested.store(false);

    QString path;
    {
        std::lock_guard<std::mutex> lk(mMutex);
        path = mMarcPath;
    }

    mState.store(State::Loading);
    emit stateChanged(static_cast<int>(State::Loading));
    emit loadProgress(5);
    emitLog(QString("SIM: Opening .marc v2 file: %1").arg(path));

    auto reader = std::make_unique<Marc::MarcV2Reader>();
    if (!reader->open(path.toStdString(), /*verifyFullFileCrc=*/true)) {
        emitLog(QString("ERROR: %1").arg(QString::fromStdString(reader->lastError())));
        mState.store(State::Error);
        emit stateChanged(static_cast<int>(State::Error));
        emit finished(false, QString::fromStdString(reader->lastError()));
        return;
    }

    emit loadProgress(60);
    emitLog("SIM: Header CRC32 + full-file CRC32 verified.");

    const Marc::MarcHeaderV2& hdr = reader->header();
    emitLog(QString("SIM: [v2] printerId=%1 materialId=%2 slicerVersion=%3")
                .arg(QString::fromStdString(fixedString(hdr.printerId, sizeof(hdr.printerId))))
                .arg(QString::fromStdString(fixedString(hdr.materialId, sizeof(hdr.materialId))))
                .arg(QString::fromStdString(fixedString(hdr.slicerVersion, sizeof(hdr.slicerVersion)))));
    emitLog(QString("SIM: totalLayers=%1 partCount=%2 paramSetCount=%3")
                .arg(hdr.totalLayers).arg(hdr.partCount).arg(hdr.paramSetCount));
    emitLog(QString("SIM: layerThickness=%1 mm bed=%2 x %3 mm gasFlowAngle=%4 deg")
                .arg(static_cast<double>(hdr.layerThickness))
                .arg(static_cast<double>(hdr.bedWidth))
                .arg(static_cast<double>(hdr.bedDepth))
                .arg(static_cast<double>(hdr.gasFlowAngleDeg)));

    for (const Marc::PartEntry& pe : reader->parts()) {
        emitLog(QString("SIM: Part partId=%1 name='%2' layers=%3..%4 pos=(%5,%6,%7)")
                    .arg(pe.partId)
                    .arg(QString::fromStdString(fixedString(pe.partName, sizeof(pe.partName))))
                    .arg(pe.firstLayer).arg(pe.lastLayer)
                    .arg(pe.xpos).arg(pe.ypos).arg(pe.zpos));
    }
    for (const Marc::LaserParamRecord& rec : reader->paramTable()) {
        emitLog(QString("SIM: Param paramSetId=%1 partId=%2 name='%3' mode=%4 P=%5 W S=%6 mm/s J=%7 mm/s F=%8 mm")
                    .arg(rec.paramSetId).arg(rec.partId)
                    .arg(QString::fromStdString(fixedString(rec.name, sizeof(rec.name))))
                    .arg(rec.laserMode)
                    .arg(static_cast<double>(rec.laserPower))
                    .arg(static_cast<double>(rec.laserSpeed))
                    .arg(static_cast<double>(rec.jumpSpeed))
                    .arg(static_cast<double>(rec.laserFocus)));
    }

    mState.store(State::Verifying);
    emit stateChanged(static_cast<int>(State::Verifying));
    emitLog("SIM: Validating safety envelope + referential integrity...");

    std::vector<std::string> errors, warnings;
    if (!mValidator.validate(*reader, mLimits, errors, warnings)) {
        for (const std::string& e : errors) {
            emitLog(QString("ERROR: %1").arg(QString::fromStdString(e)));
        }
        mState.store(State::Error);
        emit stateChanged(static_cast<int>(State::Error));
        emit finished(false, QString::fromStdString(errors.empty() ? "Validation failed" : errors.front()));
        return;
    }
    for (const std::string& w : warnings) {
        emitLog(QString("WARNING: %1").arg(QString::fromStdString(w)));
    }

    mReader = std::move(reader);
    emit loadProgress(100);
    mState.store(State::Ready);
    emit stateChanged(static_cast<int>(State::Ready));
    emitLog(QString("SIM: Loaded and verified %1 layers, %2 parts, %3 param sets.")
                .arg(hdr.totalLayers).arg(hdr.partCount).arg(hdr.paramSetCount));
    emit finished(true, QString("Loaded and verified %1 layers").arg(hdr.totalLayers));
}

void SimulationManager::doRun() {
    mStopRequested.store(false);
    mPauseRequested.store(false);
    mPaused.store(false);
    mStepRequested.store(false);

    if (!mReader) {
        emitLog("ERROR: No .marc v2 file loaded. Load a file first.");
        mState.store(State::Error);
        emit stateChanged(static_cast<int>(State::Error));
        emit finished(false, "No file loaded");
        return;
    }

    const uint32_t totalLayers = mReader->header().totalLayers;
    mState.store(State::Running);
    emit stateChanged(static_cast<int>(State::Running));
    emitLog(QString("SIM: Starting simulation of %1 layers.").arg(totalLayers));

    uint32_t li = 0;
    while (li < totalLayers && !mStopRequested.load()) {
        // Park cleanly at a layer boundary while a pause (not a step) is pending.
        if (mPauseRequested.load() && !mStepRequested.load()) {
            mPaused.store(true);
            mState.store(State::Paused);
            emit stateChanged(static_cast<int>(State::Paused));
            emitLog(QString("SIM: Paused before layer %1/%2.").arg(li).arg(totalLayers));
            std::unique_lock<std::mutex> lk(mMutex);
            mCv.wait(lk, [this] {
                return mStopRequested.load() || !mPauseRequested.load() || mStepRequested.load();
            });
            if (mStopRequested.load()) break;
        }

        if (!processOneLayer(li, static_cast<int>(totalLayers))) {
            mState.store(State::Error);
            emit stateChanged(static_cast<int>(State::Error));
            emit finished(false, "Layer processing failed");
            return;
        }
        ++li;

        if (mStepRequested.load()) {
            mStepRequested.store(false);
            mPauseRequested.store(true);
        }

        const Pacing pacing = mPacing.load();
        if (pacing == Pacing::DelayPerLayerMs && !mPauseRequested.load()) {
            const int delay = mDelayMs.load();
            if (delay > 0) {
                std::unique_lock<std::mutex> lk(mMutex);
                mCv.wait_for(lk, std::chrono::milliseconds(delay), [this] {
                    return mStopRequested.load() || mPauseRequested.load() || mStepRequested.load();
                });
                if (mStopRequested.load()) break;
            }
        } else if (pacing == Pacing::SingleLayerStep) {
            mPauseRequested.store(true);
        }
    }

    if (mStopRequested.load()) {
        emitLog("SIM: Simulation stopped by operator.");
        mState.store(State::Idle);
        emit stateChanged(static_cast<int>(State::Idle));
        emit finished(false, "Stopped");
    } else {
        emitLog("SIM: Simulation complete.");
        mState.store(State::Idle);
        emit stateChanged(static_cast<int>(State::Idle));
        emit finished(true, "Simulation complete");
    }
}

bool SimulationManager::processOneLayer(uint32_t layerIdx, int totalLayers) {
    Marc::LayerV2 layer;
    if (!mReader->readLayer(layerIdx, layer)) {
        emitLog(QString("ERROR: Layer %1 read/CRC failed: %2")
                    .arg(layerIdx).arg(QString::fromStdString(mReader->lastError())));
        return false;
    }

    emit layerProgress(static_cast<int>(layerIdx), totalLayers, layer.header.zHeight);
    emitLog(QString("SIM: Layer %1/%2 | zHeight=%3 mm | thickness=%4 mm | blockCount=%5 | totalPrimitives=%6 | layerCrc32=OK")
                .arg(layerIdx).arg(totalLayers)
                .arg(static_cast<double>(layer.header.zHeight))
                .arg(static_cast<double>(layer.header.layerThickness))
                .arg(layer.header.blockCount)
                .arg(layer.header.totalPrimitives));
    emitLog("SIM: [SIM-OPC] Layer Z-step & recoater handshake bypassed");

    if (mVerbosity.load() < static_cast<int>(Verbosity::PerBlockDetailed)) {
        return true;
    }

    uint32_t lastParamSetId = 0xFFFFFFFFu;
    for (const Marc::ScanBlock& blk : layer.blocks) {
        const Marc::GeometryType gtype = blk.type();
        const Marc::GeometryCategory cat = blk.category();
        const Marc::LaserParamRecord* rec = mReader->findParamById(blk.header.paramSetId);
        if (!rec) {
            emitLog(QString("ERROR: Layer %1 block scanOrder=%2 references missing paramSetId=%3")
                        .arg(layerIdx).arg(blk.header.scanOrder).arg(blk.header.paramSetId));
            return false;
        }
        const Marc::PartEntry* part = mReader->findPartById(blk.header.partId);
        const std::string partName = (blk.header.partId == 0u)
            ? std::string("Global/Unassigned")
            : (part ? fixedString(part->partName, sizeof(part->partName)) : std::string("<unknown>"));

        if (rec->paramSetId != lastParamSetId) {
            emitLog(QString("SIM: [SIM-SCANNER] Param switch -> paramSetId=%1").arg(rec->paramSetId));
            lastParamSetId = rec->paramSetId;
        }

        const uint32_t styleId = Marc::geometryTypeToStyleId(gtype);
        emitLog(QString("SIM:   Block scanOrder=%1 partId=%2 '%3' | type=%4 %5 | category=%6 | prims=%7 | flags=%8")
                    .arg(blk.header.scanOrder)
                    .arg(blk.header.partId)
                    .arg(QString::fromStdString(partName))
                    .arg(static_cast<uint32_t>(gtype))
                    .arg(Marc::canonicalThermalStyleName(styleId))
                    .arg(categoryName(cat))
                    .arg(blk.header.primitiveCount)
                    .arg(QString::fromStdString(blockFlags(blk.header.flags))));
        emitLog(QString("SIM:     params paramSetId=%1 mode=%2 P=%3 W S=%4 mm/s J=%5 mm/s F=%6 mm ticks(j/m/p)=%7/%8/%9 VED=%10 J/mm3")
                    .arg(rec->paramSetId).arg(rec->laserMode)
                    .arg(static_cast<double>(rec->laserPower))
                    .arg(static_cast<double>(rec->laserSpeed))
                    .arg(static_cast<double>(rec->jumpSpeed))
                    .arg(static_cast<double>(rec->laserFocus))
                    .arg(rec->jumpDelayRtcTicks()).arg(rec->markDelayRtcTicks()).arg(rec->polygonDelayRtcTicks())
                    .arg(static_cast<double>(rec->volumetricEnergyDensity)));
    }

    return true;
}

void SimulationManager::doGenerateSvgs() {
    mStopRequested.store(false);
    mPauseRequested.store(false);
    mStepRequested.store(false);

    QString path, outDir;
    {
        std::lock_guard<std::mutex> lk(mMutex);
        path = mMarcPath;
        outDir = mSvgOutDir;
    }

    mState.store(State::Loading);
    emit stateChanged(static_cast<int>(State::Loading));
    emitLog(QString("SIM: Generating SVGs from %1 -> %2").arg(path).arg(outDir));

    Marc::MarcV2Reader reader;
    if (!reader.open(path.toStdString(), /*verifyFullFileCrc=*/true)) {
        emitLog(QString("ERROR: %1").arg(QString::fromStdString(reader.lastError())));
        mState.store(State::Error);
        emit stateChanged(static_cast<int>(State::Error));
        emit finished(false, QString::fromStdString(reader.lastError()));
        return;
    }

    const std::filesystem::path outRoot(outDir.toStdWString());
    std::error_code ec;
    std::filesystem::create_directories(outRoot, ec);

    marc::MarcV2SvgWriter writer;
    const uint32_t totalLayers = reader.header().totalLayers;
    Marc::LayerV2 layer;
    for (uint32_t li = 0; li < totalLayers && !mStopRequested.load(); ++li) {
        if (!reader.readLayer(li, layer)) {
            emitLog(QString("ERROR: Layer %1 read failed: %2")
                        .arg(li).arg(QString::fromStdString(reader.lastError())));
            mState.store(State::Error);
            emit stateChanged(static_cast<int>(State::Error));
            emit finished(false, "SVG generation failed");
            return;
        }
        const std::string outPath = (outRoot /
            ("Layer" + std::to_string(layer.header.layerNumber) + ".svg")).string();
        writer.writeLayer(reader, layer, outPath);
        emit layerProgress(static_cast<int>(li), static_cast<int>(totalLayers), layer.header.zHeight);
    }

    if (mStopRequested.load()) {
        emitLog("SIM: SVG generation cancelled.");
        mState.store(State::Idle);
        emit stateChanged(static_cast<int>(State::Idle));
        emit finished(false, "SVG generation cancelled");
    } else {
        emitLog(QString("SIM: SVG generation complete (%1 layers).").arg(totalLayers));
        mState.store(State::Idle);
        emit stateChanged(static_cast<int>(State::Idle));
        emit finished(true, "SVG generation complete");
    }
}




