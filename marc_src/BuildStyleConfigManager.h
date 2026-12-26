#pragma once
#include <string>
#include <nlohmann/json.hpp>
#include <vector>
#include <fstream>
#include <cmath>
#include "../libslic3r/SlmConfig.hpp"
#include "JsoncStripper.hpp"
#include <iostream>

struct BuildStyle {
    int id = 0;
    std::string name;
    std::string description;
    int laserId = 1;
    int laserMode = 0;
    double laserPower = 0.0;
    double laserFocus = 0.0;
    double laserSpeed = 0.0;
    double hatchSpacing = 0.0;
    double layerThickness = 0.0;
    double pointDistance = 0.0;
    int pointDelay = 0;
    int pointExposureTime = 0;
    double jumpSpeed = 1000.0;
    double jumpDelay = 250.0;
    double markDelay = 100.0;
    double polygonDelay = 50.0;
    double laserOnDelay = 0.0;
    double laserOffDelay = 0.0;
    int skywritingMode = 0;
    double hatchSize = 0.0;
};

inline void from_json(const nlohmann::json& j, BuildStyle& style) {
    auto safeGet = [&j](const std::string& key, auto& value, const auto& defaultValue) {
        try {
            if (j.contains(key) && !j[key].is_null()) {
                value = j[key].get<std::decay_t<decltype(value)>>();
            } else {
                value = defaultValue;
            }
        } catch (const std::exception& e) {
            std::cerr << "Warning: Error parsing key '" << key << "': " << e.what()
                      << ". Using default value." << std::endl;
            value = defaultValue;
        }
    };

    safeGet("id", style.id, 0);
    safeGet("name", style.name, "");
    safeGet("description", style.description, "");
    safeGet("laserId", style.laserId, 1);
    safeGet("laserMode", style.laserMode, 0);
    safeGet("laserPower", style.laserPower, 0.0);
    safeGet("laserFocus", style.laserFocus, 0.0);
    safeGet("laserSpeed", style.laserSpeed, 0.0);
    safeGet("hatchSpacing", style.hatchSpacing, 0.0);
    safeGet("layerThickness", style.layerThickness, 0.0);
    safeGet("pointDistance", style.pointDistance, 0.0);
    safeGet("pointDelay", style.pointDelay, 0);
    safeGet("pointExposureTime", style.pointExposureTime, 0);
    safeGet("jumpSpeed", style.jumpSpeed, 1000.0);
    safeGet("jumpDelay", style.jumpDelay, 250.0);
    safeGet("markDelay", style.markDelay, 100.0);
    safeGet("polygonDelay", style.polygonDelay, 50.0);
    safeGet("laserOnDelay", style.laserOnDelay, 0.0);
    safeGet("laserOffDelay", style.laserOffDelay, 0.0);
    safeGet("skywritingMode", style.skywritingMode, 0);
    safeGet("hatchSize", style.hatchSize, 0.0);
}

inline void to_json(nlohmann::json& j, const BuildStyle& style) {
    j = nlohmann::json{
        {"id", style.id},
        {"name", style.name},
        {"description", style.description},
        {"laserId", style.laserId},
        {"laserMode", style.laserMode},
        {"laserPower", style.laserPower},
        {"laserFocus", style.laserFocus},
        {"laserSpeed", style.laserSpeed},
        {"hatchSpacing", style.hatchSpacing},
        {"layerThickness", style.layerThickness},
        {"pointDistance", style.pointDistance},
        {"pointDelay", style.pointDelay},
        {"pointExposureTime", style.pointExposureTime},
        {"jumpSpeed", style.jumpSpeed},
        {"jumpDelay", style.jumpDelay},
        {"markDelay", style.markDelay},
        {"polygonDelay", style.polygonDelay},
        {"laserOnDelay", style.laserOnDelay},
        {"laserOffDelay", style.laserOffDelay},
        {"skywritingMode", style.skywritingMode},
        {"hatchSize", style.hatchSize}
    };
}

