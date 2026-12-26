#pragma once
// ============================================================================
// simlayercompiler.h - Pure C++17 .marc v2 layer -> timed segments & 3D strata
// ============================================================================
// Hardware-isolated module: deliberately includes ZERO scanner, RTC5, or OPC UA
// headers. Compiles Marc::LayerV2 into flat, physically-timed mark/jump/point
// scan segments and compact simplified Tier-1 outer-perimeter 3D vertices.
// ============================================================================

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "io/MarcFormatV2.hpp"

namespace sim {

// Segment flag bits
inline constexpr uint8_t SIM_SEG_FLAG_JUMP    = (1u << 0);
inline constexpr uint8_t SIM_SEG_FLAG_POINT   = (1u << 1);
inline constexpr uint8_t SIM_SEG_FLAG_SUPPORT = (1u << 2);

// Bit index reserved for non-lasing jump paths in shader visibility masks
inline constexpr uint32_t SIM_JUMP_SEGMENT_BIT = 24u;
inline constexpr uint32_t SIM_SUPPORT_HIDE_BIT = 25u;

/**
 * @brief GPU-ready line vertex for active melting layer & Tier-1 wireframe.
 */
struct SimLineVertex {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint32_t rgba = 0xFFFFFFFFu; // Packed RGBA8 (little-endian)
    uint32_t flagsBits = 0u;     // bit 0..24: segment bitmask, bit 25: isSupport
};
static_assert(sizeof(SimLineVertex) == 20, "SimLineVertex must be 20 bytes");

/**
 * @brief GPU-ready lit quad vertex for Tier-1 shaded sintered-metal 3D strata.
 */
struct SimStrataVertex {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float nx = 0.0f;
    float ny = 0.0f;
    float nz = 1.0f;
    uint32_t rgba = 0xFFFFFFFFu;
    uint32_t flagsBits = 0u;
};
static_assert(sizeof(SimStrataVertex) == 32, "SimStrataVertex must be 32 bytes");

/**
 * @brief Resolved metadata for one ScanBlock inside a compiled layer.
 */
struct SimBlockMeta {
    uint32_t scanOrder = 0;
    uint32_t partId = 0;
    std::string partName;
    uint32_t paramSetId = 0;
    Marc::GeometryType geometryType = Marc::GeometryType::Undefined;
    Marc::GeometryCategory category = Marc::GeometryCategory::Hatch;
    std::string segmentLabel;
    std::string segmentColorHex;
    uint8_t segmentBit = 0;
    bool isSupport = false;

    uint32_t laserMode = 0;
    float laserPowerW = 0.0f;
    float scanSpeedMmS = 0.0f;
    float jumpSpeedMmS = 1000.0f;
    float focusMm = 0.0f;
    float vedJPerMm3 = 0.0f;

    uint32_t firstSegmentIdx = 0;
    uint32_t segmentCount = 0;
};

/**
 * @brief Physically-timed atomic laser move (mark vector, jump move, or point exposure).
 */
struct SimSegment {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    uint32_t blockIdx = 0;
    uint32_t markVertexEnd = 0; // Cumulative vertex count in markVertices after this segment completes
    uint32_t jumpVertexEnd = 0; // Cumulative vertex count in jumpVertices after this segment completes
    float startTimeSec = 0.0f;
    float durationSec = 0.0f;
    uint32_t rgba = 0xFFFFFFFFu;
    uint8_t segmentBit = 0;
    uint8_t flags = 0; // SIM_SEG_FLAG_*
};

/**
 * @brief Compact Tier-1 outer-perimeter geometry extracted for completed layers.
 */
struct Tier1LayerStrata {
    uint32_t layerIndex = 0;
    float zHeightMm = 0.0f;
    float thicknessMm = 0.05f;
    std::vector<SimLineVertex> wireVertices;    // GL_LINES pairs
    std::vector<SimStrataVertex> quadVertices;  // GL_TRIANGLES (6 verts per extruded perimeter quad)

    [[nodiscard]] std::size_t byteSize() const noexcept {
        return wireVertices.size() * sizeof(SimLineVertex) +
               quadVertices.size() * sizeof(SimStrataVertex);
    }
};

/**
 * @brief Complete pre-compiled layer ready for 60 FPS playback & GPU upload.
 */
struct CompiledLayerPlayback {
    uint32_t layerIndex = 0;
    uint32_t layerNumber = 0;
    float zHeightMm = 0.0f;
    float layerThicknessMm = 0.05f;
    float totalDurationSec = 0.0f;
    double totalMarkLengthMm = 0.0;
    double totalJumpLengthMm = 0.0;

    std::vector<SimBlockMeta> blocks;
    std::vector<SimSegment> segments;
    std::vector<SimLineVertex> markVertices; // GL_LINES (2 vertices per mark/point segment)
    std::vector<SimLineVertex> jumpVertices; // GL_LINES (2 vertices per jump move)
    std::array<uint32_t, 22> segmentVectorCounts{};

    Tier1LayerStrata tier1Strata;
};

class SimLayerCompiler {
public:
    struct CompileOptions {
        float perimeterSimplifyTolMm = 0.15f;
        float fallbackThicknessMm = 0.05f;
        uint32_t circleTessSegments = 24u;
    };

    /**
     * @brief Compile full active-layer timed playback + Tier-1 perimeter strata.
     */
    static bool compileLayer(const Marc::MarcV2Reader& reader,
                             uint32_t layerIndex,
                             const Marc::LayerV2& layer,
                             CompiledLayerPlayback& outCompiled,
                             const CompileOptions& opts,
                             std::string& outError);

    /**
     * @brief Fast path for seek-to-layer N: extract ONLY Tier-1 perimeter strata
     * without allocating dense interior hatch arrays.
     */
    static void extractTier1StrataOnly(uint32_t layerIndex,
                                       const Marc::LayerV2& layer,
                                       Tier1LayerStrata& outStrata,
                                       float simplifyTolMm,
                                       float extrudeHeightMm);
};

} // namespace sim
