#pragma once
// ============================================================================
// thermalsegmentpalette.h - Thermal segment -> (label, color) mapping.
// ============================================================================
// Mirrors the slicer reference mapping in MarcFile.cpp (geometry_type_label_and_color)
// so .marc v2 SVG rendering and UI logging use identical, human-readable labels
// and consistent colors for all 22 thermal segments (GeometryType 101..122)
// plus the legacy types (1..5).
// ============================================================================

#include "MarcFormatV2.hpp"

namespace marc {

struct ThermalSegmentStyle {
    const char* label;
    const char* color;
};

// Returns the human-readable label + SVG color for a GeometryType.
// `category` disambiguates SupportStructure: Hatch -> "Support Hatch" (olive),
// any other category -> "External Supports" (red).
inline ThermalSegmentStyle thermalSegmentStyle(Marc::GeometryType type,
                                               Marc::GeometryCategory category) {
    using Marc::GeometryType;
    using Marc::GeometryCategory;
    switch (type) {
        case GeometryType::Thermal_CoreContour_Volume:               return {"Core Contour (Volume)", "black"};
        case GeometryType::Thermal_CoreContour_Overhang:             return {"Core Contour (Overhang)", "maroon"};
        case GeometryType::Thermal_HollowShell1Contour_Volume:       return {"Shell 1 Contour (Volume)", "blue"};
        case GeometryType::Thermal_HollowShell1Contour_Overhang:     return {"Shell 1 Contour (Overhang)", "darkblue"};
        case GeometryType::Thermal_HollowShell2Contour_Volume:       return {"Shell 2 Contour (Volume)", "yellow"};
        case GeometryType::Thermal_HollowShell2Contour_Overhang:     return {"Shell 2 Contour (Overhang)", "darkgreen"};
        case GeometryType::Thermal_CoreOverhangHatch:                return {"Core Overhang Hatch", "orange"};
        case GeometryType::Thermal_CoreNormalHatch:                  return {"Core Normal Hatch", "green"};
        case GeometryType::Thermal_CoreContourHatch:                 return {"Core Contour Hatch", "purple"};
        case GeometryType::Thermal_HollowShell1OverhangHatch:        return {"Shell 1 Overhang Hatch", "pink"};
        case GeometryType::Thermal_HollowShell1NormalHatch:          return {"Shell 1 Normal Hatch", "cyan"};
        case GeometryType::Thermal_HollowShell1ContourHatch:         return {"Shell 1 Contour Hatch", "magenta"};
        case GeometryType::Thermal_HollowShell2OverhangHatch:        return {"Shell 2 Overhang Hatch", "brown"};
        case GeometryType::Thermal_HollowShell2NormalHatch:          return {"Shell 2 Normal Hatch", "gray"};
        case GeometryType::Thermal_HollowShell2ContourHatch:         return {"Shell 2 Contour Hatch", "lime"};
        case GeometryType::Thermal_SupportContourVolume:             return {"Support Contour (Volume)", "navy"};
        case GeometryType::Thermal_SupportHatch:                     return {"Support Hatch", "olive"};
        case GeometryType::Thermal_PointSequence:                    return {"Point Sequence", "teal"};
        case GeometryType::Thermal_ExternalSupports:                 return {"External Supports", "red"};
        case GeometryType::Thermal_CoreContourHatchOverhang:         return {"Core Contour Overhang Hatch", "coral"};
        case GeometryType::Thermal_HollowShell1ContourHatchOverhang: return {"Shell 1 Contour Overhang Hatch", "indigo"};
        case GeometryType::Thermal_HollowShell2ContourHatchOverhang: return {"Shell 2 Contour Overhang Hatch", "violet"};

        case GeometryType::CoreHatch:     return {"Core Normal Hatch", "green"};
        case GeometryType::OverhangHatch: return {"Core Overhang Hatch", "orange"};
        case GeometryType::Perimeter:     return {"Core Contour (Volume)", "black"};
        case GeometryType::InfillPattern: return {"Core Contour Hatch", "purple"};
        case GeometryType::SupportStructure:
            return (category == GeometryCategory::Hatch)
                ? ThermalSegmentStyle{"Support Hatch", "olive"}
                : ThermalSegmentStyle{"External Supports", "red"};
        default:
            return {"Scan Segment", "blue"};
    }
}

struct ThermalSegmentDarkColor {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
    const char* hex;
    uint8_t bitIndex; // 0..21 corresponding to Thermal style IDs 1..22
};

[[nodiscard]] constexpr uint32_t packRgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255u) noexcept {
    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8u) |
           (static_cast<uint32_t>(b) << 16u) |
           (static_cast<uint32_t>(a) << 24u);
}

