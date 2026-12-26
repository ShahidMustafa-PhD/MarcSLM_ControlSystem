#pragma once
// =============================================================================
// ParamTableBuilder.hpp
// -----------------------------------------------------------------------------
// Validates per-part & global laser buildStyles against machine safety limits,
// computes VED / LED metrics, and deduplicates (partId, GeometryType) pairs
// into compact 1-based LaserParamRecord entries for .marc v2 embedding.
// =============================================================================

#include "MarcFormatV2.hpp"
#include "../libslic3r/SlmConfig.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace Marc {

class ParamTableBuilder {
public:
    ParamTableBuilder() = default;

    /// Initialize builder with the locked global config and per-part resolved configs.
    void configure(const Slic3r::SlmConfig& globalConfig,
                   const std::unordered_map<uint32_t, Slic3r::SlmConfig>& partConfigs);

    /// Validate global and per-part 22 styles against machine_limits and mode-aware rules.
    /// Returns false on hard safety envelope violation (populating outError).
    bool validateAll(std::string& outError, std::vector<std::string>& outWarnings) const;

    /// Resolve (or allocate) the 1-based paramSetId for a (partId, GeometryType) scan block.
    /// Deduplication rule:
    ///   - If partId has no custom difference from global for this thermal style, binds to
    ///     shared global record (LaserParamRecord::partId == 0).
    ///   - If partId overrode any field of this thermal style, allocates an isolated
    ///     part-specific record (LaserParamRecord::partId == partId) with zero bleed.
    [[nodiscard]] uint32_t resolveParamSetId(uint32_t partId, GeometryType geomType);

    [[nodiscard]] const std::vector<LaserParamRecord>& records() const noexcept { return records_; }

    /// Validate a single LaserStyleConfig against MachineLimitsConfig.
    static bool validateStyle(const Slic3r::LaserStyleConfig& style,
                              const Slic3r::MachineLimitsConfig& limits,
                              uint32_t ownerPartId,
                              std::string& outError,
                              std::vector<std::string>& outWarnings);

private:
    static bool stylesMatch(const Slic3r::LaserStyleConfig& a,
                            const Slic3r::LaserStyleConfig& b) noexcept;

    static bool isHatchStyle(int styleId) noexcept;

    Slic3r::SlmConfig                                      global_cfg_{};
    std::unordered_map<uint32_t, Slic3r::SlmConfig>        part_cfgs_;
    std::vector<LaserParamRecord>                          records_;
    std::unordered_map<uint64_t, uint32_t>                 key_to_param_id_;
};

} // namespace Marc