class ConfigurationManager {
public:
    std::vector<BuildStyle> buildStyles;

    bool loadFromFile(const std::filesystem::path& configfile_json) {
        try {
            Marc::JsoncStripResult stripped = Marc::load_and_strip_jsonc_file(configfile_json);
            if (!stripped.ok) {
                std::cerr << stripped.error_message << std::endl;
                return false;
            }

            nlohmann::json jsonData;
            try {
                jsonData = nlohmann::json::parse(stripped.stripped);
            } catch (const std::exception& e) {
                std::cerr << "Error parsing JSON '" << configfile_json.string() << "': " << e.what() << std::endl;
                return false;
            }

            if (jsonData.contains("buildStyles") && jsonData["buildStyles"].is_array()) {
                buildStyles.clear();
                buildStyles.reserve(jsonData["buildStyles"].size());
                for (const auto& styleJson : jsonData["buildStyles"]) {
                    BuildStyle style;
                    from_json(styleJson, style);
                    buildStyles.push_back(style);
                }
            } else {
                std::cerr << "JSON file does not contain 'buildStyles' array" << std::endl;
                return false;
            }

            return !buildStyles.empty();
        } catch (const std::exception& e) {
            std::cerr << "Unexpected error loading build styles: " << e.what() << std::endl;
            return false;
        }
    }

    bool saveToFile(const std::filesystem::path& configfile_json) const {
        try {
            nlohmann::json jsonData;
            jsonData["buildStyles"] = buildStyles;
            std::ofstream output(configfile_json);
            if (!output.is_open()) return false;
            output << jsonData.dump(4);
            return true;
        } catch (...) {
            return false;
        }
    }

    std::vector<BuildStyle> getStyles() { return this->buildStyles; }
};

namespace Marc {

class SlmConfigReader {
public:
    static bool loadFromFile(const std::string& filepath,
                             Slic3r::SlmConfig& config,
                             std::string* out_error = nullptr) {
        try {
            JsoncStripResult stripped = load_and_strip_jsonc_file(std::filesystem::path(filepath));
            if (!stripped.ok) {
                if (out_error) *out_error = stripped.error_message;
                std::cerr << stripped.error_message << std::endl;
                return false;
            }

            nlohmann::json j;
            try {
                j = nlohmann::json::parse(stripped.stripped);
            } catch (const std::exception& e) {
                const std::string err = "JSON parse error in '" + filepath + "': " + e.what();
                if (out_error) *out_error = err;
                std::cerr << err << std::endl;
                return false;
            }

            if (!j.is_object()) {
                const std::string err = "Configuration root in '" + filepath + "' must be a JSON object.";
                if (out_error) *out_error = err;
                std::cerr << err << std::endl;
                return false;
            }

            return loadFromJson(j, config, out_error);
        } catch (const std::exception& e) {
            const std::string err = "Error loading config file '" + filepath + "': " + e.what();
            if (out_error) *out_error = err;
            std::cerr << err << std::endl;
            return false;
        }
    }

    static bool loadFromString(const std::string& json_str,
                               Slic3r::SlmConfig& config,
                               std::string* out_error = nullptr) {
        try {
            JsoncStripResult stripped = strip_jsonc_comments(json_str, "<string>");
            if (!stripped.ok) {
                if (out_error) *out_error = stripped.error_message;
                std::cerr << stripped.error_message << std::endl;
                return false;
            }
            nlohmann::json j = nlohmann::json::parse(stripped.stripped);
            if (!j.is_object()) {
                const std::string err = "Configuration root in JSON string must be a JSON object.";
                if (out_error) *out_error = err;
                return false;
            }
            return loadFromJson(j, config, out_error);
        } catch (const std::exception& e) {
            const std::string err = std::string("Error parsing JSON string: ") + e.what();
            if (out_error) *out_error = err;
            std::cerr << err << std::endl;
            return false;
        }
    }

private:
    template <typename T>
    static bool getStrictNumber(const nlohmann::json& obj,
                                const char* key,
                                T& dst,
                                std::string* out_error) {
        if (!obj.contains(key) || obj[key].is_null()) return true;
        if (!obj[key].is_number()) {
            if (out_error) *out_error = std::string("Field '") + key + "' in buildStyles must be numeric.";
            return false;
        }
        const double val = obj[key].get<double>();
        if (!std::isfinite(val)) {
            if (out_error) *out_error = std::string("Field '") + key + "' in buildStyles must be finite.";
            return false;
        }
        dst = static_cast<T>(val);
        return true;
    }

