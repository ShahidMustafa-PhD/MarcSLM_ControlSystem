#pragma once
// ============================================================================
// rtcunits.h - Centralized .marc v2 <-> SCANLAB RTC5 unit conversions.
// ============================================================================
// Single source of truth for every laser/scanner unit conversion so live
// dispatch and simulation dry-run share identical math.
//
// Verified against scanner/Scanner.h Config defaults:
//   - jump/mark/polygon delays : [10 us]  ticks  (250 us -> 25)
//   - laser on/off delays      : [1 us]   units  (100 us -> 100)
//   - mark/jump speeds         : [16 bits/ms]   (see Scanner.h markSpeed/jumpSpeed)
//   - XY coordinates           : bits (mm * bitsPerMM, clamped to +/-maxBits)
//
// NOTE: The mm/s -> "16 bits/ms" speed conversion below encodes the units stated
// by the existing scanner driver header. Confirm the exact board generation
// (RTC5 vs RTC6) before dispatching live laser power/speed through it.
// =============================================================================

#include <cmath>
#include <cstdint>

namespace marc {

struct RtcUnits {
    // Scan-head field calibration (matches ScanStreamingManager::mCalib).
    double fieldSizeMM     = 163.4;
    long   maxBits         = 524287;   // +/- max (20-bit signed -> 2^19-1)
    double scaleCorrection = 1.0;

    // bits per millimeter of build-plate travel
    double bitsPerMM() const {
        return (2.0 * static_cast<double>(maxBits)) / fieldSizeMM * scaleCorrection;
    }

    // mm -> RTC5 bits (clamped to +/-maxBits, rounded to nearest bit)
    long mmToBits(double mm) const {
        const double bits    = mm * bitsPerMM();
        const double mx      = static_cast<double>(maxBits);
        const double clamped = (bits > mx) ? mx : ((bits < -mx) ? -mx : bits);
        return static_cast<long>(std::lround(clamped));
    }

    // us -> RTC5 scanner-delay [10 us] ticks (jump/mark/polygon)
    static uint32_t delayUsToTicks10us(float delayUs) noexcept {
        if (!(delayUs > 0.0f)) return 0u;
        return static_cast<uint32_t>(std::lround(delayUs / 10.0f));
    }

    // us -> RTC5 laser-delay [1 us] units (laserOn / laserOff)
    static uint32_t laserDelayUsToUnits(float delayUs) noexcept {
        if (!(delayUs > 0.0f)) return 0u;
        return static_cast<uint32_t>(std::lround(delayUs));
    }

    // mm/s -> RTC5 speed value in "16 bits/ms".
    // 1 mm/s == bitsPerMM() bits/ms; RTC5 stores speed as 1/16-bit-per-ms units.
    double speedMmPerSecToRtc(double mmPerSec) const {
        if (!(mmPerSec > 0.0)) return 0.0;
        return (mmPerSec * bitsPerMM() / 1000.0) / 16.0;
    }

    // Watts -> RTC5 analog DA value (0..4095) given the full-scale wattage.
    static uint32_t wattsToDa(double watts, double fullScaleWatts) {
        if (fullScaleWatts <= 0.0) return 0u;
        const double raw     = (watts / fullScaleWatts) * 4095.0;
        const double clamped = (raw > 4095.0) ? 4095.0 : ((raw < 0.0) ? 0.0 : raw);
        return static_cast<uint32_t>(std::lround(clamped));
    }
};

} // namespace marc
