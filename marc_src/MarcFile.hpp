#pragma once
// =============================================================================
// MarcFile.hpp
// -----------------------------------------------------------------------------
// .marc v2 Streaming Exporter (Slic3r::Print -> MarcV2Writer) and
// .marc v2 Reader -> SVG Layer Visualizer (MarcV2Reader -> marcToSVG).
// =============================================================================

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "../libslic3r/libslic3r.h"
#include "../libslic3r/Print.hpp"
#include "ExportMarcSlice.hpp"
#include "MarcFormatV2.hpp"
#include "ParamTableBuilder.hpp"
#include "marcToSVG.hpp"

namespace Marc {

class MarcFile {
public:
    MarcHeaderV2                  header{};
    std::vector<PartEntry>        parts;
    std::vector<LaserParamRecord> paramTable;
    std::vector<LayerIndexEntry>  indexTable;
    std::vector<LayerV2>          layers;
    std::string                   jobMetaJson;
    std::string                   lastGeneratedSvgDir;

    MarcFile() = default;
    ~MarcFile() = default;

    void initialize();

    /// Stream a sliced Slic3r::Print directly to a self-contained .marc v2 binary file.
    bool exportV2FromPrint(const std::string& filename,
                           const Slic3r::Print& print,
                           const Slic3r::SlmConfig& globalConfig,
                           const std::vector<PartEntry>& buildPlateParts,
                           float bedWidth,
                           float bedDepth);

    /// Write an in-memory MarcFile (header + layers + parts + paramTable + jobMetaJson) as .marc v2.
    bool writeToFile(const std::string& filename);

    /// Read and CRC32-verify a .marc v2 file via MarcV2Reader and generate SvgLayers_Slm SVGs.
    bool readFromFile(const std::string& filename, bool generateSvgs = true);

    /// Render layer SVGs into OutPut/[model]_SvgLayers_Slm(_2, _3, ...).
    int generateSvg(const std::string& filename);

private:
    void generateSVGForMarcFile(const std::string& outputDir);
    void generateSVGForLayer(const LayerV2& layer, const std::string& outputPath);
};

} // namespace Marc
