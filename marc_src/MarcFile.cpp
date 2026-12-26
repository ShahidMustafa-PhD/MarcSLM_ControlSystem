#include "MarcFile.hpp"
#include "DllNotifier.hpp"
#include "Logger.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <unordered_map>

namespace fs = std::filesystem;

namespace Marc {

namespace {

inline GeometryType thermal_to_geometry_type(Marc::ThermalSegmentType t) noexcept {
    return static_cast<GeometryType>(100u + static_cast<uint32_t>(t));
}

std::pair<std::string, std::string> geometry_type_label_and_color(GeometryType type, GeometryCategory category) {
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

        case GeometryType::CoreHatch:        return {"Core Normal Hatch", "green"};
        case GeometryType::OverhangHatch:    return {"Core Overhang Hatch", "orange"};
        case GeometryType::Perimeter:        return {"Core Contour (Volume)", "black"};
        case GeometryType::InfillPattern:    return {"Core Contour Hatch", "purple"};
        case GeometryType::SupportStructure:
            return (category == GeometryCategory::Hatch)
                ? std::make_pair(std::string("Support Hatch"), std::string("olive"))
                : std::make_pair(std::string("External Supports"), std::string("red"));
        default:
            return {"Scan Segment", "blue"};
    }
}

void record_unique_legend(std::vector<std::pair<std::string, std::string>>& legend,
                          const std::string& label,
                          const std::string& color) {
    for (const auto& item : legend) {
        if (item.first == label) return;
    }
    legend.emplace_back(label, color);
}

void emit_non_blocking_warning(const std::string& msg) noexcept {
    try {
        Logger::instance().log("[WARNING] MARC v2 Export - " + msg);
        AlertCallback cb = DllNotifier::alert_callback();
        if (cb != nullptr) {
            cb(static_cast<int>(AlertSeverity::Warning), "MARC Slicer - Parameter Warning", msg.c_str());
        }
    } catch (...) {
    }
}

} // namespace

void MarcFile::initialize() {
    header = MarcHeaderV2{};
    parts.clear();
    paramTable.clear();
    indexTable.clear();
    layers.clear();
    jobMetaJson.clear();
    lastGeneratedSvgDir.clear();
}

