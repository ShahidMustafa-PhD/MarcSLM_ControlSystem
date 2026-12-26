#include "MarcAPI.hpp"
#include "ErrorState.hpp"
#include "Logger.hpp"
#include "DllNotifier.hpp"
#include "JsoncStripper.hpp"
#include "ParamTableBuilder.hpp"
#include "../libslic3r/TransformationMatrix.hpp"
#include "../libslic3r/SupportMesh/SupportPreviewEngine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <unordered_set>

using namespace Marc;

Marc::MarcAPI::~MarcAPI() = default;

bool MarcAPI::isExplicitPlacementActive() const noexcept {
    if (this->placement_mode_ == kPlacementGuiExplicitXYZ) {
        return true;
    }
    for (const auto& m : this->m_models) {
        if ((m.flags & kModelFlagExplicitXYZ) != 0u) {
            return true;
        }
    }
    return false;
}

void MarcAPI::emitNonBlockingWarning(const std::string& title, const std::string& msg) noexcept {
    try {
        Logger::instance().log("[WARNING] " + title + " - " + msg);
        AlertCallback cb = DllNotifier::alert_callback();
        if (cb != nullptr) {
            cb(static_cast<int>(AlertSeverity::Warning), title.c_str(), msg.c_str());
        }
    } catch (...) {
    }
}

void MarcAPI::clear_job_accumulators() noexcept {
    try {
        this->last_support_results_.clear();
        this->placed_parts_cache_.clear();
        this->last_outfile.clear();
        this->buildPlate.first.reset();
        this->buildPlate.second.clear();
        if (this->slm_model) {
            this->slm_model->clear_objects();
        }
        if (this->slm_print) {
            this->slm_print->clear_job_state();
        }
        this->resetCancel();
    } catch (...) {
    }
}

Slic3r::SlmConfig MarcAPI::resolveEffectiveConfigForModel(int32_t model_id) const {
    auto it = this->per_part_configs_.find(model_id);
    if (it != this->per_part_configs_.end()) {
        return it->second.effective;
    }
    return this->global_slm_config_;
}

void MarcAPI::relockPerPartConfigsToGlobal(bool emit_warnings) {
    const bool explicit_xyz = isExplicitPlacementActive();
    this->global_slm_config_.explicit_world_z = explicit_xyz;
    this->global_slm_config_.lock_all_styles_layer_thickness(this->global_slm_config_.layer_thickness);

    for (auto& kv : this->per_part_configs_) {
        const int32_t model_id = kv.first;
        PerPartConfigEntry& entry = kv.second;

        // Re-overlay the stored stripped per-part JSON onto the active global baseline so
        // unspecified keys & unspecified buildStyles inherit any updated global config.
        Slic3r::SlmConfig merged = this->global_slm_config_;
        std::string err;
        if (!entry.stripped_json.empty()) {
            Marc::SlmConfigReader::loadFromString(entry.stripped_json, merged, &err);
        } else {
            merged = entry.raw_parsed;
        }

        if (this->has_global_slm_config_) {
            const double requested_lt = merged.layer_thickness;
            const double global_lt    = this->global_slm_config_.layer_thickness;
            if (std::fabs(requested_lt - global_lt) > 1.0e-6) {
                if (emit_warnings) {
                    std::ostringstream oss;
                    oss << "Model ID " << model_id << " ('" << entry.source_path
                        << "') requested layer_thickness=" << requested_lt
                        << " mm, which differs from global build-plate layer_thickness=" << global_lt
                        << " mm. Locking model layer_thickness to global value " << global_lt << " mm.";
                    emitNonBlockingWarning("MARC Slicer - Layer Thickness Locked", oss.str());
                }
            }
            merged.lock_all_styles_layer_thickness(global_lt);
        }

        merged.explicit_world_z = explicit_xyz;
        entry.effective = merged;
    }
}

void MarcAPI::report_progress(const char* message, int percent) noexcept {
    if (!this->progress_callback) {
        return;
    }
    try {
        const int clamped = std::clamp(percent, 0, 100);
        this->progress_callback(message ? message : "", clamped);
    } catch (...) {
        // Never allow host GUI callback exceptions to unwind into DLL internals
    }
}

void Marc::MarcAPI::registerProgressCallback(ProgressCallback cb) {
    this->progress_callback = std::move(cb);
    if (this->slm_print) {
        if (this->progress_callback) {
            this->slm_print->status_cb = [this](int percent, const std::string& msg) {
                this->report_progress(msg.c_str(), percent);
            };
        } else {
            this->slm_print->status_cb = nullptr;
        }
    }
}

