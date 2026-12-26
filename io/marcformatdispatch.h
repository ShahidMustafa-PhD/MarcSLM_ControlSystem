#pragma once
// ============================================================================
// marcformatdispatch.h - Detect the on-disk .marc format variant.
// ============================================================================
//
// Two independent binary layouts share the 4-byte magic "MARC":
//   - Legacy v1 (marc::MarcHeader in io/readSlices.h): magic[4], version[4],
//     totalLayers[4], ... (totalLayers sits at byte offset 8).
//   - MarcFormatV2 (Marc::MarcHeaderV2 in io/MarcFormatV2.hpp): a fixed
//     256-byte header whose `headerSize` field sits at byte offset 8 and equals
//     MARC_HEADER_V2_SIZE (256).
//
// Both layouts may carry `version == 2` (the legacy-v2 variant added a
// serialized per-layer thickness). Therefore dispatch MUST key on
// headerSize == 256 rather than on the version field alone.
// =============================================================================

#include <cstdint>
#include <string>

namespace marc {

enum class MarcFormatKind {
    Unknown  = 0,  // unreadable, wrong magic, or truncated
    LegacyV1 = 1,  // legacy reader path (StreamingMarcReader + styles.json)
    V2       = 2   // MarcFormatV2 path (Marc::MarcV2Reader)
};

struct MarcFormatDetection {
    MarcFormatKind kind    = MarcFormatKind::Unknown;
    uint32_t       version = 0;
    std::string    error;
};

// Reads magic + version + headerSize and returns the detected format.
// Never throws. Exists in both narrow and wide overloads to match the
// established wide-path convention on Windows (io/readSlices.h).
MarcFormatDetection detectMarcFormat(const std::string& path);
MarcFormatDetection detectMarcFormat(const std::wstring& path);

} // namespace marc