bool MarcFile::exportV2FromPrint(const std::string& filename,
                                 const Slic3r::Print& print,
                                 const Slic3r::SlmConfig& globalConfig,
                                 const std::vector<PartEntry>& buildPlateParts,
                                 float bedWidth,
                                 float bedDepth) {
    initialize();

    if (print.objects.empty() || print.objects[0] == nullptr) {
        throw std::runtime_error("No sliced PrintObject available for .marc v2 export.");
    }
    const Slic3r::PrintObject* printObject = print.objects[0];

    // 1. Assemble PartEntry table (from MarcAPI metadata, or synthesize from PrintRegions)
    std::vector<PartEntry> resolved_parts = buildPlateParts;
    if (resolved_parts.empty()) {
        resolved_parts.reserve(print.regions.size());
        for (std::size_t ri = 0; ri < print.regions.size(); ++ri) {
            const Slic3r::PrintRegion* reg = print.regions[ri];
            if (!reg) continue;
            PartEntry pe{};
            pe.partId = (reg->part_id > 0) ? static_cast<uint32_t>(reg->part_id) : static_cast<uint32_t>(ri + 1);
            std::strncpy(pe.partName, reg->part_name.c_str(), sizeof(pe.partName) - 1);
            const std::string base = reg->source_file.empty()
                ? reg->part_name
                : fs::path(reg->source_file).filename().string();
            std::strncpy(pe.sourceFile, base.c_str(), sizeof(pe.sourceFile) - 1);
            pe.scale = 1.0;
            resolved_parts.push_back(pe);
        }
    }

    // 2. Map region_id -> partId and collect per-part SlmConfigs
    const std::size_t num_regions = print.regions.size();
    std::vector<uint32_t> region_part_ids(num_regions, 0u);
    std::unordered_map<uint32_t, Slic3r::SlmConfig> part_configs;

    for (std::size_t ri = 0; ri < num_regions; ++ri) {
        const Slic3r::PrintRegion* reg = print.regions[ri];
        uint32_t pid = static_cast<uint32_t>(ri + 1);
        if (reg && reg->part_id > 0) {
            pid = static_cast<uint32_t>(reg->part_id);
        } else if (ri < resolved_parts.size() && resolved_parts[ri].partId > 0) {
            pid = resolved_parts[ri].partId;
        }
        region_part_ids[ri] = pid;
        if (reg) {
            part_configs[pid] = reg->jconfig;
        }
    }

    // 3. Configure and pre-validate ParamTableBuilder against machine safety limits
    ParamTableBuilder param_builder;
    param_builder.configure(globalConfig, part_configs);
    std::string validation_err;
    std::vector<std::string> validation_warnings;
    if (!param_builder.validateAll(validation_err, validation_warnings)) {
        throw std::runtime_error("Laser parameter safety validation failed: " + validation_err);
    }
    for (const std::string& w : validation_warnings) {
        emit_non_blocking_warning(w);
    }

    // 4. Determine inter-part build-plate execution order (downstream-to-upstream along gas flow)
    std::vector<std::size_t> region_order(num_regions);
    for (std::size_t ri = 0; ri < num_regions; ++ri) region_order[ri] = ri;

    if (num_regions > 1) {
        const double gas_rad = globalConfig.scan_gas_flow_angle * (M_PI / 180.0);
        const double gx = std::cos(gas_rad);
        const double gy = std::sin(gas_rad);

        std::unordered_map<uint32_t, double> part_proj;
        for (const PartEntry& pe : resolved_parts) {
            part_proj[pe.partId] = pe.xpos * gx + pe.ypos * gy;
        }
        // Scan highest projection (most downstream) first so plume blows away from unmelted upstream parts
        std::stable_sort(region_order.begin(), region_order.end(),
                         [&](std::size_t a, std::size_t b) {
                             return part_proj[region_part_ids[a]] > part_proj[region_part_ids[b]];
                         });
    }

    // 5. Prepare initial MarcHeaderV2 and open streaming MarcV2Writer
    MarcHeaderV2 init_hdr{};
    init_hdr.flags               = MARC_HDR_FLAG_CRC32_ENABLED | MARC_HDR_FLAG_PER_PART_SUPPORTS;
    init_hdr.timestamp           = static_cast<uint64_t>(std::time(nullptr));
    init_hdr.layerThickness      = static_cast<float>(globalConfig.layer_thickness);
    init_hdr.firstLayerThickness = static_cast<float>(globalConfig.first_layer_thickness);
    init_hdr.bedWidth            = bedWidth;
    init_hdr.bedDepth            = bedDepth;
    init_hdr.gasFlowAngleDeg     = static_cast<float>(globalConfig.scan_gas_flow_angle);

    std::strncpy(init_hdr.printerId, globalConfig.printer_id.c_str(), sizeof(init_hdr.printerId) - 1);
    std::strncpy(init_hdr.materialId, globalConfig.material_id.c_str(), sizeof(init_hdr.materialId) - 1);
    std::strncpy(init_hdr.slicerVersion, "MarcSLM 2.1.0", sizeof(init_hdr.slicerVersion) - 1);

    MarcV2Writer writer;
    if (!writer.open(filename, init_hdr)) {
        throw std::runtime_error(writer.lastError());
    }

    Marc::Point origin;
    origin.x = -static_cast<float>(Slic3r::unscale(printObject->_copies_shift.x));
    origin.y = -static_cast<float>(Slic3r::unscale(printObject->_copies_shift.y));
    ExportMarcSlice converter(origin);

    std::unordered_map<uint32_t, bool> part_has_supports;

    // 6. Stream every sliced layer in physical execution order
    uint32_t sequential_layer_idx = 0;
    for (const Slic3r::Layer* layer : printObject->layers) {
        if (!layer) continue;

        LayerV2 layer_v2{};
        layer_v2.header.layerNumber     = sequential_layer_idx++;
        layer_v2.header.zHeight         = static_cast<float>(layer->print_z);
        layer_v2.header.layerThickness  = static_cast<float>(layer->height);
        layer_v2.header.minLayerTimeSec = static_cast<float>(std::max(0.0, globalConfig.min_layer_time_sec));

        for (std::size_t ri : region_order) {
            if (ri >= layer->regions.size()) continue;
            const Slic3r::LayerRegion* lreg = layer->regions[ri];
            if (!lreg) continue;

            const uint32_t part_id = region_part_ids[ri];

            for (const Marc::OrderedScanSegment& oseg : lreg->ordered_segments_) {
                const GeometryType gtype = thermal_to_geometry_type(oseg.type);
                if (oseg.is_support) {
                    part_has_supports[part_id] = true;
                }

                switch (oseg.kind) {
                    case OrderedSegmentKind::HatchLines: {
                        if (oseg.lines.empty()) break;
                        ScanBlock blk;
                        converter.convrt(oseg.lines, blk.lines);
                        if (blk.lines.empty()) break;

                        blk.header.partId       = part_id;
                        blk.header.paramSetId   = param_builder.resolveParamSetId(part_id, gtype);
                        blk.header.geometryType = static_cast<uint32_t>(gtype);
                        blk.header.category     = static_cast<uint32_t>(GeometryCategory::Hatch);
                        blk.header.flags        = (oseg.is_support ? MARC_BLOCK_FLAG_IS_SUPPORT : 0u) |
                                                  (oseg.bidirectional ? MARC_BLOCK_FLAG_BIDIRECTIONAL : 0u);
                        layer_v2.blocks.push_back(std::move(blk));
                        break;
                    }

                    case OrderedSegmentKind::OpenPolylines:
                    case OrderedSegmentKind::ClosedPolygons: {
                        const bool is_closed = (oseg.kind == OrderedSegmentKind::ClosedPolygons);
                        const GeometryCategory cat = is_closed
                            ? GeometryCategory::Polygon
                            : GeometryCategory::Polyline;
                        for (const Slic3r::Polyline& pl : oseg.polylines) {
                            if (pl.points.empty()) continue;
                            Marc::Polyline tmp(gtype);
                            converter.convrt(pl, tmp);
                            if (tmp.points.empty()) continue;

                            ScanBlock blk;
                            blk.points              = std::move(tmp.points);
                            blk.header.partId       = part_id;
                            blk.header.paramSetId   = param_builder.resolveParamSetId(part_id, gtype);
                            blk.header.geometryType = static_cast<uint32_t>(gtype);
                            blk.header.category     = static_cast<uint32_t>(cat);
                            blk.header.flags        = (oseg.is_support ? MARC_BLOCK_FLAG_IS_SUPPORT : 0u) |
                                                      (is_closed ? MARC_BLOCK_FLAG_CLOSED_LOOP : 0u);
                            layer_v2.blocks.push_back(std::move(blk));
                        }
                        break;
                    }

                    case OrderedSegmentKind::PointExposures: {
                        if (oseg.points.empty()) break;
                        ScanBlock blk;
                        converter.convrt(oseg.points, blk.points);
                        if (blk.points.empty()) break;

                        blk.header.partId       = part_id;
                        blk.header.paramSetId   = param_builder.resolveParamSetId(part_id, gtype);
                        blk.header.geometryType = static_cast<uint32_t>(gtype);
                        blk.header.category     = static_cast<uint32_t>(GeometryCategory::Point);
                        blk.header.flags        = oseg.is_support ? MARC_BLOCK_FLAG_IS_SUPPORT : 0u;
                        layer_v2.blocks.push_back(std::move(blk));
                        break;
                    }
                }
            }
        }

        if (!writer.writeLayer(layer_v2)) {
            throw std::runtime_error(writer.lastError());
        }
    }

    for (PartEntry& pe : resolved_parts) {
        if (part_has_supports[pe.partId]) {
            pe.flags |= MARC_PART_FLAG_HAS_SUPPORTS;
        }
    }

    // 7. Build embedded UTF-8 Job Metadata & Digital-Thread Manifest JSON
    nlohmann::json meta;
    meta["format"]                     = "MARC_V2";
    meta["slicer_version"]             = "MarcSLM 2.1.0";
    meta["printer_id"]                 = globalConfig.printer_id;
    meta["material_id"]                = globalConfig.material_id;
    meta["global_layer_thickness_mm"]  = globalConfig.layer_thickness;
    meta["first_layer_thickness_mm"]   = globalConfig.first_layer_thickness;
    meta["bed_width_mm"]               = bedWidth;
    meta["bed_depth_mm"]               = bedDepth;
    meta["gas_flow_angle_deg"]         = globalConfig.scan_gas_flow_angle;
    meta["total_layers"]               = sequential_layer_idx;

    nlohmann::json jparts = nlohmann::json::array();
    for (const PartEntry& pe : resolved_parts) {
        jparts.push_back({
            {"part_id", pe.partId},
            {"part_name", std::string(pe.partName)},
            {"source_file", std::string(pe.sourceFile)},
            {"xpos_mm", pe.xpos},
            {"ypos_mm", pe.ypos},
            {"zpos_mm", pe.zpos},
            {"has_custom_config", (pe.flags & MARC_PART_FLAG_HAS_CUSTOM_CONFIG) != 0u},
            {"has_supports", (pe.flags & MARC_PART_FLAG_HAS_SUPPORTS) != 0u}
        });
    }
    meta["parts"] = std::move(jparts);

    nlohmann::json jparams = nlohmann::json::array();
    for (const LaserParamRecord& rec : param_builder.records()) {
        jparams.push_back({
            {"param_set_id", rec.paramSetId},
            {"part_id", rec.partId},
            {"style_id", rec.legacyStyleId},
            {"thermal_segment", rec.thermalSegment},
            {"name", std::string(rec.name)},
            {"laser_mode", rec.laserMode},
            {"laser_power_w", rec.laserPower},
            {"laser_speed_mm_s", rec.laserSpeed},
            {"hatch_spacing_mm", rec.hatchSpacing},
            {"layer_thickness_mm", rec.layerThickness},
            {"ved_j_mm3", rec.volumetricEnergyDensity},
            {"led_j_mm", rec.linearEnergyDensity},
            {"jump_delay_us", rec.jumpDelay},
            {"mark_delay_us", rec.markDelay},
            {"polygon_delay_us", rec.polygonDelay}
        });
    }
    meta["laser_param_sets"] = std::move(jparams);

    const std::string meta_str = meta.dump(2);

    if (!writer.finalize(std::move(resolved_parts), param_builder.records(), meta_str)) {
        throw std::runtime_error(writer.lastError());
    }

    this->header      = writer.finalizedHeader();
    this->paramTable  = param_builder.records();
    this->jobMetaJson = meta_str;
    return true;
}

