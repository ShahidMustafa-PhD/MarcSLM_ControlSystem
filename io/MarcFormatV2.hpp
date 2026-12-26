#pragma once
// =============================================================================
// MarcFormatV2.hpp
// -----------------------------------------------------------------------------
// Standalone, Zero-Dependency C++17 Binary Format Specification, Streaming
// Writer, Random-Access Reader, and IEEE-802.3 CRC32 Verifier for .marc v2.
//
// DESIGN CONTRACT FOR MACHINE CONTROL SOFTWARE REUSE:
// - Uses ONLY standard C++17 headers (ZERO Slic3r, Boost, Clipper, or Qt deps).
// - All multi-byte fields are serialized in Little-Endian byte order.
// - All fixed disk headers have explicit zero-padding and static_assert size
//   guarantees (zero compiler-dependent alignment gaps).
// - XY scan coordinates are IEEE-754 float32 in millimeters (build-plate
//   center = (0, 0), build-plate top = Z 0.0 mm).
// =============================================================================

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace Marc {

// =============================================================================
// Format Constants & Bitmask Flags
// =============================================================================
inline constexpr char     MARC_MAGIC[4]           = {'M', 'A', 'R', 'C'};
inline constexpr uint32_t MARC_FORMAT_VERSION_V2  = 2u;
inline constexpr uint32_t MARC_HEADER_V2_SIZE     = 256u;

// MarcHeaderV2::flags
inline constexpr uint32_t MARC_HDR_FLAG_HAS_JOB_META      = (1u << 0);
inline constexpr uint32_t MARC_HDR_FLAG_CRC32_ENABLED     = (1u << 1);
inline constexpr uint32_t MARC_HDR_FLAG_PER_PART_SUPPORTS = (1u << 2);

// PartEntry::flags
inline constexpr uint32_t MARC_PART_FLAG_HAS_CUSTOM_CONFIG  = (1u << 0);
inline constexpr uint32_t MARC_PART_FLAG_HAS_SUPPORTS       = (1u << 1);
inline constexpr uint32_t MARC_PART_FLAG_EXPLICIT_PLACEMENT = (1u << 2);

// LaserParamRecord::flags
inline constexpr uint32_t MARC_PARAM_FLAG_PER_PART_OVERRIDE      = (1u << 0);
inline constexpr uint32_t MARC_PARAM_FLAG_LAYER_THICKNESS_LOCKED = (1u << 1);
inline constexpr uint32_t MARC_PARAM_FLAG_SAFETY_VALIDATED       = (1u << 2);

// ScanBlockHeader::flags
inline constexpr uint32_t MARC_BLOCK_FLAG_IS_SUPPORT   = (1u << 0);
inline constexpr uint32_t MARC_BLOCK_FLAG_CLOSED_LOOP  = (1u << 1);
inline constexpr uint32_t MARC_BLOCK_FLAG_BIDIRECTIONAL = (1u << 2);

// =============================================================================
// Type-Safe Enumerations (C++17, Backward-Compatible Values)
// =============================================================================

/// @brief Structural primitive classification for scan blocks
enum class GeometryCategory : uint32_t {
    Hatch    = 1, ///< Paired [start, end] laser scan segments (16 B per Line)
    Polyline = 2, ///< Open connected vertex chain (8 B per Point)
    Polygon  = 3, ///< Closed contour loop (8 B per Point)
    Point    = 4, ///< Discrete pulsed point exposures (8 B per Point)
    Circle   = 5  ///< Circular marker / spot primitive (12 B per CirclePrim)
};

/// @brief DMLS semantic & thermal segment classification
/// Values 101..122 map 1:1 to ThermalSegmentType (1..22) and legacy style IDs (1..22).
enum class GeometryType : uint32_t {
    Undefined        = 0,
    CoreHatch        = 1,
    OverhangHatch    = 2,
    Perimeter        = 3,
    SupportStructure = 4,
    InfillPattern    = 5,

    Thermal_CoreContour_Volume               = 101, // Style ID 1
    Thermal_CoreContour_Overhang             = 102, // Style ID 2
    Thermal_HollowShell1Contour_Volume       = 103, // Style ID 3
    Thermal_HollowShell1Contour_Overhang     = 104, // Style ID 4
    Thermal_HollowShell2Contour_Volume       = 105, // Style ID 5
    Thermal_HollowShell2Contour_Overhang     = 106, // Style ID 6
    Thermal_CoreOverhangHatch                = 107, // Style ID 7
    Thermal_CoreNormalHatch                  = 108, // Style ID 8
    Thermal_CoreContourHatch                 = 109, // Style ID 9
    Thermal_HollowShell1OverhangHatch        = 110, // Style ID 10
    Thermal_HollowShell1NormalHatch          = 111, // Style ID 11
    Thermal_HollowShell1ContourHatch         = 112, // Style ID 12
    Thermal_HollowShell2OverhangHatch        = 113, // Style ID 13
    Thermal_HollowShell2NormalHatch          = 114, // Style ID 14
    Thermal_HollowShell2ContourHatch         = 115, // Style ID 15
    Thermal_SupportContourVolume             = 116, // Style ID 16
    Thermal_SupportHatch                     = 117, // Style ID 17
    Thermal_PointSequence                    = 118, // Style ID 18
    Thermal_ExternalSupports                 = 119, // Style ID 19
    Thermal_CoreContourHatchOverhang         = 120, // Style ID 20
    Thermal_HollowShell1ContourHatchOverhang = 121, // Style ID 21
    Thermal_HollowShell2ContourHatchOverhang = 122  // Style ID 22
};

/// @brief Convert legacy buildStyle ID (1..22) to GeometryType (101..122)
[[nodiscard]] constexpr GeometryType styleIdToGeometryType(uint32_t styleId) noexcept {
    if (styleId >= 1u && styleId <= 22u) {
        return static_cast<GeometryType>(100u + styleId);
    }
    return GeometryType::Undefined;
}

/// @brief Convert GeometryType (101..122) to legacy buildStyle ID (1..22); returns 0 if non-thermal
[[nodiscard]] constexpr uint32_t geometryTypeToStyleId(GeometryType type) noexcept {
    const uint32_t raw = static_cast<uint32_t>(type);
    if (raw >= 101u && raw <= 122u) {
        return raw - 100u;
    }
    switch (type) {
        case GeometryType::Perimeter:        return 1u;  // CoreContour_Volume
        case GeometryType::OverhangHatch:    return 7u;  // CoreOverhangHatch
        case GeometryType::CoreHatch:        return 8u;  // CoreNormalHatch
        case GeometryType::InfillPattern:    return 9u;  // CoreContourHatch
        case GeometryType::SupportStructure: return 17u; // SupportHatch
        default:                             return 8u;
    }
}

/// @brief Canonical thermal style name for IDs 1..22
[[nodiscard]] inline const char* canonicalThermalStyleName(uint32_t styleId) noexcept {
    switch (styleId) {
        case 1:  return "CoreContour_Volume";
        case 2:  return "CoreContour_Overhang";
        case 3:  return "HollowShell1Contour_Volume";
        case 4:  return "HollowShell1Contour_Overhang";
        case 5:  return "HollowShell2Contour_Volume";
        case 6:  return "HollowShell2Contour_Overhang";
        case 7:  return "CoreOverhangHatch";
        case 8:  return "CoreNormalHatch";
        case 9:  return "CoreContourHatch";
        case 10: return "HollowShell1OverhangHatch";
        case 11: return "HollowShell1NormalHatch";
        case 12: return "HollowShell1ContourHatch";
        case 13: return "HollowShell2OverhangHatch";
        case 14: return "HollowShell2NormalHatch";
        case 15: return "HollowShell2ContourHatch";
        case 16: return "SupportContourVolume";
        case 17: return "SupportHatch";
        case 18: return "PointSequence";
        case 19: return "ExternalSupports";
        case 20: return "CoreContourHatchOverhang";
        case 21: return "HollowShell1ContourHatchOverhang";
        case 22: return "HollowShell2ContourHatchOverhang";
        default: return "UnknownStyle";
    }
}

// =============================================================================
// 2D Scan Primitives (float32 mm on Build Plate)
// =============================================================================
struct Point {
    float x = 0.0f;
    float y = 0.0f;

    constexpr Point() noexcept = default;
    constexpr Point(float x_, float y_) noexcept : x(x_), y(y_) {}
};
static_assert(sizeof(Point) == 8, "Marc::Point must be 8 bytes");

struct Line {
    Point a;
    Point b;

    constexpr Line() noexcept = default;
    constexpr Line(Point start, Point end) noexcept : a(start), b(end) {}
};
static_assert(sizeof(Line) == 16, "Marc::Line must be 16 bytes");

struct CirclePrim {
    Point center;
    float radius = 0.0f;

    constexpr CirclePrim() noexcept = default;
    constexpr CirclePrim(Point c, float r) noexcept : center(c), radius(r) {}
};
static_assert(sizeof(CirclePrim) == 12, "Marc::CirclePrim must be 12 bytes");

// =============================================================================
// Fixed-Size Binary Disk Structures (.marc v2 ICD)
// =============================================================================

/// @brief Fixed 256-byte .marc v2 Master File Header (Byte 0..255)
struct MarcHeaderV2 {
    char     magic[4]             = {'M', 'A', 'R', 'C'}; // 0..3
    uint32_t version              = MARC_FORMAT_VERSION_V2; // 4..7
    uint32_t headerSize           = MARC_HEADER_V2_SIZE;  // 8..11
    uint32_t flags                = MARC_HDR_FLAG_CRC32_ENABLED; // 12..15
    uint32_t totalLayers          = 0;                    // 16..19
    uint32_t partCount            = 0;                    // 20..23
    uint32_t paramSetCount        = 0;                    // 24..27
    uint32_t reserved0            = 0;                    // 28..31
    uint64_t partTableOffset      = 0;                    // 32..39
    uint64_t paramTableOffset     = 0;                    // 40..47
    uint64_t layerDataOffset      = MARC_HEADER_V2_SIZE;  // 48..55
    uint64_t layerIndexOffset     = 0;                    // 56..63
    uint64_t jobMetaOffset        = 0;                    // 64..71
    uint64_t jobMetaSize          = 0;                    // 72..79
    uint64_t timestamp            = 0;                    // 80..87
    char     printerId[32]        = {0};                  // 88..119
    char     materialId[32]       = {0};                  // 120..151
    char     slicerVersion[32]    = {0};                  // 152..183
    float    layerThickness       = 0.0f;                 // 184..187 (mm)
    float    firstLayerThickness  = 0.0f;                 // 188..191 (mm)
    float    bedWidth             = 0.0f;                 // 192..195 (mm)
    float    bedDepth             = 0.0f;                 // 196..199 (mm)
    float    gasFlowAngleDeg      = 90.0f;                // 200..203 (deg)
    uint32_t headerCrc32          = 0;                    // 204..207
    uint32_t fileCrc32            = 0;                    // 208..211
    uint8_t  reserved[44]         = {0};                  // 212..255
};
static_assert(sizeof(MarcHeaderV2) == 256, "MarcHeaderV2 must be exactly 256 bytes");

/// @brief Fixed 256-byte Build-Plate Part Registry Entry
struct PartEntry {
    uint32_t partId           = 0;                        // 0..3   (1-based or GUI model_id)
    uint32_t flags            = 0;                        // 4..7   (MARC_PART_FLAG_*)
    uint32_t firstLayer       = 0xFFFFFFFFu;              // 8..11  (UINT32_MAX if empty)
    uint32_t lastLayer        = 0;                        // 12..15
    char     partName[64]     = {0};                      // 16..79 (UTF-8 null-terminated)
    char     sourceFile[64]   = {0};                      // 80..143 (UTF-8 null-terminated)
    double   xpos             = 0.0;                      // 144..151 (mm)
    double   ypos             = 0.0;                      // 152..159 (mm)
    double   zpos             = 0.0;                      // 160..167 (mm)
    double   roll             = 0.0;                      // 168..175 (rad)
    double   pitch            = 0.0;                      // 176..183 (rad)
    double   yaw              = 0.0;                      // 184..191 (rad)
    double   scale            = 1.0;                      // 192..199
    float    worldBboxMin[3]  = {0.0f, 0.0f, 0.0f};       // 200..211 (mm)
    float    worldBboxMax[3]  = {0.0f, 0.0f, 0.0f};       // 212..223 (mm)
    uint8_t  reserved[32]     = {0};                      // 224..255
};
static_assert(sizeof(PartEntry) == 256, "PartEntry must be exactly 256 bytes");

/// @brief Fixed 192-byte Deduplicated Laser & Galvo Scanner Parameter Record
/// All scanner delay fields are stored in microseconds (us).
/// SCANLAB RTC helper methods convert us -> [10 us] UINT ticks (e.g. 250 us -> 25).
struct LaserParamRecord {
    uint32_t paramSetId              = 0;                 // 0..3   (1-based table key)
    uint32_t partId                  = 0;                 // 4..7   (0 = global shared, >0 = part-specific)
    uint32_t thermalSegment          = 0;                 // 8..11  (GeometryType 101..122)
    uint32_t legacyStyleId           = 0;                 // 12..15 (1..22)
    char     name[48]                = {0};               // 16..63 (UTF-8 null-terminated)
    uint32_t laserId                 = 1;                 // 64..67
    uint32_t laserMode               = 0;                 // 68..71 (0=CW vector, 1=support vector, 2=point seq)
    float    laserPower              = 0.0f;              // 72..75 (Watts)
    float    laserSpeed              = 0.0f;              // 76..79 (MarkSpeed: mm/s or calibrated scanner units)
    float    laserFocus              = 0.0f;              // 80..83 (mm)
    float    hatchSpacing            = 0.0f;              // 84..87 (mm; matches geometric hatch pitch)
    float    layerThickness          = 0.0f;              // 88..91 (mm; locked global recoater step)
    float    pointDistance           = 0.0f;              // 92..95 (mm)
    uint32_t pointDelay              = 0;                 // 96..99 (us)
    uint32_t pointExposureTime       = 0;                 // 100..103 (us)
    float    jumpSpeed               = 1000.0f;           // 104..107 (mm/s or calibrated scanner units)
    float    jumpDelay               = 250.0f;            // 108..111 (us; RTC ticks = jumpDelay / 10)
    float    markDelay               = 100.0f;            // 112..115 (us; RTC ticks = markDelay / 10)
    float    polygonDelay            = 50.0f;             // 116..119 (us; RTC ticks = polygonDelay / 10)
    float    laserOnDelay            = 0.0f;              // 120..123 (us)
    float    laserOffDelay           = 0.0f;              // 124..127 (us)
    uint32_t skywritingMode          = 0;                 // 128..131 (0=off, 1=mode1, 2=mode2)
    float    volumetricEnergyDensity = 0.0f;              // 132..135 (J/mm^3)
    float    linearEnergyDensity     = 0.0f;              // 136..139 (J/mm)
    uint32_t flags                   = 0;                 // 140..143 (MARC_PARAM_FLAG_*)
    uint8_t  reserved[48]            = {0};               // 144..191

    /// Convert microsecond delay to SCANLAB RTC [10 us] UINT ticks (rounded to nearest tick)
    [[nodiscard]] static uint32_t toRtc10usTicks(float delay_us) noexcept {
        if (!(delay_us > 0.0f)) return 0u;
        return static_cast<uint32_t>(std::lround(delay_us / 10.0f));
    }
    [[nodiscard]] uint32_t jumpDelayRtcTicks() const noexcept    { return toRtc10usTicks(jumpDelay); }
    [[nodiscard]] uint32_t markDelayRtcTicks() const noexcept    { return toRtc10usTicks(markDelay); }
    [[nodiscard]] uint32_t polygonDelayRtcTicks() const noexcept { return toRtc10usTicks(polygonDelay); }
};
static_assert(sizeof(LaserParamRecord) == 192, "LaserParamRecord must be exactly 192 bytes");

/// @brief Fixed 48-byte Per-Layer Header
struct LayerHeaderV2 {
    uint32_t layerNumber      = 0;                        // 0..3   (0-based layer index)
    float    zHeight          = 0.0f;                     // 4..7   (top of layer print_z, mm)
    float    layerThickness   = 0.0f;                     // 8..11  (mm)
    uint32_t blockCount       = 0;                        // 12..15 (number of ScanBlocks in layer)
    uint32_t totalPrimitives  = 0;                        // 16..19 (sum of primitiveCount across blocks)
    uint32_t payloadBytes     = 0;                        // 20..23 (total bytes of all ScanBlocks in layer)
    float    minLayerTimeSec  = 0.0f;                     // 24..27 (optional minimum layer dwell, s)
    uint32_t layerCrc32       = 0;                        // 28..31 (CRC32 over payloadBytes of ScanBlocks)
    uint8_t  reserved[16]     = {0};                      // 32..47
};
static_assert(sizeof(LayerHeaderV2) == 48, "LayerHeaderV2 must be exactly 48 bytes");

/// @brief Fixed 32-byte Per-Scan-Block Header
struct ScanBlockHeader {
    uint32_t partId           = 0;                        // 0..3   (matches PartEntry::partId)
    uint32_t paramSetId       = 0;                        // 4..7   (matches LaserParamRecord::paramSetId)
    uint32_t geometryType     = 0;                        // 8..11  (GeometryType 101..122)
    uint32_t category         = 0;                        // 12..15 (GeometryCategory 1..5)
    uint32_t primitiveCount   = 0;                        // 16..19 (# of Lines, Points, or Circles)
    uint32_t payloadBytes     = 0;                        // 20..23 (exact primitive byte count following header)
    uint32_t scanOrder        = 0;                        // 24..27 (0-based execution order within layer)
    uint32_t flags            = 0;                        // 28..31 (MARC_BLOCK_FLAG_*)
};
static_assert(sizeof(ScanBlockHeader) == 32, "ScanBlockHeader must be exactly 32 bytes");

/// @brief Fixed 32-byte End-of-File Random-Access Layer Index Record
struct LayerIndexEntry {
    uint64_t fileOffset       = 0;                        // 0..7   (byte offset of LayerHeaderV2)
    uint32_t layerNumber      = 0;                        // 8..11
    uint32_t totalBytes       = 0;                        // 12..15 (sizeof(LayerHeaderV2) + payloadBytes)
    float    zHeight          = 0.0f;                     // 16..19 (mm)
    float    layerThickness   = 0.0f;                     // 20..23 (mm)
    uint32_t blockCount       = 0;                        // 24..27
    uint32_t layerCrc32       = 0;                        // 28..31
};
static_assert(sizeof(LayerIndexEntry) == 32, "LayerIndexEntry must be exactly 32 bytes");

// =============================================================================
// High-Level In-Memory Layer & ScanBlock Containers (Rule of Zero)
// =============================================================================
struct ScanBlock {
    ScanBlockHeader         header;
    std::vector<Line>       lines;   ///< Active when category == GeometryCategory::Hatch
    std::vector<Point>      points;  ///< Active when category == Polyline, Polygon, or Point
    std::vector<CirclePrim> circles; ///< Active when category == GeometryCategory::Circle

    [[nodiscard]] GeometryType type() const noexcept {
        return static_cast<GeometryType>(header.geometryType);
    }
    [[nodiscard]] GeometryCategory category() const noexcept {
        return static_cast<GeometryCategory>(header.category);
    }
};

struct LayerV2 {
    LayerHeaderV2          header;
    std::vector<ScanBlock> blocks;
};

// =============================================================================
// IEEE-802.3 CRC32 Calculator
// =============================================================================
class Crc32 {
public:
    Crc32() noexcept = default;

    void reset() noexcept { state_ = 0xFFFFFFFFu; }
    void update(const void* data, std::size_t len) noexcept;
    [[nodiscard]] uint32_t finalize() const noexcept { return state_ ^ 0xFFFFFFFFu; }

    [[nodiscard]] static uint32_t compute(const void* data, std::size_t len) noexcept {
        Crc32 c;
        c.update(data, len);
        return c.finalize();
    }

    [[nodiscard]] static uint32_t computeHeaderCrc(MarcHeaderV2 hdr_copy) noexcept {
        hdr_copy.headerCrc32 = 0u;
        hdr_copy.fileCrc32   = 0u;
        return compute(&hdr_copy, sizeof(MarcHeaderV2));
    }

private:
    uint32_t state_ = 0xFFFFFFFFu;
};

// =============================================================================
// Streaming Single-Pass .marc v2 Writer
// =============================================================================
class MarcV2Writer {
public:
    MarcV2Writer() = default;
    ~MarcV2Writer() { close_abort(); }

    MarcV2Writer(const MarcV2Writer&)            = delete;
    MarcV2Writer& operator=(const MarcV2Writer&) = delete;
    MarcV2Writer(MarcV2Writer&&) noexcept        = default;
    MarcV2Writer& operator=(MarcV2Writer&&) noexcept = default;

    /// Open output file and write 256-byte placeholder MarcHeaderV2.
    bool open(const std::string& filepath, const MarcHeaderV2& initialHeader);

    /// Stream one ordered layer directly to disk, updating per-part layer bounds,
    /// LayerIndexEntry, layerCrc32, and incremental fileCrc32.
    bool writeLayer(const LayerV2& layer);

    /// Write PartEntry[], LaserParamRecord[], LayerIndexEntry[], optional UTF-8 jobMetaJson,
    /// and seek to byte 0 to write finalized MarcHeaderV2 with headerCrc32 & fileCrc32.
    bool finalize(std::vector<PartEntry> parts,
                  const std::vector<LaserParamRecord>& params,
                  const std::string& jobMetaJson = "");

    [[nodiscard]] const std::string& lastError() const noexcept { return last_error_; }
    [[nodiscard]] const MarcHeaderV2& finalizedHeader() const noexcept { return header_; }

private:
    void close_abort() noexcept;
    bool writeBytesTracked(const void* data, std::size_t len);

    std::ofstream                                   out_;
    MarcHeaderV2                                    header_{};
    Crc32                                           body_crc_;
    std::vector<LayerIndexEntry>                    layer_index_;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> part_layer_bounds_;
    std::string                                     last_error_;
    bool                                            is_open_      = false;
    bool                                            is_finalized_ = false;
};

// =============================================================================
// Standalone Random-Access .marc v2 Reader (Machine Control Ready)
// =============================================================================
class MarcV2Reader {
public:
    MarcV2Reader() = default;
    ~MarcV2Reader() = default;

    MarcV2Reader(const MarcV2Reader&)            = delete;
    MarcV2Reader& operator=(const MarcV2Reader&) = delete;
    MarcV2Reader(MarcV2Reader&&) noexcept        = default;
    MarcV2Reader& operator=(MarcV2Reader&&) noexcept = default;

    /// Peek file magic and format version (1 or 2); returns 0 on error.
    [[nodiscard]] static uint32_t peekVersion(const std::string& filepath) noexcept;

    /// Open .marc v2 file, verify headerCrc32 (and optionally full fileCrc32),
    /// and load PartEntry[], LaserParamRecord[], LayerIndexEntry[], and jobMetaJson.
    bool open(const std::string& filepath, bool verifyFullFileCrc = true);

    /// Close underlying file handle.
    void close() noexcept;

    /// O(1) random-access layer read via LayerIndexEntry::fileOffset + layerCrc32 check.
    bool readLayer(uint32_t layerIdx, LayerV2& outLayer);

    [[nodiscard]] const MarcHeaderV2& header() const noexcept { return header_; }
    [[nodiscard]] const std::vector<PartEntry>& parts() const noexcept { return parts_; }
    [[nodiscard]] const std::vector<LaserParamRecord>& paramTable() const noexcept { return params_; }
    [[nodiscard]] const std::vector<LayerIndexEntry>& layerIndex() const noexcept { return layer_index_; }
    [[nodiscard]] const std::string& jobMetaJson() const noexcept { return job_meta_json_; }
    [[nodiscard]] const std::string& lastError() const noexcept { return last_error_; }

    /// O(1) lookup of a LaserParamRecord by paramSetId (returns nullptr if not found).
    [[nodiscard]] const LaserParamRecord* findParamById(uint32_t paramSetId) const noexcept;

    /// O(1) lookup of a PartEntry by partId (returns nullptr if not found).
    [[nodiscard]] const PartEntry* findPartById(uint32_t partId) const noexcept;

private:
    std::ifstream                             in_;
    MarcHeaderV2                              header_{};
    std::vector<PartEntry>                    parts_;
    std::vector<LaserParamRecord>             params_;
    std::vector<LayerIndexEntry>              layer_index_;
    std::unordered_map<uint32_t, std::size_t> param_id_to_idx_;
    std::unordered_map<uint32_t, std::size_t> part_id_to_idx_;
    std::string                               job_meta_json_;
    std::string                               last_error_;
};

} // namespace Marc
