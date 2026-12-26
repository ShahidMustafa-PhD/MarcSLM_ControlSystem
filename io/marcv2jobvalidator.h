#pragma once
// ============================================================================
// marcv2jobvalidator.h - Pre-flight integrity & safety validation for .marc v2.
// ============================================================================
// Validates header magic/version/size, header + full-file CRC32, every
// LaserParamRecord against the machine safety envelope, and referential
// integrity (every ScanBlock paramSetId/partId must resolve).
//
// Hard safety rule: a missing paramSetId is NEVER silently defaulted. Any
// unresolved reference aborts the validation with an exact diagnostic.
// ============================================================================

#include "MarcFormatV2.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace Marc {

// Machine safety envelope (mirrors the slicer machine_limits semantics).
struct MachineSafetyLimits {
    double maxLaserPowerW       = 500.0;      // (0, max]
    double maxScanSpeedMmPerSec = 3000.0;     // (0, max] for laserMode 0/1
    double maxJumpSpeedMmPerSec = 3000.0;     // (0, max]
    double focusMinMm           = -100.0;
    double focusMaxMm           =  100.0;
    double maxDelayUs           = 1000000.0;  // generous upper bound on any delay
    double maxPointExposureUs   = 1000000.0;  // generous upper bound on exposure
};

class MarcV2JobValidator {
public:
    MarcV2JobValidator() = default;

    // Validate a fully-opened reader. Returns false on the first hard error.
    // Streams all layers once (readLayer already verifies per-layer CRC32) to
    // enforce referential integrity. Non-const reader: readLayer seeks on the
    // underlying stream, but random-access keeps the reader reusable afterwards.
    bool validate(MarcV2Reader& reader,
                  const MachineSafetyLimits& limits,
                  std::vector<std::string>& outErrors,
                  std::vector<std::string>& outWarnings) const;

    // Validate a single LaserParamRecord against the safety envelope.
    static bool validateParamRecord(const LaserParamRecord& rec,
                                    const MachineSafetyLimits& limits,
                                    std::string& outError,
                                    std::string& outWarning);
};

} // namespace Marc