bool MarcFile::writeToFile(const std::string& filename) {
    MarcV2Writer writer;
    if (!writer.open(filename, this->header)) {
        std::cerr << writer.lastError() << std::endl;
        return false;
    }
    for (const LayerV2& l : this->layers) {
        if (!writer.writeLayer(l)) {
            std::cerr << writer.lastError() << std::endl;
            return false;
        }
    }
    if (!writer.finalize(this->parts, this->paramTable, this->jobMetaJson)) {
        std::cerr << writer.lastError() << std::endl;
        return false;
    }
    this->header = writer.finalizedHeader();
    return true;
}

bool MarcFile::readFromFile(const std::string& filename, bool generateSvgs) {
    initialize();

    MarcV2Reader reader;
    if (!reader.open(filename, /*verifyFullFileCrc=*/true)) {
        std::cerr << "MarcV2Reader::open failed: " << reader.lastError() << std::endl;
        return false;
    }

    this->header      = reader.header();
    this->parts       = reader.parts();
    this->paramTable  = reader.paramTable();
    this->indexTable  = reader.layerIndex();
    this->jobMetaJson = reader.jobMetaJson();

    this->layers.resize(this->header.totalLayers);
    for (uint32_t i = 0; i < this->header.totalLayers; ++i) {
        if (!reader.readLayer(i, this->layers[i])) {
            std::cerr << "MarcV2Reader::readLayer(" << i << ") failed: " << reader.lastError() << std::endl;
            return false;
        }
    }

    reader.close();

    if (generateSvgs) {
        this->generateSvg(filename);
    }
    return true;
}

