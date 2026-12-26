// Your derived class
#pragma once
#include "../libslic3r/SimplePrint.hpp"
#include "../libslic3r/Extruder.hpp"
#include "../libslic3r/Point.hpp"
//#include "../libslic3r/PrintConfig.hpp"
//#include "../libslic3r/PrintConfig.hpp"
#include "../libslic3r/Log.hpp"
#include "../libslic3r/Layer.hpp"
#include "../libslic3r/ExtrusionEntity.hpp"
#include "../libslic3r/ExtrusionEntityCollection.hpp"
#include "../libslic3r/SurfaceCollection.hpp"
#include <ctime>
#include <iostream>
#include "SVG.hpp"// Slm SVG class Modified.....
#include <iostream>
#include <string>
#include "BuildStyleConfigManager.h"
#include "MarcFile.hpp"
#include "ExportMarcSlice.hpp"
#include "slmHatches.hpp"

namespace Marc {

    class SlmPrint : public Slic3r::SimplePrint {
    public:
    SlmPrint() ;
    /// @brief 
    ~SlmPrint(){}

    void export_slm_svg();
    void export_slm_slice();
    void write_svg_layers(const std::string& outputDir);
    void readBuildStyles(const std::filesystem::path&  stylesfile_json);
    void readSlmConfig(const std::filesystem::path& configfile_json);
    void set_slm_config(const SlmConfig& cfg) { jconfig = cfg; }
    void set_export_context(float bedWidth, float bedDepth, const std::vector<PartEntry>& parts) {
        bed_width_    = bedWidth;
        bed_depth_    = bedDepth;
        part_entries_ = parts;
    }
    void apply_all_configs();// applies the SlmConfig to all PrintObjects and PrintRegions
    void apply_all_configs(const std::vector<SlmConfig>& per_region_configs);
    void clear_job_state() noexcept;
    void to_marc(const std::string& outputDir) ;
    void from_marc(const std::string& inputDir);
    void write_svg_slm_segments(const std::string& outputDir);

    void set_model_name(const std::string& modelName) { model_name_ = modelName.empty() ? "Model" : modelName; }
    const std::string& model_name() const { return model_name_; }
    const std::string& last_marc_file_path() const { return last_marc_file_path_; }
    const std::string& last_svg_dir_path() const { return last_svg_dir_path_; }
    const std::string& last_support_stl_path() const { return last_support_stl_path_; }
    const std::string& last_part_stl_path() const { return last_part_stl_path_; }
    const SlmConfig& slm_config() const { return jconfig; }

   private:
    Slic3r::PrintObject* object;
    std::string model_name_ = "Model";
    std::string last_marc_file_path_;
    std::string last_svg_dir_path_;
    std::string last_support_stl_path_;
    std::string last_part_stl_path_;
    std::vector<BuildStyle> buildStyles;
    SlmConfig jconfig;
    float bed_width_  = 200.0f;
    float bed_depth_  = 200.0f;
    std::vector<PartEntry> part_entries_;
    std::string role_color(const Slic3r::ExtrusionEntity* entity) const;
    std::string role_name(const Slic3r::ExtrusionEntity* entity) const;
    std::vector<std::pair<std::string, std::string>> current_legend_;
    void record_legend(const std::string& label, const std::string& color);
   
    
    
    //void process_entity(const ExtrusionEntity* entity, Marc::SVG *sv);
    //void process_entity(const ExtrusionEntity* entity, std::unique_ptr<Marc::SVG>& sv);
    
private:
    void processLayerRegions(const Slic3r::LayerRegionPtrs& regions, std::unique_ptr<Marc::SVG>& sv);
    void processHatches(const std::vector<SlmHatch>& hatches, std::unique_ptr<Marc::SVG>& sv);
    void processEntities(const Slic3r::ExtrusionEntitiesPtr& entities, std::unique_ptr<Marc::SVG>& sv);
    void processBridgedAreas(const Slic3r::Polylines& bridged, std::unique_ptr<Marc::SVG>& sv);
    void processUnsupportedBridgeEdges(const Slic3r::Polylines& edges, std::unique_ptr<Marc::SVG>& sv);
    void process_entity(const ExtrusionEntity* entity, std::unique_ptr<Marc::SVG>& sv);
    void process_surface(const Slic3r::Surface& surface, std::unique_ptr<Marc::SVG>& sv);
    void process_surface_collection(const Slic3r::SurfaceCollection& surfaces, std::unique_ptr<Marc::SVG>& sv);
    std::string surface_color(Slic3r::Surface* surface) const;

    void processSurfaceCollection(const SurfaceCollection& support_surfaces, std::unique_ptr<Marc::SVG>& sv);
    // In SlmPrint.hpp
void write_svg_support_layers(const std::string& outputDir);
void processSupportIslands(const ExPolygonCollection& islands, std::unique_ptr<Marc::SVG>& sv);
    std::string get_color_for_type(Marc::ThermalSegmentType type) const;
    std::string get_name_for_type(Marc::ThermalSegmentType type) const;

    };

}