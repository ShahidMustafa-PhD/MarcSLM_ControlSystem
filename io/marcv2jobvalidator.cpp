#include "marcv2jobvalidator.h"

#include <cmath>
#include <sstream>

namespace Marc {

namespace {

std::string paramLabel(const LaserParamRecord& rec) {
    std::ostringstream oss;
    oss << "paramSetId=" << rec.paramSetId
        << " partId=" << rec.partId
        << " name='" << rec.name << "'";
    return oss.str();
}

} // namespace

bool MarcV2JobValidator::validateParamRecord(const LaserParamRecord& rec,
                                             const MachineSafetyLimits& limits,
                                             std::string& outError,
                                             std::string& outWarning) {
    const std::string label = paramLabel(rec);

    if (rec.paramSetId == 0u) {
        outError = label + " has invalid paramSetId=0 (must be >= 1).";
        return false;
    }
    if (rec.laserMode > 2u) {
        outError = label + " has unsupported laserMode=" + std::to_string(rec.laserMode) +
                   " (allowed: 0, 1, 2).";
        return false;
    }

    // Laser power envelope.
    if (!std::isfinite(rec.laserPower) || rec.laserPower <= 0.0f ||
        rec.laserPower > limits.maxLaserPowerW) {
        std::ostringstream oss;
        oss << label << " laserPower=" << rec.laserPower
            << " W violates safety envelope (0, " << limits.maxLaserPowerW << "] W.";
        outError = oss.str();
        return false;
    }

    // Jump speed envelope.
    if (!std::isfinite(rec.jumpSpeed) || rec.jumpSpeed <= 0.0f ||
        rec.jumpSpeed > limits.maxJumpSpeedMmPerSec) {
        std::ostringstream oss;
        oss << label << " jumpSpeed=" << rec.jumpSpeed
            << " mm/s violates safety envelope (0, " << limits.maxJumpSpeedMmPerSec << "] mm/s.";
        outError = oss.str();
        return false;
    }

    // Scan speed envelope, mode-aware. laserSpeed == 0 is allowed ONLY for
    // laserMode == 2 (PointSequence) with a positive pointExposureTime.
    if (rec.laserMode == 0u || rec.laserMode == 1u) {
        if (!std::isfinite(rec.laserSpeed) || rec.laserSpeed <= 0.0f ||
            rec.laserSpeed > limits.maxScanSpeedMmPerSec) {
            std::ostringstream oss;
            oss << label << " (vector laserMode=" << rec.laserMode << ") laserSpeed="
                << rec.laserSpeed << " mm/s violates safety envelope (0, "
                << limits.maxScanSpeedMmPerSec << "] mm/s.";
            outError = oss.str();
            return false;
        }
    } else { // laserMode == 2
        if (!std::isfinite(rec.laserSpeed) || rec.laserSpeed < 0.0f ||
            rec.laserSpeed > limits.maxScanSpeedMmPerSec) {
            outError = label + " (pulsed point laserMode=2) has invalid negative or excessive laserSpeed.";
            return false;
        }
        if (rec.pointExposureTime == 0u) {
            outError = label + " (pulsed point laserMode=2) requires pointExposureTime > 0 us.";
            return false;
        }
    }

    // Focus envelope.
    if (!std::isfinite(rec.laserFocus) ||
        rec.laserFocus < limits.focusMinMm || rec.laserFocus > limits.focusMaxMm) {
        std::ostringstream oss;
        oss << label << " laserFocus=" << rec.laserFocus
            << " mm outside focus envelope [" << limits.focusMinMm << ", "
            << limits.focusMaxMm << "] mm.";
        outError = oss.str();
        return false;
    }

    // Delay ranges (non-negative, bounded).
    const float delaysUs[5] = { rec.jumpDelay, rec.markDelay, rec.polygonDelay,
                                rec.laserOnDelay, rec.laserOffDelay };
    for (float d : delaysUs) {
        if (!std::isfinite(d) || d < 0.0f || d > limits.maxDelayUs) {
            std::ostringstream oss;
            oss << label << " has an out-of-range delay value (" << d
                << " us; valid range [0, " << limits.maxDelayUs << "] us).";
            outError = oss.str();
            return false;
        }
    }

    if (rec.skywritingMode > 2u) {
        outError = label + " has unsupported skywritingMode=" +
                   std::to_string(rec.skywritingMode) + " (allowed: 0, 1, 2).";
        return false;
    }

    if ((rec.flags & MARC_PARAM_FLAG_SAFETY_VALIDATED) == 0u) {
        outWarning = label + " is missing MARC_PARAM_FLAG_SAFETY_VALIDATED (informational only).";
    }

    return true;
}

bool MarcV2JobValidator::validate(MarcV2Reader& reader,
                                  const MachineSafetyLimits& limits,
                                  std::vector<std::string>& outErrors,
                                  std::vector<std::string>& outWarnings) const {
    const MarcHeaderV2& hdr = reader.header();

    if (hdr.version != MARC_FORMAT_VERSION_V2) {
        outErrors.push_back("Unsupported .marc format version (" +
                            std::to_string(hdr.version) + "; expected 2).");
        return false;
    }
    if (hdr.headerSize != MARC_HEADER_V2_SIZE) {
        outErrors.push_back("Invalid MarcHeaderV2::headerSize (" +
                            std::to_string(hdr.headerSize) + ").");
        return false;
    }

    const std::vector<LaserParamRecord>& params = reader.paramTable();
    for (const LaserParamRecord& rec : params) {
        std::string err, warn;
        if (!validateParamRecord(rec, limits, err, warn)) {
            outErrors.push_back(err);
            continue;
        }
        if (!warn.empty()) {
            outWarnings.push_back(warn);
        }
    }
    if (!outErrors.empty()) {
        return false;
    }

    // Referential integrity: every ScanBlock paramSetId/partId must resolve.
    const uint32_t totalLayers = hdr.totalLayers;
    LayerV2 layer;
    for (uint32_t li = 0; li < totalLayers; ++li) {
        if (!reader.readLayer(li, layer)) {
            outErrors.push_back("Layer " + std::to_string(li) +
                                " failed to read/CRC-verify: " + reader.lastError());
            return false;
        }
        for (const ScanBlock& blk : layer.blocks) {
            if (reader.findParamById(blk.header.paramSetId) == nullptr) {
                outErrors.push_back(
                    "Layer " + std::to_string(li) + " ScanBlock (scanOrder=" +
                    std::to_string(blk.header.scanOrder) + ") references missing paramSetId=" +
                    std::to_string(blk.header.paramSetId) + ". Aborting job load.");
                return false;
            }
            if (blk.header.partId != 0u && reader.findPartById(blk.header.partId) == nullptr) {
                outErrors.push_back(
                    "Layer " + std::to_string(li) + " ScanBlock (scanOrder=" +
                    std::to_string(blk.header.scanOrder) + ") references missing partId=" +
                    std::to_string(blk.header.partId) + ".");
                return false;
            }
        }
    }

    return true;
}

} // namespace Marc