int MarcFile::generateSvg(const std::string& filename) {
    fs::path marcPath(filename);
    std::error_code ec;

    fs::path outputRootDir = marcPath.parent_path();
    if (outputRootDir.empty()) {
        outputRootDir = fs::current_path(ec) / "OutPut";
        ec.clear();
    }
    fs::create_directories(outputRootDir, ec);

    std::string stem = marcPath.stem().string();
    const std::string sliceSuffix = "_Slice";
    if (stem.size() > sliceSuffix.size() &&
        stem.compare(stem.size() - sliceSuffix.size(), sliceSuffix.size(), sliceSuffix) == 0) {
        stem.erase(stem.size() - sliceSuffix.size());
    }
    if (stem.empty()) {
        stem = "Model";
    }

    const std::string baseFolderName = stem + "_SvgLayers_Slm";
    fs::path svgDirPath = outputRootDir / baseFolderName;
    int folderIndex = 2;
    ec.clear();
    while (fs::exists(svgDirPath, ec)) {
        svgDirPath = outputRootDir / (baseFolderName + "_" + std::to_string(folderIndex));
        ++folderIndex;
        ec.clear();
    }

    this->lastGeneratedSvgDir = svgDirPath.string();
    generateSVGForMarcFile(this->lastGeneratedSvgDir);
    return 0;
}