    static bool parseBuildStylesSection(const nlohmann::json& styles_arr,
                                        Slic3r::SlmConfig& config,
                                        std::string* out_error) {
        if (!styles_arr.is_array()) {
            if (out_error) *out_error = "'buildStyles' must be a JSON array.";
            return false;
        }

        for (std::size_t idx = 0; idx < styles_arr.size(); ++idx) {
            const nlohmann::json& item = styles_arr[idx];
            if (!item.is_object()) {
                if (out_error) *out_error = "Entry #" + std::to_string(idx) + " in 'buildStyles' must be a JSON object.";
                return false;
            }

            int target_id = 0;
            if (item.contains("id") && !item["id"].is_null()) {
                if (!item["id"].is_number_integer()) {
                    if (out_error) *out_error = "buildStyles[" + std::to_string(idx) + "].id must be an integer (1..22).";
                    return false;
                }
                target_id = item["id"].get<int>();
                if (target_id < 1 || target_id > 22) {
                    if (out_error) {
                        *out_error = "buildStyles[" + std::to_string(idx) + "].id=" +
                                     std::to_string(target_id) + " is out of valid range [1..22].";
                    }
                    return false;
                }
            }

            if (item.contains("name") && !item["name"].is_null()) {
                if (!item["name"].is_string()) {
                    if (out_error) *out_error = "buildStyles[" + std::to_string(idx) + "].name must be a string.";
                    return false;
                }
                const std::string nm = item["name"].get<std::string>();
                const int by_name = config.find_style_id_by_name(nm);
                if (target_id == 0) {
                    if (by_name == 0) {
                        if (out_error) {
                            *out_error = "Unknown thermal buildStyle name '" + nm +
                                         "' at buildStyles[" + std::to_string(idx) + "].";
                        }
                        return false;
                    }
                    target_id = by_name;
                } else if (by_name != 0 && by_name != target_id) {
                    if (out_error) {
                        *out_error = "Conflicting id=" + std::to_string(target_id) +
                                     " and name='" + nm + "' (canonical id=" + std::to_string(by_name) +
                                     ") at buildStyles[" + std::to_string(idx) + "].";
                    }
                    return false;
                }
            }

            if (target_id < 1 || target_id > 22) {
                if (out_error) {
                    *out_error = "buildStyles[" + std::to_string(idx) +
                                 "] must specify either 'id' (1..22) or a valid thermal segment 'name'.";
                }
                return false;
            }

            Slic3r::LaserStyleConfig& dst = config.style_by_id(target_id);
            if (item.contains("description") && item["description"].is_string()) {
                dst.description = item["description"].get<std::string>();
            }

            if (!getStrictNumber(item, "laserId",           dst.laserId,           out_error)) return false;
            if (!getStrictNumber(item, "laserMode",         dst.laserMode,         out_error)) return false;
            if (!getStrictNumber(item, "laserPower",        dst.laserPower,        out_error)) return false;
            if (!getStrictNumber(item, "laserFocus",        dst.laserFocus,        out_error)) return false;
            if (!getStrictNumber(item, "laserSpeed",        dst.laserSpeed,        out_error)) return false;
            if (!getStrictNumber(item, "hatchSpacing",      dst.hatchSpacing,      out_error)) return false;
            if (!getStrictNumber(item, "layerThickness",    dst.layerThickness,    out_error)) return false;
            if (!getStrictNumber(item, "pointDistance",     dst.pointDistance,     out_error)) return false;
            if (!getStrictNumber(item, "pointDelay",        dst.pointDelay,        out_error)) return false;
            if (!getStrictNumber(item, "pointExposureTime", dst.pointExposureTime, out_error)) return false;
            if (!getStrictNumber(item, "jumpSpeed",         dst.jumpSpeed,         out_error)) return false;
            if (!getStrictNumber(item, "jumpDelay",         dst.jumpDelay,         out_error)) return false;
            if (!getStrictNumber(item, "markDelay",         dst.markDelay,         out_error)) return false;
            if (!getStrictNumber(item, "polygonDelay",      dst.polygonDelay,      out_error)) return false;
            if (!getStrictNumber(item, "laserOnDelay",      dst.laserOnDelay,      out_error)) return false;
            if (!getStrictNumber(item, "laserOffDelay",     dst.laserOffDelay,     out_error)) return false;
            if (!getStrictNumber(item, "skywritingMode",    dst.skywritingMode,    out_error)) return false;

            if (item.contains("hatchSpacing") && !item["hatchSpacing"].is_null()) {
                dst.explicit_hatch_spacing = true;
            }
            if ((item.contains("laserPower") && !item["laserPower"].is_null()) ||
                (item.contains("laserSpeed") && !item["laserSpeed"].is_null())) {
                dst.explicit_power_speed = true;
            }
        }

        return true;
    }

