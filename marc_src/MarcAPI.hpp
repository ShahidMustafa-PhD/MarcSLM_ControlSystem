#pragma once

#define BUILDING_MARC_DLL

#include "../libslic3r/IO.hpp"
#include "../libslic3r/Model.hpp"
#include "../libslic3r/Point.hpp"
#include "../libslic3r/Geometry.hpp"
#include "../libslic3r/Log.hpp"
#include "../libslic3r/Print.hpp"
#include "../libslic3r/SimplePrint.hpp"
#include "../libslic3r/TriangleMesh.hpp"
#include "../libslic3r/SlmConfig.hpp"
#include "../libslic3r/libslic3r.h"
#include "../libslic3r/SupportMesh/MeshBVH.hpp"
#include "../marc_src/SlmPrint.hpp"
#include "../marc_dll/MarcAPIInterfaceInternal.h"

#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
    #include <windows.h>
#elif defined(__APPLE__)
    #include <mach-o/dyld.h>
    #include <limits.h>
#elif defined(__linux__)
    #include <unistd.h>
    #include <limits.h>
#endif

typedef int MarcErrorCode;

#ifndef MARC_S_OK
#define MARC_S_OK               0x00000000
#endif
#ifndef MARC_E_FAIL
#define MARC_E_FAIL             0x80004005
#endif
#ifndef MARC_E_INVALID
#define MARC_E_INVALID          0x80070057
#endif
#ifndef MARC_E_NOTIMPL
#define MARC_E_NOTIMPL          0x80004001
#endif
#ifndef MARC_E_CANCELLED
#define MARC_E_CANCELLED        0x80004004
#endif
#ifndef MARC_E_BUFFER_TOO_SMALL
#define MARC_E_BUFFER_TOO_SMALL 0x8007007A
#endif
#ifndef MARC_E_OUT_OF_BOUNDS
#define MARC_E_OUT_OF_BOUNDS    0x80070058
#endif

namespace Marc {

// Mirror bitmasks matching MarcAPIInterface.h V2 enums without requiring dllimport headers
constexpr int      kPlacementAutoArrange    = 0;
constexpr int      kPlacementGuiExplicitXYZ = 1;
constexpr int      kCoordBuildPlateWorld    = 0;
constexpr uint32_t kModelFlagExplicitXYZ       = (1u << 0);
constexpr uint32_t kModelFlagOverrideAnchors   = (1u << 1);
constexpr uint32_t kModelFlagGenerateSupport   = (1u << 2);
constexpr uint32_t kModelFlagHasPerPartConfig  = (1u << 3);

struct SupportPreviewRecord {
    int32_t               model_id           = 0;
    MarcErrorCode         status             = MARC_S_OK;
    int                   coordinate_frame   = kCoordBuildPlateWorld;
    std::string           support_stl_path;
    std::string           elevated_part_stl_path;
    std::vector<float>    vertices;
    uint32_t              vertex_count       = 0;
    std::vector<uint32_t> indices;
    uint32_t              triangle_count     = 0;
    double                overhang_area_mm2  = 0.0;
    double                support_volume_mm3 = 0.0;
    double                bounds_min_z_mm    = 0.0;
    double                bounds_max_z_mm    = 0.0;
    std::string           error_message;
};

class MarcAPI {
public:
    using PathList         = std::vector<std::filesystem::path>;
    using StringList       = std::vector<std::string>;
    using ProgressCallback = std::function<void(const char*, int)>;

    MarcAPI(float bed_width, float bed_depth, float spacing = 5.0f)
        : bed_width(bed_width), bed_depth(bed_depth), spacing(spacing) {}

    ~MarcAPI();

    // Per-handle synchronization & lock-free cooperative cancellation
    std::unique_lock<std::mutex> lockHandle() const { return std::unique_lock<std::mutex>(api_mutex_); }
    void requestCancel() noexcept { cancel_requested_.store(true, std::memory_order_release); }
    void resetCancel() noexcept { cancel_requested_.store(false, std::memory_order_release); }
    bool isCancelled() const noexcept { return cancel_requested_.load(std::memory_order_relaxed); }

    MarcErrorCode conFigure();
    MarcErrorCode conFigure_old();

    // V1 & V2 Setters
    MarcErrorCode setModels(const std::vector<InternalModel>& models);
    MarcErrorCode setModelsV2(const std::vector<InternalModel>& models);
    MarcErrorCode setPlacementMode(int mode);
    int           placementMode() const noexcept { return placement_mode_; }
    MarcErrorCode setOutputDirectory(const std::filesystem::path& dir_path);
    MarcErrorCode setConfigs(const PathList& _configfiles_paths);
    MarcErrorCode set_config_json(const std::filesystem::path filePath);
    MarcErrorCode setActions(const StringList& actions);
    MarcErrorCode setTransforms(const StringList& transforms);