MarcErrorCode MarcAPI::setPlacementMode(int mode) {
    if (mode != kPlacementAutoArrange && mode != kPlacementGuiExplicitXYZ) {
        ErrorState::instance().set_error(
            "Invalid MarcPlacementMode value (" + std::to_string(mode) + ").");
        return MARC_E_INVALID;
    }
    this->placement_mode_ = mode;
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::setOutputDirectory(const std::filesystem::path& dir_path) {
    if (dir_path.empty()) {
        ErrorState::instance().set_error("Output directory path is empty.");
        return MARC_E_INVALID;
    }

    std::error_code ec;
    std::filesystem::create_directories(dir_path, ec);
    if (ec) {
        ErrorState::instance().set_error(
            "Failed to create output directory '" + dir_path.string() + "': " + ec.message());
        return MARC_E_FAIL;
    }

    std::filesystem::path canon = std::filesystem::weakly_canonical(dir_path, ec);
    this->custom_output_dir_ = (!ec && !canon.empty()) ? canon : dir_path;
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::loadCachedRawMesh(
    const std::string& path_str,
    std::shared_ptr<const Slic3r::TriangleMesh>& out_mesh,
    std::uintmax_t& out_size,
    std::filesystem::file_time_type& out_mtime) {

    std::error_code ec;
    const std::filesystem::path fs_path(path_str);
    if (!std::filesystem::exists(fs_path, ec) || ec) {
        ErrorState::instance().set_error("STL model file does not exist: " + path_str);
        return MARC_E_FAIL;
    }

    out_size  = std::filesystem::file_size(fs_path, ec);
    if (ec) out_size = 0;
    ec.clear();
    out_mtime = std::filesystem::last_write_time(fs_path, ec);

    std::filesystem::path key_path = std::filesystem::weakly_canonical(fs_path, ec);
    const std::string cache_key = (!ec && !key_path.empty()) ? key_path.string() : path_str;

    auto it = this->raw_mesh_cache_.find(cache_key);
    if (it != this->raw_mesh_cache_.end() &&
        it->second.raw_mesh != nullptr &&
        it->second.file_size == out_size &&
        it->second.mtime == out_mtime) {
        out_mesh = it->second.raw_mesh;
        return MARC_S_OK;
    }

    auto loaded = std::make_shared<Slic3r::TriangleMesh>();
    try {
        loaded->ReadSTLFile(fs_path.string());
    } catch (const std::exception& e) {
        ErrorState::instance().set_error("Error loading STL '" + path_str + "': " + e.what());
        return MARC_E_FAIL;
    } catch (...) {
        ErrorState::instance().set_error("Unknown error loading STL: " + path_str);
        return MARC_E_FAIL;
    }

    if (loaded->facets_count() == 0) {
        ErrorState::instance().set_error("STL mesh has 0 facets (empty or corrupt): " + path_str);
        return MARC_E_FAIL;
    }
    loaded->repair();

    // Bound cache growth to prevent unbounded memory accumulation over long GUI sessions
    if (this->raw_mesh_cache_.size() >= 64u) {
        this->raw_mesh_cache_.clear();
    }

    RawMeshCacheEntry entry;
    entry.file_size = out_size;
    entry.mtime     = out_mtime;
    entry.raw_mesh  = loaded;
    this->raw_mesh_cache_[cache_key] = entry;

    out_mesh = loaded;
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::buildExplicitPlacedPart(
    const InternalModel& model,
    bool build_bvh,
    PlacedPartCacheEntry& out_entry) {

    if (!std::isfinite(model.xpos)  || !std::isfinite(model.ypos)  || !std::isfinite(model.zpos) ||
        !std::isfinite(model.roll)  || !std::isfinite(model.pitch) || !std::isfinite(model.yaw)  ||
        !std::isfinite(model.scale) || model.scale <= 0.0) {
        ErrorState::instance().set_error(
            "Model ID " + std::to_string(model.number) +
            " contains non-finite coordinates/angles or non-positive scale.");
        return MARC_E_INVALID;
    }

    if (model.zpos < -1.0e-6) {
        ErrorState::instance().set_error(
            "Model ID " + std::to_string(model.number) +
            " has negative zpos (" + std::to_string(model.zpos) + " mm < 0.0 mm build plate).");
        return MARC_E_OUT_OF_BOUNDS;
    }
    const double eff_zpos = (model.zpos < 0.0) ? 0.0 : model.zpos;

    std::shared_ptr<const Slic3r::TriangleMesh> raw_mesh;
    std::uintmax_t fsize = 0;
    std::filesystem::file_time_type fmtime{};
    MarcErrorCode load_rc = loadCachedRawMesh(model.path, raw_mesh, fsize, fmtime);
    if (load_rc != MARC_S_OK) {
        return load_rc;
    }

    const double half_w = 0.5 * static_cast<double>(this->bed_width);
    const double half_d = 0.5 * static_cast<double>(this->bed_depth);
    constexpr double kBoundsTol = 1.0e-3;

    auto validate_world_bounds = [&](const Slic3r::BoundingBoxf3& wbb) -> MarcErrorCode {
        if (wbb.min.z < -kBoundsTol ||
            wbb.min.x < -half_w - kBoundsTol || wbb.max.x > half_w + kBoundsTol ||
            wbb.min.y < -half_d - kBoundsTol || wbb.max.y > half_d + kBoundsTol) {
            std::ostringstream oss;
            oss << "Model ID " << model.number << " exceeds build-plate bounds: part world AABB X["
                << wbb.min.x << ", " << wbb.max.x << "] Y["
                << wbb.min.y << ", " << wbb.max.y << "] Z["
                << wbb.min.z << ", " << wbb.max.z << "] vs plate X["
                << -half_w << ", " << half_w << "] Y["
                << -half_d << ", " << half_d << "] Z >= 0.";
            ErrorState::instance().set_error(oss.str());
            return MARC_E_OUT_OF_BOUNDS;
        }
        return MARC_S_OK;
    };

    // Check PlacedPartCache for an identical transform on the same unmodified STL
    constexpr double kParamEps = 1.0e-9;
    for (auto& cached : this->placed_parts_cache_) {
        if (cached.path == model.path &&
            cached.file_size == fsize &&
            cached.mtime == fmtime &&
            std::fabs(cached.xpos  - model.xpos)  <= kParamEps &&
            std::fabs(cached.ypos  - model.ypos)  <= kParamEps &&
            std::fabs(cached.zpos  - eff_zpos)    <= kParamEps &&
            std::fabs(cached.roll  - model.roll)  <= kParamEps &&
            std::fabs(cached.pitch - model.pitch) <= kParamEps &&
            std::fabs(cached.yaw   - model.yaw)   <= kParamEps &&
            std::fabs(cached.scale - model.scale) <= kParamEps &&
            cached.world_mesh != nullptr) {

            MarcErrorCode bounds_rc = validate_world_bounds(cached.world_bbox);
            if (bounds_rc != MARC_S_OK) {
                return bounds_rc;
            }
            if (build_bvh && cached.world_bvh == nullptr) {
                cached.world_bvh = std::make_shared<Slic3r::SupportMesh::MeshBVH>(*cached.world_mesh);
            }
            out_entry = cached;
            out_entry.model_id = model.number;
            return MARC_S_OK;
        }
    }

    // 1. Scale + Extrinsic XYZ rotation: R = Rz(yaw) * Ry(pitch) * Rx(roll) * S(scale)
    Slic3r::TransformationMatrix rot_scale = Slic3r::TransformationMatrix::mat_scale(model.scale);
    if (model.roll != 0.0) {
        rot_scale.applyLeft(Slic3r::TransformationMatrix::mat_rotation(model.roll, Slic3r::Axis::X));
    }
    if (model.pitch != 0.0) {
        rot_scale.applyLeft(Slic3r::TransformationMatrix::mat_rotation(model.pitch, Slic3r::Axis::Y));
    }
    if (model.yaw != 0.0) {
        rot_scale.applyLeft(Slic3r::TransformationMatrix::mat_rotation(model.yaw, Slic3r::Axis::Z));
    }

    // 2. Compute exact double-precision post-rotation AABB without allocating intermediate mesh
    const stl_file& raw_stl = raw_mesh->stl;
    const int n_facets = raw_stl.stats.number_of_facets;
    if (n_facets <= 0 || raw_stl.facet_start == nullptr) {
        ErrorState::instance().set_error("Cached STL mesh has no facets: " + model.path);
        return MARC_E_FAIL;
    }

    double rmin_x =  1.0e30, rmax_x = -1.0e30;
    double rmin_y =  1.0e30, rmax_y = -1.0e30;
    double rmin_z =  1.0e30, rmax_z = -1.0e30;

    for (int f = 0; f < n_facets; ++f) {
        const stl_facet& fac = raw_stl.facet_start[f];
        for (int v = 0; v < 3; ++v) {
            const Slic3r::Pointf3 p = rot_scale.transform(
                Slic3r::Pointf3(fac.vertex[v].x, fac.vertex[v].y, fac.vertex[v].z));
            if (p.x < rmin_x) rmin_x = p.x;
            if (p.x > rmax_x) rmax_x = p.x;
            if (p.y < rmin_y) rmin_y = p.y;
            if (p.y > rmax_y) rmax_y = p.y;
            if (p.z < rmin_z) rmin_z = p.z;
            if (p.z > rmax_z) rmax_z = p.z;
        }
    }

    // 3. Pivot-invariant world translation: rotated AABB XY center -> (xpos, ypos), min_z -> eff_zpos
    const double cx = 0.5 * (rmin_x + rmax_x);
    const double cy = 0.5 * (rmin_y + rmax_y);
    const double tx = model.xpos - cx;
    const double ty = model.ypos - cy;
    const double tz = eff_zpos - rmin_z;

    Slic3r::BoundingBoxf3 world_bb;
    world_bb.min = Slic3r::Pointf3(rmin_x + tx, rmin_y + ty, rmin_z + tz);
    world_bb.max = Slic3r::Pointf3(rmax_x + tx, rmax_y + ty, rmax_z + tz);
    world_bb.defined = true;

    MarcErrorCode bounds_rc = validate_world_bounds(world_bb);
    if (bounds_rc != MARC_S_OK) {
        return bounds_rc;
    }

    // 4. Single combined transform pass to minimize floating-point rounding
    Slic3r::TransformationMatrix full_trafo = rot_scale;
    full_trafo.applyLeft(Slic3r::TransformationMatrix::mat_translation(tx, ty, tz));

    auto world_mesh = std::make_shared<Slic3r::TriangleMesh>(raw_mesh->get_transformed_mesh(full_trafo));
    world_mesh->require_shared_vertices();

    out_entry.path       = model.path;
    out_entry.file_size  = fsize;
    out_entry.mtime      = fmtime;
    out_entry.model_id   = model.number;
    out_entry.xpos       = model.xpos;
    out_entry.ypos       = model.ypos;
    out_entry.zpos       = eff_zpos;
    out_entry.roll       = model.roll;
    out_entry.pitch      = model.pitch;
    out_entry.yaw        = model.yaw;
    out_entry.scale      = model.scale;
    out_entry.world_bbox = world_bb;
    out_entry.world_mesh = std::move(world_mesh);
    out_entry.world_bvh  = build_bvh
        ? std::make_shared<Slic3r::SupportMesh::MeshBVH>(*out_entry.world_mesh)
        : nullptr;

    return MARC_S_OK;
}

MarcErrorCode MarcAPI::validateAndStoreModels(const std::vector<InternalModel>& models, bool is_v2) {
    if (models.empty()) {
        ErrorState::instance().set_error("No models provided.");
        return is_v2 ? MARC_E_INVALID : MARC_E_FAIL;
    }

    std::unordered_set<int> seen_ids;
    PathList validated_paths;
    validated_paths.reserve(models.size());

    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto& model = models[i];

        if (!std::isfinite(model.xpos)  || !std::isfinite(model.ypos)  || !std::isfinite(model.zpos) ||
            !std::isfinite(model.roll)  || !std::isfinite(model.pitch) || !std::isfinite(model.yaw)  ||
            !std::isfinite(model.scale) || model.scale <= 0.0) {
            ErrorState::instance().set_error(
                "Model at index " + std::to_string(i) + " contains non-finite coordinates/angles or invalid scale.");
            return MARC_E_INVALID;
        }

        if (is_v2) {
            if (!seen_ids.insert(model.number).second) {
                ErrorState::instance().set_error(
                    "Duplicate model_id (" + std::to_string(model.number) + ") in MarcModelSpecArrayV2.");
                return MARC_E_INVALID;
            }
        }

        if (model.path.empty()) {
            ErrorState::instance().set_error("An empty STL model file path was provided.");
            return is_v2 ? MARC_E_INVALID : MARC_E_FAIL;
        }

        try {
            if (!std::filesystem::exists(model.path)) {
                ErrorState::instance().set_error("STL model file does not exist: " + model.path);
                return MARC_E_FAIL;
            }
        } catch (const std::filesystem::filesystem_error& e) {
            ErrorState::instance().set_error("Filesystem error checking model path '" + model.path + "': " + e.what());
            return MARC_E_FAIL;
        }

        validated_paths.emplace_back(model.path);
    }

    // Resolve global config baseline if not yet loaded via set_config_json()
    Slic3r::SlmConfig staged_global_cfg = this->global_slm_config_;
    bool staged_has_global_cfg          = this->has_global_slm_config_;
    std::filesystem::path staged_global_path = this->configfile_json;

    if (!is_v2) {
        // Legacy V1 behavior: models[0].buildconfig provides the global config when set
        if (!models[0].buildconfig.empty()) {
            std::string parse_err;
            Slic3r::SlmConfig parsed_global;
            if (!Marc::SlmConfigReader::loadFromFile(models[0].buildconfig, parsed_global, &parse_err)) {
                ErrorState::instance().set_error(
                    parse_err.empty()
                        ? ("Failed to load build configuration JSON: " + models[0].buildconfig)
                        : parse_err);
                return MARC_E_FAIL;
            }
            staged_global_cfg  = parsed_global;
            staged_has_global_cfg = true;
            staged_global_path = models[0].buildconfig;
        } else if (!staged_has_global_cfg) {
            ErrorState::instance().set_error(
                "Build configuration JSON file path is empty (neither model[0].buildconfig nor set_config_json was set).");
            return MARC_E_FAIL;
        }
    } else if (!staged_has_global_cfg) {
        // V2 backward compatibility: if set_config_json() has not yet been called, accept
        // models[0].buildconfig as the global baseline ONLY when the per-part flag is unset.
        if (!models[0].buildconfig.empty() && (models[0].flags & kModelFlagHasPerPartConfig) == 0u) {
            std::string parse_err;
            Slic3r::SlmConfig parsed_global;
            if (!Marc::SlmConfigReader::loadFromFile(models[0].buildconfig, parsed_global, &parse_err)) {
                ErrorState::instance().set_error(
                    parse_err.empty()
                        ? ("Failed to load build configuration JSON: " + models[0].buildconfig)
                        : parse_err);
                return MARC_E_FAIL;
            }
            staged_global_cfg     = parsed_global;
            staged_has_global_cfg = true;
            staged_global_path    = models[0].buildconfig;
        }
    }

    // Parse per-part configs strictly fresh from disk for models with MARC_MODEL_FLAG_HAS_PER_PART_CONFIG
    std::unordered_map<int32_t, PerPartConfigEntry> staged_per_part;
    if (is_v2) {
        for (const auto& model : models) {
            const bool has_per_part_flag = (model.flags & kModelFlagHasPerPartConfig) != 0u;
            if (!has_per_part_flag) {
                // Flag unset: ignore model.buildconfig and bind model to global config
                continue;
            }

            if (model.buildconfig.empty()) {
                std::ostringstream warn;
                warn << "Model ID " << model.number
                     << " has MARC_MODEL_FLAG_HAS_PER_PART_CONFIG set, but buildconfig path is empty. "
                     << "Falling back to global configuration.";
                emitNonBlockingWarning("MARC Slicer - Per-Part Config Fallback", warn.str());
                continue;
            }

            // Read & strip JSONC fresh from disk (never serve a stale cached parse)
            JsoncStripResult stripped = load_and_strip_jsonc_file(std::filesystem::path(model.buildconfig));
            if (!stripped.ok) {
                std::ostringstream err;
                err << "Per-part config failed for model_id=" << model.number
                    << " ('" << model.buildconfig << "'): " << stripped.error_message;
                ErrorState::instance().set_error(err.str());
                return MARC_E_FAIL;
            }

            Slic3r::SlmConfig part_cfg = staged_global_cfg;
            std::string parse_err;
            if (!Marc::SlmConfigReader::loadFromString(stripped.stripped, part_cfg, &parse_err)) {
                std::ostringstream err;
                err << "Per-part config parse failed for model_id=" << model.number
                    << " ('" << model.buildconfig << "'): " << parse_err;
                ErrorState::instance().set_error(err.str());
                return MARC_E_FAIL;
            }

            PerPartConfigEntry entry;
            entry.source_path   = model.buildconfig;
            entry.stripped_json = std::move(stripped.stripped);
            entry.raw_parsed    = part_cfg;
            entry.effective     = part_cfg;

            if (staged_has_global_cfg) {
                const double requested_lt = entry.raw_parsed.layer_thickness;
                const double global_lt    = staged_global_cfg.layer_thickness;
                if (std::fabs(requested_lt - global_lt) > 1.0e-6) {
                    std::ostringstream warn;
                    warn << "Model ID " << model.number << " ('" << model.buildconfig
                         << "') requested layer_thickness=" << requested_lt
                         << " mm, which differs from global build-plate layer_thickness=" << global_lt
                         << " mm. Locking model layer_thickness to global value " << global_lt << " mm.";
                    emitNonBlockingWarning("MARC Slicer - Layer Thickness Locked", warn.str());
                }
                entry.effective.lock_all_styles_layer_thickness(global_lt);
            }

            // Fail-fast validate per-part embedded laser styles against machine safety envelope
            const Slic3r::MachineLimitsConfig& lim = staged_has_global_cfg
                ? staged_global_cfg.machine_limits
                : entry.effective.machine_limits;
            std::string style_err;
            std::vector<std::string> style_warns;
            for (const auto& s : entry.effective.build_styles) {
                if (!Marc::ParamTableBuilder::validateStyle(
                        s, lim, static_cast<uint32_t>(model.number), style_err, style_warns)) {
                    ErrorState::instance().set_error(
                        "Per-part laser style safety violation for model_id=" +
                        std::to_string(model.number) + " ('" + model.buildconfig + "'): " + style_err);
                    return MARC_E_FAIL;
                }
            }
            for (const auto& w : style_warns) {
                emitNonBlockingWarning("MARC Slicer - Laser Parameter Warning", w);
            }

            staged_per_part.emplace(static_cast<int32_t>(model.number), std::move(entry));
        }
    }

    // In Explicit GUI XYZ mode, fail-fast validate world AABB against build plate bounds immediately
    const bool explicit_mode = (this->placement_mode_ == kPlacementGuiExplicitXYZ) ||
        std::any_of(models.begin(), models.end(),
                    [](const InternalModel& m) { return (m.flags & kModelFlagExplicitXYZ) != 0u; });

    std::vector<PlacedPartCacheEntry> refreshed_cache;
    if (explicit_mode) {
        refreshed_cache.reserve(models.size());
        for (const auto& model : models) {
            PlacedPartCacheEntry entry;
            MarcErrorCode rc = buildExplicitPlacedPart(model, /*build_bvh=*/false, entry);
            if (rc != MARC_S_OK) {
                return rc;
            }
            refreshed_cache.push_back(std::move(entry));
        }
    }

    // Commit all validated state atomically
    this->global_slm_config_     = staged_global_cfg;
    this->has_global_slm_config_ = staged_has_global_cfg;
    this->configfile_json        = staged_global_path;
    this->per_part_configs_      = std::move(staged_per_part);
    this->m_models               = models;
    this->model_paths            = std::move(validated_paths);
    this->v2_models_active_      = is_v2;
    if (explicit_mode) {
        this->placed_parts_cache_ = std::move(refreshed_cache);
    } else {
        this->placed_parts_cache_.clear();
    }
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::setModels(const std::vector<InternalModel>& models) {
    return validateAndStoreModels(models, /*is_v2=*/false);
}

MarcErrorCode MarcAPI::setModelsV2(const std::vector<InternalModel>& models) {
    return validateAndStoreModels(models, /*is_v2=*/true);
}

MarcErrorCode MarcAPI::updateModel() {
    this->resetCancel();

    if (!slm_model) {
        slm_model = std::make_unique<Slic3r::Model>();
    }
    if (this->m_models.empty()) {
        ErrorState::instance().set_error("Cannot update model: no input STL models have been configured.");
        return MARC_E_FAIL;
    }

    slm_model->clear_objects();
    Slic3r::ModelObject* modobj = slm_model->add_object();
    if (!modobj) {
        ErrorState::instance().set_error("Failed to allocate Slic3r::ModelObject.");
        return MARC_E_FAIL;
    }

    const bool explicit_xyz = isExplicitPlacementActive();

    if (explicit_xyz) {
        std::vector<PlacedPartCacheEntry> updated_cache;
        updated_cache.reserve(this->m_models.size());

        for (auto& model : this->m_models) {
            if (this->isCancelled()) {
                ErrorState::instance().set_error("Operation cancelled during updateModel.");
                return MARC_E_CANCELLED;
            }

            PlacedPartCacheEntry placed;
            MarcErrorCode rc = buildExplicitPlacedPart(model, /*build_bvh=*/false, placed);
            if (rc != MARC_S_OK) {
                return rc;
            }

            const std::filesystem::path file_path(model.path);
            Slic3r::ModelVolume* stlvolumeptr = modobj->add_volume(*placed.world_mesh);
            if (!stlvolumeptr) {
                ErrorState::instance().set_error("Failed to add mesh volume for file: " + model.path);
                return MARC_E_FAIL;
            }

            stlvolumeptr->name               = file_path.filename().string();
            stlvolumeptr->modifier           = false;
            stlvolumeptr->input_file         = file_path.string();
            stlvolumeptr->input_file_obj_idx = 0;
            stlvolumeptr->input_file_vol_idx = model.number;

            // Synchronize effective world placement back to m_models for get_models() parity
            model.xpos = 0.5 * (placed.world_bbox.min.x + placed.world_bbox.max.x);
            model.ypos = 0.5 * (placed.world_bbox.min.y + placed.world_bbox.max.y);
            model.zpos = placed.world_bbox.min.z;

            updated_cache.push_back(std::move(placed));
        }

        this->placed_parts_cache_ = std::move(updated_cache);

        // Add identity ModelInstance (offset = (0, 0), rotation = 0, scale = 1) without auto-arranging!
        slm_model->add_default_instances();
        modobj->update_bounding_box();
    } else {
        // Legacy Auto-Arrange Mode (100% non-regression)
        for (const auto& model : this->m_models) {
            std::shared_ptr<const Slic3r::TriangleMesh> raw_mesh;
            std::uintmax_t fsize = 0;
            std::filesystem::file_time_type fmtime{};
            MarcErrorCode rc = loadCachedRawMesh(model.path, raw_mesh, fsize, fmtime);
            if (rc != MARC_S_OK) {
                return rc;
            }

            const std::filesystem::path file_path(model.path);
            Slic3r::ModelVolume* stlvolumeptr = modobj->add_volume(*raw_mesh);
            if (!stlvolumeptr) {
                ErrorState::instance().set_error("Failed to add mesh volume for file: " + file_path.string());
                return MARC_E_FAIL;
            }

            stlvolumeptr->name               = file_path.filename().string();
            stlvolumeptr->modifier           = false;
            if (model.scale != 1.0 && model.scale > 0.0) {
                stlvolumeptr->scale(model.scale, model.scale, model.scale);
            }
            stlvolumeptr->rotate(model.roll,  Slic3r::Axis::X);
            stlvolumeptr->rotate(model.pitch, Slic3r::Axis::Y);
            stlvolumeptr->rotate(model.yaw,   Slic3r::Axis::Z);
            stlvolumeptr->input_file         = file_path.string();
            stlvolumeptr->input_file_obj_idx = 0;
            stlvolumeptr->input_file_vol_idx = model.number;
        }

        slm_model->add_default_instances();

        BoundingBoxf bb(Pointf(0, 0), Pointf(100, 100));
        modobj->arrange_volumes(this->spacing, &bb);

        modobj->update_bounding_box();
        modobj->center_around_origin();

        slm_model->arrange_objects(this->spacing);
        slm_model->repair();

        // Record effective arranged world coordinates back to m_models for get_models()
        if (!modobj->instances.empty()) {
            const Slic3r::TransformationMatrix inst_trafo = modobj->instances.front()->get_trafo_matrix(false);
            for (std::size_t i = 0; i < this->m_models.size() && i < modobj->volumes.size(); ++i) {
                const Slic3r::ModelVolume* vol = modobj->volumes[i];
                if (!vol || vol->is_support_mesh()) continue;
                const Slic3r::BoundingBoxf3 wbb = vol->get_transformed_bounding_box(inst_trafo);
                this->m_models[i].xpos = 0.5 * (wbb.min.x + wbb.max.x);
                this->m_models[i].ypos = 0.5 * (wbb.min.y + wbb.max.y);
                this->m_models[i].zpos = std::max(0.0, static_cast<double>(wbb.min.z));
            }
        }
    }

    if (this->slm_print) {
        this->slm_print->explicit_placement = explicit_xyz;
        try {
            // Re-lock per-part configs to the active global layer_thickness before slicing
            this->relockPerPartConfigsToGlobal(/*emit_warnings=*/false);

            std::vector<Slic3r::SlmConfig> per_region_configs;
            per_region_configs.reserve(this->m_models.size());

            std::vector<Marc::PartEntry> part_entries;
            part_entries.reserve(this->m_models.size());

            const Slic3r::TransformationMatrix inst_trafo = modobj->instances.empty()
                ? Slic3r::TransformationMatrix::mat_eye()
                : modobj->instances.front()->get_trafo_matrix(false);

            for (std::size_t i = 0; i < this->m_models.size(); ++i) {
                const auto& model = this->m_models[i];
                per_region_configs.push_back(resolveEffectiveConfigForModel(static_cast<int32_t>(model.number)));

                Marc::PartEntry pe{};
                pe.partId = (model.number > 0) ? static_cast<uint32_t>(model.number) : static_cast<uint32_t>(i + 1);
                if (this->per_part_configs_.find(static_cast<int32_t>(model.number)) != this->per_part_configs_.end()) {
                    pe.flags |= Marc::MARC_PART_FLAG_HAS_CUSTOM_CONFIG;
                }
                if (explicit_xyz) {
                    pe.flags |= Marc::MARC_PART_FLAG_EXPLICIT_PLACEMENT;
                }

                const std::filesystem::path fp(model.path);
                const std::string stem = fp.stem().string().empty()
                    ? ("Part_" + std::to_string(pe.partId))
                    : fp.stem().string();
                const std::string base = fp.filename().string();
                std::strncpy(pe.partName, stem.c_str(), sizeof(pe.partName) - 1);
                std::strncpy(pe.sourceFile, base.c_str(), sizeof(pe.sourceFile) - 1);

                pe.xpos  = model.xpos;
                pe.ypos  = model.ypos;
                pe.zpos  = model.zpos;
                pe.roll  = model.roll;
                pe.pitch = model.pitch;
                pe.yaw   = model.yaw;
                pe.scale = model.scale;

                if (i < modobj->volumes.size() && modobj->volumes[i] != nullptr &&
                    !modobj->volumes[i]->is_support_mesh()) {
                    const Slic3r::BoundingBoxf3 wbb = modobj->volumes[i]->get_transformed_bounding_box(inst_trafo);
                    pe.worldBboxMin[0] = static_cast<float>(wbb.min.x);
                    pe.worldBboxMin[1] = static_cast<float>(wbb.min.y);
                    pe.worldBboxMin[2] = static_cast<float>(wbb.min.z);
                    pe.worldBboxMax[0] = static_cast<float>(wbb.max.x);
                    pe.worldBboxMax[1] = static_cast<float>(wbb.max.y);
                    pe.worldBboxMax[2] = static_cast<float>(wbb.max.z);
                }
                part_entries.push_back(pe);
            }

            this->slm_print->set_export_context(this->bed_width, this->bed_depth, part_entries);
            this->slm_print->set_slm_config(this->global_slm_config_);
            this->slm_print->set_model(*slm_model);
            this->slm_print->apply_all_configs(per_region_configs);
        } catch (const std::exception& e) {
            ErrorState::instance().set_error("Failed to apply SLM configuration: " + std::string(e.what()));
            return MARC_E_FAIL;
        } catch (...) {
            ErrorState::instance().set_error("Unknown error applying SLM configuration.");
            return MARC_E_FAIL;
        }
    }

    return MARC_S_OK;
}

MarcErrorCode MarcAPI::runSupportPreviewInternal(std::optional<int32_t> single_model_id) {
    // Deterministic reset of all per-job accumulators before starting a new preview run
    this->clear_job_accumulators();

    if (this->m_models.empty()) {
        ErrorState::instance().set_error("Cannot generate 3D support preview: no models configured.");
        return MARC_E_INVALID;
    }

    int single_idx = -1;
    if (single_model_id.has_value()) {
        for (std::size_t i = 0; i < this->m_models.size(); ++i) {
            if (this->m_models[i].number == *single_model_id) {
                single_idx = static_cast<int>(i);
                break;
            }
        }
        if (single_idx < 0) {
            ErrorState::instance().set_error(
                "Requested model_id " + std::to_string(*single_model_id) + " was not found on the build plate.");
            return MARC_E_INVALID;
        }
    }

    this->report_progress("Resolving build & per-part configurations...", 5);
    this->relockPerPartConfigsToGlobal(/*emit_warnings=*/false);

    Slic3r::SlmConfig global_preview_cfg = this->global_slm_config_;
    global_preview_cfg.support_material        = true;
    global_preview_cfg.support_3d_mesh_enabled = true;

    const bool explicit_xyz = isExplicitPlacementActive();
    if (explicit_xyz) {
        global_preview_cfg.explicit_world_z = true;
    }

    this->report_progress("Transforming models & building spatial BVH...", 15);

    std::vector<PlacedPartCacheEntry> placed_parts;
    placed_parts.reserve(this->m_models.size());

    if (explicit_xyz) {
        for (auto& model : this->m_models) {
            if (this->isCancelled()) {
                this->last_support_results_.clear();
                ErrorState::instance().set_error("Support preview cancelled.");
                return MARC_E_CANCELLED;
            }
            PlacedPartCacheEntry entry;
            MarcErrorCode rc = buildExplicitPlacedPart(model, /*build_bvh=*/true, entry);
            if (rc != MARC_S_OK) {
                return rc;
            }
            model.xpos = 0.5 * (entry.world_bbox.min.x + entry.world_bbox.max.x);
            model.ypos = 0.5 * (entry.world_bbox.min.y + entry.world_bbox.max.y);
            model.zpos = entry.world_bbox.min.z;
            placed_parts.push_back(std::move(entry));
        }
        this->placed_parts_cache_ = placed_parts;
    } else {
        // Legacy Auto-Arrange placement: run updateModel() to arrange volumes on plate
        MarcErrorCode upd_rc = this->updateModel();
        if (upd_rc != MARC_S_OK) {
            return upd_rc;
        }
        if (!this->slm_model || this->slm_model->objects.empty() || !this->slm_model->objects[0]) {
            ErrorState::instance().set_error("Internal error: arranged ModelObject is empty.");
            return MARC_E_FAIL;
        }

        Slic3r::ModelObject* modobj = this->slm_model->objects[0];
        Slic3r::TransformationMatrix inst_trafo = modobj->instances.empty()
            ? Slic3r::TransformationMatrix::mat_eye()
            : modobj->instances.front()->get_trafo_matrix(false);
        const double legacy_z_elev = std::max(0.0, global_preview_cfg.anchors);
        inst_trafo.applyLeft(Slic3r::TransformationMatrix::mat_translation(
            0.0, 0.0, -modobj->bounding_box().min.z + legacy_z_elev));

        for (std::size_t i = 0; i < this->m_models.size() && i < modobj->volumes.size(); ++i) {
            if (this->isCancelled()) {
                this->last_support_results_.clear();
                ErrorState::instance().set_error("Support preview cancelled.");
                return MARC_E_CANCELLED;
            }
            const Slic3r::ModelVolume* vol = modobj->volumes[i];
            if (!vol || vol->is_support_mesh()) continue;

            PlacedPartCacheEntry entry;
            entry.model_id   = this->m_models[i].number;
            entry.world_mesh = std::make_shared<Slic3r::TriangleMesh>(vol->get_transformed_mesh(inst_trafo));
            entry.world_mesh->require_shared_vertices();
            entry.world_bbox = entry.world_mesh->bounding_box();
            entry.world_bvh  = std::make_shared<Slic3r::SupportMesh::MeshBVH>(*entry.world_mesh);
            placed_parts.push_back(std::move(entry));
        }
    }

    // Select which models to generate supports for
    std::vector<std::size_t> target_indices;
    if (single_idx >= 0) {
        target_indices.push_back(static_cast<std::size_t>(single_idx));
    } else if (!this->v2_models_active_) {
        for (std::size_t i = 0; i < placed_parts.size(); ++i) {
            target_indices.push_back(i);
        }
    } else {
        const bool any_flags_set = std::any_of(
            this->m_models.begin(), this->m_models.end(),
            [](const InternalModel& m) { return m.flags != 0u; });
        for (std::size_t i = 0; i < placed_parts.size() && i < this->m_models.size(); ++i) {
            if (!any_flags_set || (this->m_models[i].flags & kModelFlagGenerateSupport) != 0u) {
                target_indices.push_back(i);
            }
        }
    }

    std::vector<SupportPreviewRecord> results;
    results.reserve(target_indices.size());

    for (std::size_t k = 0; k < target_indices.size(); ++k) {
        if (this->isCancelled()) {
            this->last_support_results_.clear();
            ErrorState::instance().set_error("Support preview cancelled.");
            return MARC_E_CANCELLED;
        }

        const std::size_t idx = target_indices[k];
        const PlacedPartCacheEntry& target = placed_parts[idx];

        std::vector<const Slic3r::SupportMesh::MeshBVH*> neighbor_bvhs;
        neighbor_bvhs.reserve(placed_parts.size() > 1 ? placed_parts.size() - 1 : 0);
        for (std::size_t j = 0; j < placed_parts.size(); ++j) {
            if (j != idx && placed_parts[j].world_bvh != nullptr) {
                neighbor_bvhs.push_back(placed_parts[j].world_bvh.get());
            }
        }

        Slic3r::SupportMesh::SupportPreviewOptions opts;
        opts.use_low_res_facets      = true;
        opts.pack_flat_mesh_buffers  = true;
        opts.build_triangle_mesh     = false; // Skip expensive admesh repair during real-time preview
        opts.export_stl_to_disk      = false; // Skip disk STL writes until finalized export_slm_file()
        opts.export_part_stl_to_disk = false; // Skip elevated part STL write during preview
        opts.world_xy_shift          = Slic3r::Pointf(0.0, 0.0); // Mesh is already in build-plate world space

        const int pct_base = 20 + static_cast<int>((75 * k) / std::max<std::size_t>(1, target_indices.size()));
        const int pct_span = static_cast<int>(75 / std::max<std::size_t>(1, target_indices.size()));
        auto sub_progress = [this, pct_base, pct_span](const char* msg, int sub_pct) {
            this->report_progress(msg, pct_base + (pct_span * std::clamp(sub_pct, 0, 100)) / 100);
        };

        // Resolve strictly isolated per-part config for this model_id
        Slic3r::SlmConfig part_preview_cfg = resolveEffectiveConfigForModel(target.model_id);
        part_preview_cfg.support_material        = true;
        part_preview_cfg.support_3d_mesh_enabled = true;
        if (explicit_xyz) {
            part_preview_cfg.explicit_world_z = true;
        }

        const double z_elev = std::max(0.0, static_cast<double>(target.world_bbox.min.z));
        Slic3r::SupportMesh::SupportPreviewOutput out =
            Slic3r::SupportMesh::SupportPreviewEngine::generate(
                *target.world_mesh,
                *target.world_bvh,
                neighbor_bvhs,
                part_preview_cfg,
                z_elev,
                opts,
                &this->cancel_requested_,
                sub_progress);

        if (out.cancelled || this->isCancelled()) {
            this->last_support_results_.clear();
            ErrorState::instance().set_error("Support preview cancelled.");
            return MARC_E_CANCELLED;
        }

        SupportPreviewRecord rec;
        rec.model_id           = target.model_id;
        rec.status             = MARC_S_OK;
        rec.coordinate_frame   = kCoordBuildPlateWorld;
        rec.vertices           = std::move(out.vertices);
        rec.vertex_count       = out.vertex_count;
        rec.indices            = std::move(out.indices);
        rec.triangle_count     = out.triangle_count;
        rec.overhang_area_mm2  = out.overhang_area_mm2;
        rec.support_volume_mm3 = out.support_volume_mm3;
        rec.bounds_min_z_mm    = out.bounds_min_z_mm;
        rec.bounds_max_z_mm    = out.bounds_max_z_mm;
        results.push_back(std::move(rec));
    }

    this->last_support_results_ = std::move(results);
    this->report_progress("3D support preview ready.", 100);
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::generateSupportsPreview() {
    return runSupportPreviewInternal(std::nullopt);
}

MarcErrorCode MarcAPI::generateSupportsForModel(int32_t target_model_id) {
    return runSupportPreviewInternal(target_model_id);
}

MarcErrorCode MarcAPI::exportSlmFile() {
    // Deterministic reset of all per-job accumulators before starting a new slice/export run
    this->clear_job_accumulators();

    // Step 1: Update the model (applies either Auto-Arrange or Explicit GUI XYZ placement)
    MarcErrorCode upd_rc = this->updateModel();
    if (upd_rc != MARC_S_OK) {
        return upd_rc;
    }

    if (!this->slm_print) {
        ErrorState::instance().set_error("Internal error: SlmPrint instance is null.");
        return MARC_E_FAIL;
    }

    // Use the name of the FIRST model on the build plate for [model name]_Slice.marc
    std::string modelName = "Model";
    if (!this->m_models.empty() && !this->m_models.front().path.empty()) {
        const std::string firstStem = std::filesystem::path(this->m_models.front().path).stem().string();
        if (!firstStem.empty()) {
            modelName = firstStem;
        }
    }
    this->slm_print->set_model_name(modelName);

    // Resolve output directory: honor set_output_directory() if configured, else <exeDir>/OutPut
    std::error_code ec;
    std::filesystem::path outDirPath;
    if (!this->custom_output_dir_.empty()) {
        outDirPath = this->custom_output_dir_;
    } else {
        std::filesystem::path exeDir = getExecutableDir();
        if (exeDir.empty()) {
            exeDir = std::filesystem::current_path(ec);
            ec.clear();
        }
        outDirPath = exeDir / "OutPut";
    }

    std::filesystem::create_directories(outDirPath, ec);
    if (ec) {
        ErrorState::instance().set_error("Failed to create OutPut directory '" + outDirPath.string() + "': " + ec.message());
        return MARC_E_FAIL;
    }

    std::filesystem::path absOutDir = std::filesystem::weakly_canonical(outDirPath, ec);
    if (ec || absOutDir.empty()) {
        absOutDir = outDirPath;
    }
    const std::string outputDir = absOutDir.string();

    // Ensure progress callback is wired before full slicing begins
    if (this->progress_callback) {
        this->slm_print->status_cb = [this](int percent, const std::string& msg) {
            this->report_progress(msg.c_str(), percent);
        };
    }

    // Produce [model name]_Slice.marc in OutPut, export finalized support STLs, and generate SVGs
    try {
        this->slm_print->write_svg_layers(outputDir);
    } catch (const std::exception& e) {
        ErrorState::instance().set_error("Failed to slice or export SLM/SVG files: " + std::string(e.what()));
        return MARC_E_FAIL;
    } catch (...) {
        ErrorState::instance().set_error("Unknown error occurred while slicing or exporting SLM/SVG files.");
        return MARC_E_FAIL;
    }

    std::string savedMarcFile = this->slm_print->last_marc_file_path();
    if (savedMarcFile.empty()) {
        savedMarcFile = (absOutDir / (modelName + "_Slice.marc")).string();
    }
    std::string savedSvgFolder = this->slm_print->last_svg_dir_path();
    if (savedSvgFolder.empty()) {
        savedSvgFolder = (absOutDir / (modelName + "_SvgLayers_Slm")).string();
    }
    const std::string savedSupportStl = this->slm_print->last_support_stl_path();
    const std::string savedPartStl    = this->slm_print->last_part_stl_path();
    const SlmConfig& activeCfg        = this->slm_print->slm_config();

    std::ostringstream summary;
    summary << "DMLS slicing and .marc-based SVG export completed successfully.\n\n"
            << "Output Directory:\n   " << absOutDir.string() << "\n\n"
            << "1. MARC Binary Slice File:\n   " << savedMarcFile << "\n\n"
            << "2. Layer Scan Vector SVGs (generated from .marc):\n   " << savedSvgFolder;

    if (!savedSupportStl.empty()) {
        summary << "\n\n3. 3D Support Structure Mesh (" << activeCfg.support_type
                << (activeCfg.support_export_low_res ? ", low-res STL" : ", full-res STL")
                << "):\n   " << savedSupportStl;
        if (!savedPartStl.empty()) {
            summary << "\n\n4. Elevated Part Visualization Mesh (.stl):\n   " << savedPartStl;
        }
    } else if (activeCfg.support_export_mesh) {
        if (!activeCfg.support_material || !activeCfg.support_3d_mesh_enabled) {
            summary << "\n\n3. 3D Support Structure Mesh (.stl):\n   Not exported (set both "
                       "\"support_material\": true and \"support_3d_mesh_enabled\": true in configuration JSON).";
        } else {
            summary << "\n\n3. 3D Support Structure Mesh (.stl):\n   No overhanging support geometry was needed.";
        }
    }

    DllNotifier::show_info("MARC Slicer - Export Complete", summary.str());

    return MARC_S_OK;
}

std::optional<std::pair<std::unique_ptr<Model>, std::map<int, ModelVolume*>>>
MarcAPI::create_build_plate() {
    slm_model = std::make_unique<Model>();
    std::map<int, ModelVolume*> id_to_volume_map;

    ModelObject* obj = slm_model->add_object();
    if (!obj) {
        return std::nullopt;
    }
    obj->name = "BuildPlate";

    for (auto& m : this->m_models) {
        TriangleMesh main_mesh;
        try {
            main_mesh.ReadSTLFile(m.path);
            if (main_mesh.facets_count() == 0) {
                return std::nullopt;
            }
        } catch (const std::exception&) {
            return std::nullopt;
        }

        ModelVolume* vol = obj->add_volume(main_mesh);
        if (!vol) {
            return std::nullopt;
        }
        vol->modifier           = false;
        vol->name               = m.path;
        vol->input_file         = m.path;
        vol->input_file_obj_idx = 1;
        vol->input_file_vol_idx = m.number;
        vol->rotate(m.roll, Axis::X);
        vol->rotate(m.pitch, Axis::Y);
        id_to_volume_map[m.number] = vol;
    }

    slm_model->add_default_instances();
    BoundingBoxf bb(Pointf(0, 0), Pointf(100, 100));
    if (obj->volumes.empty()) {
        return std::nullopt;
    }
    obj->arrange_volumes(5.0, &bb);
    obj->update_bounding_box();
    obj->center_around_origin();

    for (auto& m : this->m_models) {
        for (const auto& [id, model_volume_ptr] : id_to_volume_map) {
            if (model_volume_ptr && id == m.number) {
                m.xpos = model_volume_ptr->mesh.build_plate_position.x;
                m.ypos = model_volume_ptr->mesh.build_plate_position.y;
            }
        }
    }

    if (this->slm_print) {
        this->slm_print->set_model(*slm_model);
    }
    return std::make_optional(std::make_pair(std::move(slm_model), id_to_volume_map));
}

std::vector<InternalModel> MarcAPI::get_internal_models() {
    return this->m_models;
}

MarcErrorCode MarcAPI::arrangeBuildPlate() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::setActions(const StringList& /*actions*/) {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::setTransforms(const StringList& transforms) {
    this->actions.clear();
    for (const auto& transform : transforms) {
        if (transform == "duplicate" || transform == "duplicate_grid" ||
            transform == "cut" || transform == "cut_x" || transform == "cut_y" ||
            transform == "cut_grid" || transform == "split" || transform == "repair" ||
            transform == "info" || transform == "print") {
            this->actions.push_back(transform);
        }
    }
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::conFigure() {
    if (!std::filesystem::exists(configfile_json)) {
        ErrorState::instance().set_error("Configuration file does not exist: " + configfile_json.string());
        return MARC_E_FAIL;
    }
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::conFigure_old() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::duplicate_model_objects_within_bed() {
    return MARC_E_NOTIMPL;
}

MarcErrorCode MarcAPI::center_model_objects_around_point(const Slic3r::Pointf& /*P*/) {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::duplicate() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::duplicate_grid() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::around_center() {
    if (!this->slm_model) {
        ErrorState::instance().set_error("Cannot center model: model is not initialized.");
        return MARC_E_FAIL;
    }
    this->slm_model->add_default_instances();
    this->slm_model->center_instances_around_point(Slic3r::Pointf(0, 0));
    this->slm_model->align_to_ground();
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::alignXY(const float& px, const float& py) {
    if (!this->slm_model) {
        ErrorState::instance().set_error("Cannot align model: model is not initialized.");
        return MARC_E_FAIL;
    }
    Slic3r::BoundingBoxf3 bb{ slm_model->bounding_box() };
    for (auto* obj : slm_model->objects) {
        if (obj) {
            obj->translate(-(bb.min.x - px), -(bb.min.y - py), -bb.min.z);
        }
    }
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::rotateZ(const float& angle) {
    if (!this->slm_model) {
        ErrorState::instance().set_error("Cannot rotate model: model is not initialized.");
        return MARC_E_FAIL;
    }
    for (auto* o : slm_model->objects) {
        if (o) o->rotate(Geometry::deg2rad(angle), Z);
    }
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::rotateX(const float& angle) {
    if (!this->slm_model) {
        ErrorState::instance().set_error("Cannot rotate model: model is not initialized.");
        return MARC_E_FAIL;
    }
    for (auto* o : slm_model->objects) {
        if (o) o->rotate(Geometry::deg2rad(angle), X);
    }
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::rotateY(const float& angle) {
    if (!this->slm_model) {
        ErrorState::instance().set_error("Cannot rotate model: model is not initialized.");
        return MARC_E_FAIL;
    }
    for (auto* o : slm_model->objects) {
        if (o) o->rotate(Geometry::deg2rad(angle), Y);
    }
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::scale(const float& s) {
    if (!this->slm_model) {
        ErrorState::instance().set_error("Cannot scale model: model is not initialized.");
        return MARC_E_FAIL;
    }
    if (!std::isfinite(s) || s <= 0.0f) {
        ErrorState::instance().set_error("Invalid scale factor (must be finite and > 0).");
        return MARC_E_INVALID;
    }
    for (auto* o : slm_model->objects) {
        if (o) o->scale(s);
    }
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::scaleToFit() {
    return MARC_E_NOTIMPL;
}

MarcErrorCode MarcAPI::cut(std::string opt_key, float xx, std::vector<Model>& new_models) {
    if (!this->slm_model) {
        ErrorState::instance().set_error("Cannot cut model: model is not initialized.");
        return MARC_E_FAIL;
    }
    slm_model->repair();
    slm_model->translate(0, 0, -slm_model->bounding_box().min.z);
    Slic3r::Model out;
    for (auto& o : slm_model->objects) {
        if (opt_key == "cut_x") {
            o->cut(X, xx, &out);
        } else if (opt_key == "cut_y") {
            o->cut(Y, xx, &out);
        } else if (opt_key == "cut") {
            o->cut(Z, xx, &out);
        }
    }

    if (out.objects.size() >= 2) {
        Slic3r::Model upper, lower;
        auto upper_obj = upper.add_object(*out.objects[0]);
        auto lower_obj = lower.add_object(*out.objects[1]);
        if (upper_obj && upper_obj->facets_count() > 0) new_models.push_back(upper);
        if (lower_obj && lower_obj->facets_count() > 0) new_models.push_back(lower);
    } else {
        Slic3r::Log::error("CLI") << "Cut operation did not produce enough objects." << std::endl;
    }

    this->actions.push_back("export_stl");
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::cut_grid(std::string /*opt_key*/, std::vector<Model>& /*new_models*/) {
    if (!this->slm_model) {
        ErrorState::instance().set_error("Cannot cut_grid: model is not initialized.");
        return MARC_E_FAIL;
    }
    Slic3r::TriangleMesh mesh = this->slm_model->mesh();
    mesh.repair();
    this->actions.push_back("export_stl");
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::split() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::repair() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::save_conf() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::info() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::exportslasvg() {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::print() {
    return MARC_E_NOTIMPL;
}

MarcErrorCode MarcAPI::print_help(bool /*include_print_options*/) {
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::export_model(IO::ExportFormat /*format*/) {
    return MARC_S_OK;
}

std::string MarcAPI::output_filepath(const Model& /*model*/, IO::ExportFormat format) const {
    std::string filename_format;
    filename_format = filename_format.substr(0, filename_format.find_last_of("."));
    filename_format += "." + IO::extensions.at(format);

    std::filesystem::path input_file;
    for (auto o : slm_model->objects) {
        if (!o->input_file.empty()) {
            input_file = o->input_file;
            break;
        }
    }

    PlaceholderParser pp;
    pp.set("input_filename", input_file.filename().string());
    pp.set("input_filename_base", input_file.stem().string());
    const std::string filename = pp.process(filename_format);
    return (input_file.parent_path() / filename).string();
}

MarcErrorCode MarcAPI::setConfigs(const PathList& _configfiles_paths) {
    if (_configfiles_paths.empty()) {
        ErrorState::instance().set_error("No config files provided to setConfigs.");
        return MARC_E_FAIL;
    }

    for (const auto& path : _configfiles_paths) {
        if (path.empty()) {
            ErrorState::instance().set_error("Empty path found in config list.");
            return MARC_E_FAIL;
        }
        try {
            if (!std::filesystem::exists(path)) {
                ErrorState::instance().set_error("Config file does not exist: " + path.string());
                return MARC_E_FAIL;
            }
        } catch (const std::filesystem::filesystem_error& e) {
            ErrorState::instance().set_error("Filesystem error checking config path '" + path.string() + "': " + e.what());
            return MARC_E_FAIL;
        }
    }

    this->configfile_json = _configfiles_paths.front();
    return MARC_S_OK;
}

MarcErrorCode MarcAPI::set_config_json(const std::filesystem::path filePath_) {
    if (filePath_.empty()) {
        ErrorState::instance().set_error("Empty configuration JSON path provided to set_config_json.");
        return MARC_E_INVALID;
    }

    try {
        if (!std::filesystem::exists(filePath_)) {
            ErrorState::instance().set_error("Configuration JSON file does not exist: " + filePath_.string());
            return MARC_E_FAIL;
        }
    } catch (const std::filesystem::filesystem_error& e) {
        ErrorState::instance().set_error("Filesystem error checking config JSON path '" + filePath_.string() + "': " + e.what());
        return MARC_E_FAIL;
    } catch (...) {
        ErrorState::instance().set_error("Unknown error checking config JSON path: " + filePath_.string());
        return MARC_E_FAIL;
    }

    // Parse fresh with string-literal-aware JSONC comment stripping
    Slic3r::SlmConfig parsed_cfg;
    std::string parse_err;
    if (!Marc::SlmConfigReader::loadFromFile(filePath_.string(), parsed_cfg, &parse_err)) {
        ErrorState::instance().set_error(
            parse_err.empty()
                ? ("Invalid or unreadable configuration JSON file: " + filePath_.string())
                : parse_err);
        return MARC_E_FAIL;
    }

    // Fail-fast validate global embedded laser styles against machine safety envelope
    std::string style_err;
    std::vector<std::string> style_warns;
    for (const auto& s : parsed_cfg.build_styles) {
        if (!Marc::ParamTableBuilder::validateStyle(
                s, parsed_cfg.machine_limits, 0u, style_err, style_warns)) {
            ErrorState::instance().set_error(
                "Global laser style safety violation in '" + filePath_.string() + "': " + style_err);
            return MARC_E_FAIL;
        }
    }
    for (const auto& w : style_warns) {
        emitNonBlockingWarning("MARC Slicer - Laser Parameter Warning", w);
    }

    this->global_slm_config_     = parsed_cfg;
    this->has_global_slm_config_ = true;
    this->configfile_json        = filePath_;

    // Re-lock layer_thickness on any previously registered per-part configs (call-order robustness)
    this->relockPerPartConfigsToGlobal(/*emit_warnings=*/true);
    return MARC_S_OK;
}

inline std::filesystem::path MarcAPI::getExecutableDir() {
    std::filesystem::path exePath;

#if defined(_WIN32)
    wchar_t buffer[32768];
    DWORD len = ::GetModuleFileNameW(nullptr, buffer, 32768);
    if (len > 0 && len < 32768) {
        buffer[len] = L'\0';
        exePath = std::filesystem::path(buffer);
    }
#elif defined(__APPLE__)
    char buffer[PATH_MAX];
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) == 0) {
        exePath = std::filesystem::canonical(std::filesystem::path(buffer));
    }
#elif defined(__linux__)
    char buffer[PATH_MAX];
    ssize_t len = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (len != -1) {
        buffer[len] = '\0';
        exePath = std::filesystem::canonical(std::filesystem::path(buffer));
    }
#endif

    return exePath.parent_path();
}