    static bool loadFromJson(const nlohmann::json& j,
                             Slic3r::SlmConfig& config,
                             std::string* out_error = nullptr) {
        // Metadata & Machine Safety Envelope
        getValueIfExists(j, "printer_id",         config.printer_id);
        getValueIfExists(j, "material_id",        config.material_id);
        getValueIfExists(j, "min_layer_time_sec", config.min_layer_time_sec);
        if (j.contains("machine_limits") && j["machine_limits"].is_object()) {
            const auto& ml = j["machine_limits"];
            getValueIfExists(ml, "max_laser_power_w",    config.machine_limits.max_laser_power_w);
            getValueIfExists(ml, "max_scan_speed_mm_s",  config.machine_limits.max_scan_speed_mm_s);
            getValueIfExists(ml, "max_jump_speed_mm_s",  config.machine_limits.max_jump_speed_mm_s);
            getValueIfExists(ml, "min_hatch_spacing_mm", config.machine_limits.min_hatch_spacing_mm);
            getValueIfExists(ml, "max_ved_warn_j_mm3",   config.machine_limits.max_ved_warn_j_mm3);
        }

        const bool top_hatch_set     = j.contains("hatch_spacing") && !j["hatch_spacing"].is_null();
        const bool top_sup_hatch_set = j.contains("support_hatch_spacing") && !j["support_hatch_spacing"].is_null();
        const bool top_sup_power_set = j.contains("support_laser_power") && !j["support_laser_power"].is_null();
        const bool top_sup_speed_set = j.contains("support_laser_speed") && !j["support_laser_speed"].is_null();

        // If a sparse per-part JSON overrides top-level hatch_spacing / support_hatch_spacing,
        // allow it to update inherited styles unless this same JSON's buildStyles overrides them.
        if (top_hatch_set) {
            for (int id : {7, 8, 9}) config.style_by_id(id).explicit_hatch_spacing = false;
        }
        if (top_sup_hatch_set) {
            for (int id : {16, 17, 19}) config.style_by_id(id).explicit_hatch_spacing = false;
        }
        if (top_sup_power_set || top_sup_speed_set) {
            for (int id : {16, 17, 19}) config.style_by_id(id).explicit_power_speed = false;
        }

        // CONSTANT settings
        getValueIfExists(j, "beam_diameter", config.beam_diameter);
        getValueIfExists(j, "layer_thickness", config.layer_thickness);
        getValueIfExists(j, "first_layer_thickness", config.first_layer_thickness);
        getValueIfExists(j, "hatch_spacing", config.hatch_spacing);
        getValueIfExists(j, "hatch_angle", config.hatch_angle);
        getValueIfExists(j, "island_width", config.island_width);
        getValueIfExists(j, "island_height", config.island_height);
        getValueIfExists(j, "threads", config.threads);
        getValueIfExists(j, "z_steps_per_mm", config.z_steps_per_mm);
        getValueIfExists(j, "anchors", config.anchors);
        getValueIfExists(j, "perimeters", config.perimeters);
        getValueIfExists(j, "anchors_layer_thickness", config.anchors_layer_thickness);
        getValueIfExists(j, "xy_size_compensation", config.xy_size_compensation);
        getValueIfExists(j, "regions_overlap", config.regions_overlap);
        getValueIfExists(j, "overhangs_angle", config.overhangs_angle);
        getValueIfExists(j, "external_perimeters_first", config.external_perimeters_first);

        // LEGACY 2D SUPPORT SETTINGS
        getValueIfExists(j, "perimeter_hatch_spacing", config.perimeter_hatch_spacing);
        getValueIfExists(j, "support_material_spacing", config.support_material_spacing);
        getValueIfExists(j, "support_material_angle", config.support_material_angle);
        getValueIfExists(j, "support_material_model_clearance", config.support_material_model_clearance);
        getValueIfExists(j, "support_material_pillar_size", config.support_material_pillar_size);
        getValueIfExists(j, "support_material_pillar_spacing", config.support_material_pillar_spacing);

        getValueIfExists(j, "adaptive_slicing", config.adaptive_slicing);
        getValueIfExists(j, "fill_density", config.fill_density);
        getValueIfExists(j, "complete_objects", config.complete_objects);
        getValueIfExists(j, "duplicate_distance", config.duplicate_distance);
        getValueIfExists(j, "fill_gaps", config.fill_gaps);
        getValueIfExists(j, "extra_perimeters", config.extra_perimeters);
        getValueIfExists(j, "thin_walls", config.thin_walls);
        getValueIfExists(j, "infill_first", config.infill_first);
        getValueIfExists(j, "overhangs", config.overhangs);
        getValueIfExists(j, "support_material", config.support_material);
        getValueIfExists(j, "match_horizontal_surfaces", config.match_horizontal_surfaces);
        getValueIfExists(j, "interface_shells", config.interface_shells);
        getValueIfExists(j, "support_material_max_layers", config.support_material_max_layers);
        getValueIfExists(j, "support_material_enforce_layers", config.support_material_enforce_layers);
        getValueIfExists(j, "support_material_threshold", config.support_material_threshold);

        // 3D MESH-BASED DMLS SUPPORT SETTINGS
        getValueIfExists(j, "support_3d_mesh_enabled", config.support_3d_mesh_enabled);
        getValueIfExists(j, "support_type", config.support_type);
        getValueIfExists(j, "support_pillar_shape", config.support_pillar_shape);
        getValueIfExists(j, "support_overhang_angle", config.support_overhang_angle);
        getValueIfExists(j, "support_buildplate_only", config.support_buildplate_only);
        getValueIfExists(j, "support_detect_sharp_edges", config.support_detect_sharp_edges);
        getValueIfExists(j, "support_detect_local_minima", config.support_detect_local_minima);
        getValueIfExists(j, "support_min_island_area", config.support_min_island_area);

        getValueIfExists(j, "support_pillar_diameter", config.support_pillar_diameter);
        getValueIfExists(j, "support_min_pillar_diameter", config.support_min_pillar_diameter);
        getValueIfExists(j, "support_pillar_spacing", config.support_pillar_spacing);
        getValueIfExists(j, "support_edge_offset", config.support_edge_offset);
        getValueIfExists(j, "support_xy_clearance", config.support_xy_clearance);
        getValueIfExists(j, "support_circle_facets", config.support_circle_facets);

        getValueIfExists(j, "support_tip_diameter", config.support_tip_diameter);
        getValueIfExists(j, "support_tip_height", config.support_tip_height);
        getValueIfExists(j, "support_tooth_penetration", config.support_tooth_penetration);
        getValueIfExists(j, "support_bottom_teeth_enabled", config.support_bottom_teeth_enabled);
        getValueIfExists(j, "support_base_diameter", config.support_base_diameter);
        getValueIfExists(j, "support_base_height", config.support_base_height);

        getValueIfExists(j, "support_xy_overlap", config.support_xy_overlap);
        getValueIfExists(j, "support_contour_enabled", config.support_contour_enabled);
        getValueIfExists(j, "support_hatch_spacing", config.support_hatch_spacing);
        getValueIfExists(j, "support_hatch_angle", config.support_hatch_angle);
        getValueIfExists(j, "support_hatch_rotation", config.support_hatch_rotation);
        getValueIfExists(j, "support_scan_first", config.support_scan_first);

        getValueIfExists(j, "support_build_style_id", config.support_build_style_id);
        getValueIfExists(j, "support_laser_power", config.support_laser_power);
        getValueIfExists(j, "support_laser_speed", config.support_laser_speed);
        getValueIfExists(j, "support_export_mesh", config.support_export_mesh);
        getValueIfExists(j, "support_export_low_res", config.support_export_low_res);
        getValueIfExists(j, "support_export_circle_facets", config.support_export_circle_facets);
        getValueIfExists(j, "support_export_part_mesh", config.support_export_part_mesh);

        // DMLS SCAN-PATTERN ENGINE SETTINGS
        getValueIfExists(j, "scan_strategy", config.scan_strategy);
        getValueIfExists(j, "scan_upskin_strategy", config.scan_upskin_strategy);
        getValueIfExists(j, "scan_downskin_strategy", config.scan_downskin_strategy);
        getValueIfExists(j, "scan_layer_rotation", config.scan_layer_rotation);
        getValueIfExists(j, "scan_stripe_width", config.scan_stripe_width);
        getValueIfExists(j, "scan_stripe_overlap", config.scan_stripe_overlap);
        getValueIfExists(j, "scan_island_overlap", config.scan_island_overlap);
        getValueIfExists(j, "scan_island_shift_x", config.scan_island_shift_x);
        getValueIfExists(j, "scan_island_shift_y", config.scan_island_shift_y);
        getValueIfExists(j, "scan_island_alternate_90", config.scan_island_alternate_90);
        getValueIfExists(j, "scan_island_order", config.scan_island_order);
        getValueIfExists(j, "scan_gas_flow_angle", config.scan_gas_flow_angle);
        getValueIfExists(j, "scan_bidirectional", config.scan_bidirectional);
        getValueIfExists(j, "scan_min_vector_length", config.scan_min_vector_length);
        getValueIfExists(j, "scan_contour_hatch_overlap", config.scan_contour_hatch_overlap);

        config.validate_and_clamp_support_params();
        config.validate_and_clamp_scan_params();

        // Unified 22-Style Laser Parameter Section (supports both full table and sparse overrides)
        if (j.contains("buildStyles") && !j["buildStyles"].is_null()) {
            if (!parseBuildStylesSection(j["buildStyles"], config, out_error)) {
                return false;
            }
        }

        config.reconcile_styles_and_slicing_params(
            top_hatch_set, top_sup_hatch_set, top_sup_power_set, top_sup_speed_set);

        return true;
    }

    template <typename T>
    static void getValueIfExists(const nlohmann::json& j, const std::string& key, T& value) {
        try {
            if (j.contains(key) && !j[key].is_null()) {
                value = j[key].get<T>();
            }
        } catch (const std::exception& e) {
            std::cerr << "Warning: Error parsing key '" << key << "': " << e.what()
                      << ". Using default value." << std::endl;
        }
    }
};

} // namespace Marc