void MarcFile::generateSVGForMarcFile(const std::string& outputDir) {
    std::error_code ec;
    fs::create_directories(outputDir, ec);

    for (const LayerV2& layer : this->layers) {
        std::string outputPath = (fs::path(outputDir) / ("Layer" + std::to_string(layer.header.layerNumber) + ".svg")).string();
        generateSVGForLayer(layer, outputPath);
    }
}

void MarcFile::generateSVGForLayer(const LayerV2& layer, const std::string& outputPath) {
    Marc::marcToSVG svgGenerator(outputPath.c_str());
    svgGenerator.draw_build_plate(80.0f);

    std::vector<std::pair<std::string, std::string>> legend_items;

    for (const ScanBlock& blk : layer.blocks) {
        const GeometryType gtype    = blk.type();
        const GeometryCategory cat  = blk.category();
        const auto [label, color]   = geometry_type_label_and_color(gtype, cat);

        switch (cat) {
            case GeometryCategory::Hatch: {
                if (blk.lines.empty()) break;
                record_unique_legend(legend_items, label, color);
                svgGenerator.draw(blk.lines, color, 0.025f);
                break;
            }
            case GeometryCategory::Polyline: {
                if (blk.points.empty()) break;
                record_unique_legend(legend_items, label, color);
                Marc::Polyline pl(gtype);
                pl.points = blk.points;
                svgGenerator.draw(pl, color, 0.02f);
                break;
            }
            case GeometryCategory::Polygon: {
                if (blk.points.empty()) break;
                record_unique_legend(legend_items, label, color);
                Marc::Polygon pg(gtype);
                pg.points = blk.points;
                svgGenerator.draw(pg, color, 0.02f);
                break;
            }
            case GeometryCategory::Point: {
                if (blk.points.empty()) break;
                record_unique_legend(legend_items, label, color);
                svgGenerator.draw(blk.points, color, 0.08f);
                break;
            }
            case GeometryCategory::Circle: {
                if (blk.circles.empty()) break;
                record_unique_legend(legend_items, label, color);
                for (const CirclePrim& c : blk.circles) {
                    svgGenerator.draw(c.center, color, std::max(0.08f, c.radius));
                }
                break;
            }
        }
    }

    svgGenerator.draw_legend_box(legend_items);
    svgGenerator.Close();
}

} // namespace Marc
