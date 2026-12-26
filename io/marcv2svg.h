#pragma once
// ============================================================================
// marcv2svg.h - Standalone .marc v2 -> SVG layer renderer.
// ============================================================================
// Renders Marc::LayerV2 (and its ordered ScanBlocks) directly, with no Slic3r,
// Clipper, or Qt dependencies. Covers all 5 GeometryCategory types and all 22
// thermal segments, emits semantic <g> groups (data-part-id / data-param-set-id /
// data-segment / data-scan-order), and frames the build plate around center
// (0,0) using MarcHeaderV2::bedWidth / bedDepth.
// ============================================================================

#include "MarcFormatV2.hpp"

#include <string>

namespace marc {

class MarcV2SvgWriter {
public:
    struct Options {
        double defaultBedMm = 200.0; // fallback when header bed dims are unset
        double marginMm     = 10.0;  // padding around the bed in the viewBox
    };

    explicit MarcV2SvgWriter(Options opt = Options{}) : m_opt(opt) {}

    // Write one layer to an SVG file. reader supplies bed dimensions and
    // part/param metadata for semantic attributes. Returns false on I/O error.
    bool writeLayer(const Marc::MarcV2Reader& reader,
                    const Marc::LayerV2& layer,
                    const std::string& filePath) const;

private:
    Options m_opt;
};

} // namespace marc