    // Operations
    MarcErrorCode updateModel();
    MarcErrorCode duplicate();
    MarcErrorCode duplicate_grid();
    MarcErrorCode duplicate_model_objects_within_bed();
    MarcErrorCode around_center();
    MarcErrorCode alignXY(const float& px, const float& py);
    MarcErrorCode rotateX(const float& angle);
    MarcErrorCode rotateY(const float& angle);
    MarcErrorCode rotateZ(const float& angle);
    MarcErrorCode center_model_objects_around_point(const Slic3r::Pointf& P);
    MarcErrorCode cut(std::string opt_key, float xx, std::vector<Model>& new_models);
    MarcErrorCode cut_grid(std::string opt_key, std::vector<Model>& new_models);
    MarcErrorCode scale(const float& s);
    MarcErrorCode scaleToFit();
    MarcErrorCode split();
    MarcErrorCode save_conf();
    MarcErrorCode repair();
    MarcErrorCode info();
    MarcErrorCode print();
    MarcErrorCode exportslasvg();
    MarcErrorCode exportSlmFile();
    MarcErrorCode export_model(IO::ExportFormat format);
    MarcErrorCode arrangeBuildPlate();
    std::vector<InternalModel> get_internal_models();

    // V2 Real-Time 3D Support Preview Operations (zero layer slicing, zero disk writes)
    MarcErrorCode generateSupportsPreview();
    MarcErrorCode generateSupportsForModel(int32_t target_model_id);
    const std::vector<SupportPreviewRecord>& getSupportResults() const noexcept { return last_support_results_; }

    // Deterministic per-job accumulator reset (preserves models, configs, bed settings, callbacks, raw STL cache)
    void clear_job_accumulators() noexcept;

    // Effective per-part resolved config lookup (thread-safe under handle lock)
    Slic3r::SlmConfig resolveEffectiveConfigForModel(int32_t model_id) const;

    // Progress callback
    void registerProgressCallback(ProgressCallback cb);

private:
    struct PerPartConfigEntry {
        std::string       source_path;
        std::string       stripped_json;
        Slic3r::SlmConfig raw_parsed;
        Slic3r::SlmConfig effective;
    };
    struct RawMeshCacheEntry {
        std::uintmax_t                               file_size = 0;
        std::filesystem::file_time_type              mtime{};
        std::shared_ptr<const Slic3r::TriangleMesh>  raw_mesh;
    };

    struct PlacedPartCacheEntry {
        std::string                                        path;
        std::uintmax_t                                     file_size = 0;
        std::filesystem::file_time_type                    mtime{};
        int                                                model_id  = 0;
        double                                             xpos      = 0.0;
        double                                             ypos      = 0.0;
        double                                             zpos      = 0.0;
        double                                             roll      = 0.0;
        double                                             pitch     = 0.0;
        double                                             yaw       = 0.0;
        double                                             scale     = 1.0;
        Slic3r::BoundingBoxf3                              world_bbox;
        std::shared_ptr<Slic3r::TriangleMesh>              world_mesh;
        std::shared_ptr<Slic3r::SupportMesh::MeshBVH>      world_bvh;
    };

    mutable std::mutex       api_mutex_;
    std::atomic<bool>        cancel_requested_{false};
    int                      placement_mode_   = kPlacementAutoArrange;
    bool                     v2_models_active_ = false;
    std::filesystem::path    custom_output_dir_;

    PathList                 model_paths;
    std::filesystem::path    configfile_json;
    Slic3r::SlmConfig        global_slm_config_;
    bool                     has_global_slm_config_ = false;
    std::unordered_map<int32_t, PerPartConfigEntry> per_part_configs_;
    StringList               actions;
    StringList               transforms;
    std::vector<InternalModel> m_models;

    float bed_width;
    float bed_depth;
    float spacing;

    std::unique_ptr<Slic3r::Model> slm_model = std::make_unique<Slic3r::Model>();
    std::string                    last_outfile;
    std::unique_ptr<SlmPrint>      slm_print = std::make_unique<SlmPrint>();
    ProgressCallback               progress_callback = nullptr;

    std::unordered_map<std::string, RawMeshCacheEntry> raw_mesh_cache_;
    std::vector<PlacedPartCacheEntry>                  placed_parts_cache_;
    std::vector<SupportPreviewRecord>                  last_support_results_;

    // Internal helpers
    bool isExplicitPlacementActive() const noexcept;
    void emitNonBlockingWarning(const std::string& title, const std::string& msg) noexcept;
    void relockPerPartConfigsToGlobal(bool emit_warnings);
    MarcErrorCode validateAndStoreModels(const std::vector<InternalModel>& models, bool is_v2);
    MarcErrorCode loadCachedRawMesh(const std::string& path_str,
                                    std::shared_ptr<const Slic3r::TriangleMesh>& out_mesh,
                                    std::uintmax_t& out_size,
                                    std::filesystem::file_time_type& out_mtime);
    MarcErrorCode buildExplicitPlacedPart(const InternalModel& model,
                                          bool build_bvh,
                                          PlacedPartCacheEntry& out_entry);
    MarcErrorCode runSupportPreviewInternal(std::optional<int32_t> single_model_id);

    MarcErrorCode print_help(bool include_print_options = false);
    void report_progress(const char* message, int percent) noexcept;
    std::string output_filepath(const Model& model, IO::ExportFormat format) const;
    inline std::filesystem::path getExecutableDir();

    std::pair<std::unique_ptr<Model>, std::map<int, ModelVolume*>> buildPlate;
    std::optional<std::pair<std::unique_ptr<Model>, std::map<int, ModelVolume*>>> create_build_plate();
};

} // namespace Marc