// High-contrast 22-segment color palette tuned for dark industrial 3D viewports (#141923).
// Preserves thermalSegmentStyle() above untouched for white-background SVG export.
[[nodiscard]] inline ThermalSegmentDarkColor thermalSegmentDarkColor(
    Marc::GeometryType type,
    Marc::GeometryCategory category) noexcept {
    using Marc::GeometryType;
    using Marc::GeometryCategory;
    switch (type) {
        case GeometryType::Thermal_CoreContour_Volume:               return {248, 250, 252, 255, "#F8FAFC", 0};
        case GeometryType::Thermal_CoreContour_Overhang:             return {251, 113, 133, 255, "#FB7185", 1};
        case GeometryType::Thermal_HollowShell1Contour_Volume:       return { 56, 189, 248, 255, "#38BDF8", 2};
        case GeometryType::Thermal_HollowShell1Contour_Overhang:     return { 96, 165, 250, 255, "#60A5FA", 3};
        case GeometryType::Thermal_HollowShell2Contour_Volume:       return {250, 204,  21, 255, "#FACC15", 4};
        case GeometryType::Thermal_HollowShell2Contour_Overhang:     return { 52, 211, 153, 255, "#34D399", 5};
        case GeometryType::Thermal_CoreOverhangHatch:                return {251, 146,  60, 255, "#FB923C", 6};
        case GeometryType::Thermal_CoreNormalHatch:                  return { 74, 222, 128, 255, "#4ADE80", 7};
        case GeometryType::Thermal_CoreContourHatch:                 return {192, 132, 252, 255, "#C084FC", 8};
        case GeometryType::Thermal_HollowShell1OverhangHatch:        return {244, 114, 182, 255, "#F472B6", 9};
        case GeometryType::Thermal_HollowShell1NormalHatch:          return { 34, 211, 238, 255, "#22D3EE", 10};
        case GeometryType::Thermal_HollowShell1ContourHatch:         return {232, 121, 249, 255, "#E879F9", 11};
        case GeometryType::Thermal_HollowShell2OverhangHatch:        return {245, 158,  11, 255, "#F59E0B", 12};
        case GeometryType::Thermal_HollowShell2NormalHatch:          return {148, 163, 184, 255, "#94A3B8", 13};
        case GeometryType::Thermal_HollowShell2ContourHatch:         return {163, 230,  53, 255, "#A3E635", 14};
        case GeometryType::Thermal_SupportContourVolume:             return {129, 140, 248, 255, "#818CF8", 15};
        case GeometryType::Thermal_SupportHatch:                     return {190, 242, 100, 255, "#BEF264", 16};
        case GeometryType::Thermal_PointSequence:                    return { 45, 212, 191, 255, "#2DD4BF", 17};
        case GeometryType::Thermal_ExternalSupports:                 return {248, 113, 113, 255, "#F87171", 18};
        case GeometryType::Thermal_CoreContourHatchOverhang:         return {253, 186, 116, 255, "#FDBA74", 19};
        case GeometryType::Thermal_HollowShell1ContourHatchOverhang: return {167, 139, 250, 255, "#A78BFA", 20};
        case GeometryType::Thermal_HollowShell2ContourHatchOverhang: return {221, 214, 254, 255, "#DDD6FE", 21};

        case GeometryType::Perimeter:     return {248, 250, 252, 255, "#F8FAFC", 0};
        case GeometryType::OverhangHatch: return {251, 146,  60, 255, "#FB923C", 6};
        case GeometryType::CoreHatch:     return { 74, 222, 128, 255, "#4ADE80", 7};
        case GeometryType::InfillPattern: return {192, 132, 252, 255, "#C084FC", 8};
        case GeometryType::SupportStructure:
            return (category == GeometryCategory::Hatch)
                ? ThermalSegmentDarkColor{190, 242, 100, 255, "#BEF264", 16}
                : ThermalSegmentDarkColor{248, 113, 113, 255, "#F87171", 18};
        default:
            return { 56, 189, 248, 255, "#38BDF8", 7};
    }
}

[[nodiscard]] inline ThermalSegmentDarkColor thermalStyleIdDarkColor(uint32_t styleId) noexcept {
    return thermalSegmentDarkColor(Marc::styleIdToGeometryType(styleId), Marc::GeometryCategory::Hatch);
}

[[nodiscard]] inline const char* thermalStyleIdDisplayLabel(uint32_t styleId) noexcept {
    const Marc::GeometryType gt = Marc::styleIdToGeometryType(styleId);
    return thermalSegmentStyle(gt, Marc::GeometryCategory::Hatch).label;
}

} // namespace marc
