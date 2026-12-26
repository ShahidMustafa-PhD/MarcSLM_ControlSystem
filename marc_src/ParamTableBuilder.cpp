#include "ParamTableBuilder.hpp"

#include <cmath>
#include <cstring>
#include <sstream>

namespace Marc {

void ParamTableBuilder::configure(
    const Slic3r::SlmConfig& globalConfig,
    const std::unordered_map<uint32_t, Slic3r::SlmConfig>& partConfigs) {

    global_cfg_ = globalConfig;
    global_cfg_.lock_all_styles_layer_thickness(global_cfg_.layer_thickness);

    part_cfgs_ = partConfigs;
    for (auto& kv : part_cfgs_) {
        kv.second.lock_all_styles_layer_thickness(global_cfg_.layer_thickness);
    }

    records_.clear();
    key_to_param_id_.clear();
}

bool ParamTableBuilder::isHatchStyle(int styleId) noexcept {
    return (styleId >= 7 && styleId <= 15) || styleId == 17 || (styleId >= 20 && styleId <= 22);
}

bool ParamTableBuilder::stylesMatch(const Slic3r::LaserStyleConfig& a,
                                    const Slic3r::LaserStyleConfig& b) noexcept {
    constexpr double kEps = 1.0e-6;
    return a.laserId == b.laserId &&
           a.laserMode == b.laserMode &&
           a.pointDelay == b.pointDelay &&
           a.pointExposureTime == b.pointExposureTime &&
           a.skywritingMode == b.skywritingMode &&
           std::fabs(a.laserPower     - b.laserPower)     <= kEps &&
           std::fabs(a.laserFocus     - b.laserFocus)     <= kEps &&
           std::fabs(a.laserSpeed     - b.laserSpeed)     <= kEps &&
           std::fabs(a.hatchSpacing   - b.hatchSpacing)   <= kEps &&
           std::fabs(a.layerThickness - b.layerThickness) <= kEps &&
           std::fabs(a.pointDistance  - b.pointDistance)  <= kEps &&
           std::fabs(a.jumpSpeed      - b.jumpSpeed)      <= kEps &&
           std::fabs(a.jumpDelay      - b.jumpDelay)      <= kEps &&
           std::fabs(a.markDelay      - b.markDelay)      <= kEps &&
           std::fabs(a.polygonDelay   - b.polygonDelay)   <= kEps &&
           std::fabs(a.laserOnDelay   - b.laserOnDelay)   <= kEps &&
           std::fabs(a.laserOffDelay  - b.laserOffDelay)  <= kEps;
}

bool ParamTableBuilder::validateStyle(const Slic3r::LaserStyleConfig& s,
                                      const Slic3r::MachineLimitsConfig& lim,
                                      uint32_t ownerPartId,
                                      std::string& outError,
                                      std::vector<std::string>& outWarnings) {
    const std::string scope = (ownerPartId == 0)
        ? std::string("global config")
        : ("partId=" + std::to_string(ownerPartId));
    const std::string label = scope + " style[" + std::to_string(s.id) + " '" + s.name + "']";

    if (s.laserId < 1) {
        outError = label + " has invalid laserId=" + std::to_string(s.laserId) + " (must be >= 1).";
        return false;
    }
    if (s.laserMode < 0 || s.laserMode > 2) {
        outError = label + " has unsupported laserMode=" + std::to_string(s.laserMode) + " (allowed: 0, 1, 2).";
        return false;
    }
    if (!std::isfinite(s.laserPower) || s.laserPower <= 0.0 || s.laserPower > lim.max_laser_power_w) {
        std::ostringstream oss;
        oss << label << " laserPower=" << s.laserPower
            << " W violates machine safety envelope (0, " << lim.max_laser_power_w << "] W.";
        outError = oss.str();
        return false;
    }
    if (!std::isfinite(s.jumpSpeed) || s.jumpSpeed <= 0.0 || s.jumpSpeed > lim.max_jump_speed_mm_s) {
        std::ostringstream oss;
        oss << label << " jumpSpeed=" << s.jumpSpeed
            << " mm/s violates machine safety envelope (0, " << lim.max_jump_speed_mm_s << "] mm/s.";
        outError = oss.str();
        return false;
    }

    if (s.laserMode == 0 || s.laserMode == 1) {
        if (!std::isfinite(s.laserSpeed) || s.laserSpeed <= 0.0 || s.laserSpeed > lim.max_scan_speed_mm_s) {
            std::ostringstream oss;
            oss << label << " (vector laserMode=" << s.laserMode << ") laserSpeed=" << s.laserSpeed
                << " mm/s violates machine safety envelope (0, " << lim.max_scan_speed_mm_s << "] mm/s.";
            outError = oss.str();
            return false;
        }
        if (isHatchStyle(s.id) && (!std::isfinite(s.hatchSpacing) || s.hatchSpacing < lim.min_hatch_spacing_mm)) {
            std::ostringstream oss;
            oss << label << " hatchSpacing=" << s.hatchSpacing
                << " mm is below minimum allowed " << lim.min_hatch_spacing_mm << " mm.";
            outError = oss.str();
            return false;
        }

        if (s.hatchSpacing > 0.0 && s.layerThickness > 0.0) {
            const double ved = s.laserPower / (s.laserSpeed * s.hatchSpacing * s.layerThickness);
            if (lim.max_ved_warn_j_mm3 > 0.0 && ved > lim.max_ved_warn_j_mm3) {
                std::ostringstream warn;
                warn << label << " has high VED=" << ved << " J/mm^3 (> warning threshold "
                     << lim.max_ved_warn_j_mm3 << " J/mm^3).";
                outWarnings.push_back(warn.str());
            }
        }
    } else if (s.laserMode == 2) {
        // Pulsed point sequence mode (e.g. id=18 PointSequence): laserSpeed == 0 is allowed
        if (!std::isfinite(s.laserSpeed) || s.laserSpeed < 0.0 || s.laserSpeed > lim.max_scan_speed_mm_s) {
            outError = label + " (pulsed point laserMode=2) has invalid negative or excessive laserSpeed.";
            return false;
        }
        if (s.pointExposureTime <= 0) {
            outError = label + " (pulsed point laserMode=2) requires pointExposureTime > 0 us.";
            return false;
        }
        if (s.laserPower < 10.0) {
            std::ostringstream warn;
            warn << label << " (PointSequence) has low laserPower=" << s.laserPower
                 << " W; verify this is intentional and not a placeholder value.";
            outWarnings.push_back(warn.str());
        }
    }

    return true;
}

bool ParamTableBuilder::validateAll(std::string& outError,
                                    std::vector<std::string>& outWarnings) const {
    for (const auto& s : global_cfg_.build_styles) {
        if (!validateStyle(s, global_cfg_.machine_limits, 0u, outError, outWarnings)) {
            return false;
        }
    }
    for (const auto& kv : part_cfgs_) {
        const uint32_t pid = kv.first;
        const Slic3r::SlmConfig& pcfg = kv.second;
        for (const auto& s : pcfg.build_styles) {
            if (!validateStyle(s, global_cfg_.machine_limits, pid, outError, outWarnings)) {
                return false;
            }
        }
    }
    return true;
}

uint32_t ParamTableBuilder::resolveParamSetId(uint32_t partId, GeometryType geomType) {
    uint32_t style_id = geometryTypeToStyleId(geomType);
    if (style_id < 1u || style_id > 22u) {
        style_id = 8u; // CoreNormalHatch safe fallback
    }

    const Slic3r::LaserStyleConfig& global_style = global_cfg_.style_by_id(static_cast<int>(style_id));
    const Slic3r::LaserStyleConfig* chosen_style = &global_style;
    uint32_t effective_part_id = 0u;

    if (partId != 0u) {
        auto it = part_cfgs_.find(partId);
        if (it != part_cfgs_.end()) {
            const Slic3r::LaserStyleConfig& part_style = it->second.style_by_id(static_cast<int>(style_id));
            if (!stylesMatch(part_style, global_style)) {
                chosen_style      = &part_style;
                effective_part_id = partId;
            }
        }
    }

    const uint64_t dedup_key = (static_cast<uint64_t>(effective_part_id) << 32) | static_cast<uint64_t>(style_id);
    auto existing = key_to_param_id_.find(dedup_key);
    if (existing != key_to_param_id_.end()) {
        return existing->second;
    }

    const uint32_t new_id = static_cast<uint32_t>(records_.size() + 1u);

    LaserParamRecord rec{};
    rec.paramSetId     = new_id;
    rec.partId         = effective_part_id;
    rec.thermalSegment = static_cast<uint32_t>(styleIdToGeometryType(style_id));
    rec.legacyStyleId  = style_id;

    const std::string& nm = chosen_style->name.empty()
        ? std::string(canonicalThermalStyleName(style_id))
        : chosen_style->name;
    std::strncpy(rec.name, nm.c_str(), sizeof(rec.name) - 1);
    rec.name[sizeof(rec.name) - 1] = '\0';

    rec.laserId           = static_cast<uint32_t>(std::max(1, chosen_style->laserId));
    rec.laserMode         = static_cast<uint32_t>(std::max(0, chosen_style->laserMode));
    rec.laserPower        = static_cast<float>(chosen_style->laserPower);
    rec.laserSpeed        = static_cast<float>(chosen_style->laserSpeed);
    rec.laserFocus        = static_cast<float>(chosen_style->laserFocus);
    rec.hatchSpacing      = static_cast<float>(chosen_style->hatchSpacing);
    rec.layerThickness    = static_cast<float>(global_cfg_.layer_thickness);
    rec.pointDistance     = static_cast<float>(chosen_style->pointDistance);
    rec.pointDelay        = static_cast<uint32_t>(std::max(0, chosen_style->pointDelay));
    rec.pointExposureTime = static_cast<uint32_t>(std::max(0, chosen_style->pointExposureTime));
    rec.jumpSpeed         = static_cast<float>(chosen_style->jumpSpeed);
    rec.jumpDelay         = static_cast<float>(chosen_style->jumpDelay);
    rec.markDelay         = static_cast<float>(chosen_style->markDelay);
    rec.polygonDelay      = static_cast<float>(chosen_style->polygonDelay);
    rec.laserOnDelay      = static_cast<float>(chosen_style->laserOnDelay);
    rec.laserOffDelay     = static_cast<float>(chosen_style->laserOffDelay);
    rec.skywritingMode    = static_cast<uint32_t>(std::max(0, chosen_style->skywritingMode));

    if (chosen_style->laserSpeed > 0.0) {
        const double led = chosen_style->laserPower / chosen_style->laserSpeed;
        rec.linearEnergyDensity = static_cast<float>(led);
        if (chosen_style->hatchSpacing > 0.0 && global_cfg_.layer_thickness > 0.0) {
            rec.volumetricEnergyDensity = static_cast<float>(
                led / (chosen_style->hatchSpacing * global_cfg_.layer_thickness));
        }
    }

    rec.flags = MARC_PARAM_FLAG_LAYER_THICKNESS_LOCKED | MARC_PARAM_FLAG_SAFETY_VALIDATED;
    if (effective_part_id != 0u) {
        rec.flags |= MARC_PARAM_FLAG_PER_PART_OVERRIDE;
    }

    records_.push_back(rec);
    key_to_param_id_[dedup_key] = new_id;
    return new_id;
}

} // namespace Marc
