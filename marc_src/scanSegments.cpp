#include "scanSegments.hpp"
#include "ExportMarcSlice.hpp"
#include <iostream>

namespace Marc {

scanSegments::scanSegments(Slic3r::PrintObject* printObject, const SlmConfig& fallbackConfig)
    : m_object(printObject), m_fallback_cfg(fallbackConfig) {}

void scanSegments::segment_all()
{
    if (!m_object) {
        std::cerr << "scanSegments: null PrintObject" << std::endl;
        return;
    }

    for (const Slic3r::Layer* layer : m_object->layers) {
        segment_layer(layer);
    }

    for (const Slic3r::SupportLayer* s : m_object->support_layers) {
        segment_support_layer(s);
    }
}

void scanSegments::segment_layer(const Slic3r::Layer* layer)
{
    if (!layer) return;
    segment_layer_regions(layer->regions);
}

void scanSegments::segment_layer_regions(const Slic3r::LayerRegionPtrs& regions)
{
    for (Slic3r::LayerRegion* region : regions) {
        if (!region) continue;
        const SlmConfig& rcfg = (region->region() != nullptr)
            ? region->region()->jconfig
            : m_fallback_cfg;
        segment_single_region(region, rcfg);
    }
}

void scanSegments::segment_single_region(Slic3r::LayerRegion* region, const SlmConfig& rcfg)
{
    // Reset any stale per-region segment buffers
    region->segment_hatches_.clear();
    region->segment_polylines_.clear();
    region->ordered_segments_.clear();

    // Legacy 2D support fallback: generate hatches for 2D support_surfaces if not already built
    if (!region->support_3d_generated && !region->support_surfaces.surfaces.empty()) {
        bool has_support_hatches = false;
        for (const Slic3r::SlmHatch& h : region->hatches) {
            if ((h.surface_type & Slic3r::stSupport) != 0) {
                has_support_hatches = true;
                break;
            }
        }
        if (!has_support_hatches) {
            region->make_support_hatches();
        }
    }

    auto emit_part_groups = [&]() {
        if (rcfg.infill_first) {
            emit_part_infill_group(region, rcfg);
            emit_part_contour_group(region);
        } else {
            emit_part_contour_group(region);
            emit_part_infill_group(region, rcfg);
        }
    };

    if (rcfg.support_scan_first) {
        emit_support_group(region, rcfg);
        emit_part_groups();
    } else {
        emit_part_groups();
        emit_support_group(region, rcfg);
    }
}

void scanSegments::emit_support_group(Slic3r::LayerRegion* region, const SlmConfig& rcfg)
{
    if (region->support_3d_generated) {
        // 1. 3D Support Border Contours (SupportContourVolume = 16)
        if (!region->support_contour_polylines.empty()) {
            Marc::ScanSegmentPolyline seg;
            seg.polys = region->support_contour_polylines;
            seg.type  = Marc::SupportContourVolume;
            region->segment_polylines_.push_back(seg);

            Marc::OrderedScanSegment oseg;
            oseg.type          = Marc::SupportContourVolume;
            oseg.kind          = Marc::OrderedSegmentKind::OpenPolylines;
            oseg.is_support    = true;
            oseg.bidirectional = false;
            oseg.polylines     = region->support_contour_polylines;
            region->ordered_segments_.push_back(std::move(oseg));
        }

        // 2. 3D Support Internal Hatches (SupportHatch = 17)
        for (const Slic3r::SlmHatch& h : region->hatches) {
            if ((h.surface_type & Slic3r::stSupport) == 0 || h.lines().empty()) continue;

            Marc::ScanSegmentHatch seg;
            seg.hatches = h.lines();
            seg.type    = Marc::SupportHatch;
            region->segment_hatches_.push_back(seg);

            Marc::OrderedScanSegment oseg;
            oseg.type          = Marc::SupportHatch;
            oseg.kind          = Marc::OrderedSegmentKind::HatchLines;
            oseg.is_support    = true;
            oseg.bidirectional = rcfg.scan_bidirectional;
            oseg.lines         = h.lines();
            region->ordered_segments_.push_back(std::move(oseg));
        }

        // 3. 3D Support Micro-Tip Exposures (PointSequence = 18)
        if (!region->support_point_exposures.empty()) {
            const int pt_mode = rcfg.style_by_id(18).laserMode;
            if (pt_mode == 2) {
                // Pulsed PointSequence mode (laserMode == 2): emit discrete exposure centroids
                Marc::OrderedScanSegment oseg;
                oseg.type          = Marc::PointSequence;
                oseg.kind          = Marc::OrderedSegmentKind::PointExposures;
                oseg.is_support    = true;
                oseg.bidirectional = false;
                oseg.points.reserve(region->support_point_exposures.size());

                Marc::ScanSegmentPolyline legacy_seg;
                legacy_seg.type = Marc::PointSequence;
                legacy_seg.polys.reserve(region->support_point_exposures.size());

                for (const Slic3r::Line& ln : region->support_point_exposures) {
                    oseg.points.emplace_back((ln.a.x + ln.b.x) / 2, (ln.a.y + ln.b.y) / 2);
                    Slic3r::Polyline pl;
                    pl.points.push_back(ln.a);
                    pl.points.push_back(ln.b);
                    legacy_seg.polys.push_back(std::move(pl));
                }
                region->ordered_segments_.push_back(std::move(oseg));
                region->segment_polylines_.push_back(std::move(legacy_seg));
            } else {
                // Vector short-chord micro-exposures
                Marc::ScanSegmentPolyline seg;
                seg.type = Marc::PointSequence;
                seg.polys.reserve(region->support_point_exposures.size());
                for (const Slic3r::Line& ln : region->support_point_exposures) {
                    Slic3r::Polyline pl;
                    pl.points.push_back(ln.a);
                    pl.points.push_back(ln.b);
                    seg.polys.push_back(std::move(pl));
                }
                Marc::OrderedScanSegment oseg;
                oseg.type          = Marc::PointSequence;
                oseg.kind          = Marc::OrderedSegmentKind::OpenPolylines;
                oseg.is_support    = true;
                oseg.bidirectional = false;
                oseg.polylines     = seg.polys;
                region->ordered_segments_.push_back(std::move(oseg));
                region->segment_polylines_.push_back(std::move(seg));
            }
        }
    } else {
        // Legacy 2D support fallback: support hatches + ExternalSupports outlines
        for (const Slic3r::SlmHatch& h : region->hatches) {
            if ((h.surface_type & Slic3r::stSupport) == 0 || h.lines().empty()) continue;

            Marc::ScanSegmentHatch seg;
            seg.hatches = h.lines();
            seg.type    = Marc::SupportHatch;
            region->segment_hatches_.push_back(seg);

            Marc::OrderedScanSegment oseg;
            oseg.type          = Marc::SupportHatch;
            oseg.kind          = Marc::OrderedSegmentKind::HatchLines;
            oseg.is_support    = true;
            oseg.bidirectional = rcfg.scan_bidirectional;
            oseg.lines         = h.lines();
            region->ordered_segments_.push_back(std::move(oseg));
        }

        if (!region->support_surfaces.surfaces.empty()) {
            for (const Slic3r::Surface& s : region->support_surfaces.surfaces) {
                Slic3r::Polylines pls = expolygon_to_polylines(s.expolygon);
                if (pls.empty()) continue;

                Marc::ScanSegmentPolyline seg;
                seg.polys = pls;
                seg.type  = Marc::ExternalSupports;
                region->segment_polylines_.push_back(seg);

                Marc::OrderedScanSegment oseg;
                oseg.type          = Marc::ExternalSupports;
                oseg.kind          = Marc::OrderedSegmentKind::OpenPolylines;
                oseg.is_support    = true;
                oseg.bidirectional = false;
                oseg.polylines     = std::move(pls);
                region->ordered_segments_.push_back(std::move(oseg));
            }
        }
    }
}

void scanSegments::emit_part_infill_group(Slic3r::LayerRegion* region, const SlmConfig& rcfg)
{
    // 1. CoreNormalHatch (8) and CoreOverhangHatch (7)
    for (const Slic3r::SlmHatch& h : region->hatches) {
        if ((h.surface_type & Slic3r::stSupport) != 0 || h.lines().empty()) continue;

        const Marc::ThermalSegmentType ttype = ((h.surface_type & Slic3r::stBridge) != 0)
            ? Marc::CoreOverhangHatch
            : Marc::CoreNormalHatch;

        Marc::ScanSegmentHatch seg;
        seg.hatches = h.lines();
        seg.type    = ttype;
        region->segment_hatches_.push_back(seg);

        Marc::OrderedScanSegment oseg;
        oseg.type          = ttype;
        oseg.kind          = Marc::OrderedSegmentKind::HatchLines;
        oseg.is_support    = false;
        oseg.bidirectional = rcfg.scan_bidirectional;
        oseg.lines         = h.lines();
        region->ordered_segments_.push_back(std::move(oseg));
    }

    // 2. Gap/Thin fills -> CoreContourHatch (9)
    if (!region->thin_fills.entities.empty()) {
        for (const Slic3r::ExtrusionEntity* e : region->thin_fills.entities) {
            collect_extrusion_entity(e, region, true, Marc::CoreContourHatch);
        }
    }

    // 3. Concentric infill loops -> CoreContourHatch (9)
    if (!region->concentric_infill_polylines.empty()) {
        Marc::ScanSegmentPolyline seg;
        seg.polys = region->concentric_infill_polylines;
        seg.type  = Marc::CoreContourHatch;
        region->segment_polylines_.push_back(seg);

        Marc::OrderedScanSegment oseg;
        oseg.type          = Marc::CoreContourHatch;
        oseg.kind          = Marc::OrderedSegmentKind::ClosedPolygons;
        oseg.is_support    = false;
        oseg.bidirectional = false;
        oseg.polylines     = region->concentric_infill_polylines;
        region->ordered_segments_.push_back(std::move(oseg));
    }
}

void scanSegments::emit_part_contour_group(Slic3r::LayerRegion* region)
{
    if (region->perimeters.entities.empty()) return;
    for (const Slic3r::ExtrusionEntity* e : region->perimeters.entities) {
        collect_extrusion_entity(e, region, false, Marc::CoreContour_Volume);
    }
}

void scanSegments::collect_extrusion_entity(const Slic3r::ExtrusionEntity* entity,
                                            Slic3r::LayerRegion* region,
                                            bool override_type,
                                            Marc::ThermalSegmentType forced_type)
{
    if (!entity || !region) return;

    if (const Slic3r::ExtrusionPath* path = dynamic_cast<const Slic3r::ExtrusionPath*>(entity)) {
        if (path->polyline.points.empty()) return;
        const Marc::ThermalSegmentType ttype = override_type ? forced_type : role_to_segment(path->get_role());

        Marc::ScanSegmentPolyline seg;
        seg.polys = Slic3r::Polylines{ path->polyline };
        seg.type  = ttype;
        region->segment_polylines_.push_back(seg);

        Marc::OrderedScanSegment oseg;
        oseg.type          = ttype;
        oseg.kind          = Marc::OrderedSegmentKind::OpenPolylines;
        oseg.is_support    = (ttype == Marc::ExternalSupports || ttype == Marc::SupportContourVolume);
        oseg.bidirectional = false;
        oseg.polylines     = Slic3r::Polylines{ path->polyline };
        region->ordered_segments_.push_back(std::move(oseg));
    } else if (const Slic3r::ExtrusionLoop* loop = dynamic_cast<const Slic3r::ExtrusionLoop*>(entity)) {
        for (const Slic3r::ExtrusionPath& p : loop->paths) {
            if (p.polyline.points.empty()) continue;
            const Marc::ThermalSegmentType ttype = override_type ? forced_type : role_to_segment(p.get_role());

            Marc::ScanSegmentPolyline seg;
            seg.polys = Slic3r::Polylines{ p.polyline };
            seg.type  = ttype;
            region->segment_polylines_.push_back(seg);

            Marc::OrderedScanSegment oseg;
            oseg.type          = ttype;
            oseg.kind          = Marc::OrderedSegmentKind::OpenPolylines;
            oseg.is_support    = (ttype == Marc::ExternalSupports || ttype == Marc::SupportContourVolume);
            oseg.bidirectional = false;
            oseg.polylines     = Slic3r::Polylines{ p.polyline };
            region->ordered_segments_.push_back(std::move(oseg));
        }
    } else if (const Slic3r::ExtrusionEntityCollection* coll =
               dynamic_cast<const Slic3r::ExtrusionEntityCollection*>(entity)) {
        for (const Slic3r::ExtrusionEntity* sub : coll->entities) {
            collect_extrusion_entity(sub, region, override_type, forced_type);
        }
    }
}

void scanSegments::segment_support_layer(const Slic3r::SupportLayer* layer)
{
    if (!layer || layer->regions.empty()) return;
    for (const Slic3r::ExPolygon& exp : layer->support_islands) {
        Slic3r::Polylines pls = expolygon_to_polylines(exp);
        if (pls.empty()) continue;
        for (Slic3r::LayerRegion* region : layer->regions) {
            if (!region) continue;
            Marc::ScanSegmentPolyline seg{pls, Marc::ExternalSupports};
            region->segment_polylines_.push_back(seg);

            Marc::OrderedScanSegment oseg;
            oseg.type       = Marc::ExternalSupports;
            oseg.kind       = Marc::OrderedSegmentKind::OpenPolylines;
            oseg.is_support = true;
            oseg.polylines  = pls;
            region->ordered_segments_.push_back(std::move(oseg));
        }
    }
}

Slic3r::Polylines scanSegments::polygon_to_polylines(const Slic3r::Polygon& poly)
{
    return Slic3r::Polylines{ poly.split_at_first_point() };
}

Slic3r::Polylines scanSegments::expolygon_to_polylines(const Slic3r::ExPolygon& exp)
{
    Slic3r::Polylines pls = polygon_to_polylines(exp.contour);
    for (const auto& hole : exp.holes) {
        Slic3r::Polylines hpl = polygon_to_polylines(hole);
        pls.insert(pls.end(), hpl.begin(), hpl.end());
    }
    return pls;
}

Marc::ThermalSegmentType scanSegments::role_to_segment(Slic3r::ExtrusionRole role)
{
    using namespace Slic3r;
    switch (role) {
        case erPerimeter:                return Marc::CoreContour_Volume;
        case erExternalPerimeter:        return Marc::CoreContour_Volume;
        case erOverhangPerimeter:        return Marc::CoreContour_Overhang;
        case erInternalInfill:           return Marc::CoreNormalHatch;
        case erSolidInfill:              return Marc::CoreContourHatch;
        case erTopSolidInfill:           return Marc::CoreContourHatch;
        case erBridgeInfill:             return Marc::CoreOverhangHatch;
        case erGapFill:                  return Marc::CoreContourHatch;
        case erSkirt:                    return Marc::CoreContour_Volume;
        case erSupportMaterial:          return Marc::ExternalSupports;
        case erSupportMaterialInterface: return Marc::ExternalSupports;
        case erNone:                     return Marc::CoreContour_Volume;
        default:                         return Marc::CoreContour_Volume;
    }
}

} // namespace Marc
