#include "SVG.hpp"
#include <iostream>

namespace Marc {

namespace {
// Pure 1:1 conversion from Slic3r fixed-point coord_t (nanometers) to physical millimeters (mm).
// Display zoom is handled cleanly by SVG viewBox="0 0 270 230" -> width="2700" height="2300".
inline float to_mm(Slic3r::coord_t x) noexcept {
    return static_cast<float>(Slic3r::unscale(x));
}

inline float to_mm_f(double x) noexcept {
    return static_cast<float>(x * Slic3r::SCALING_FACTOR);
}
} // namespace

bool SVG::open(const char* afilename)
{
    if (this->f != NULL) {
        Close();
    }
    this->filename = afilename;
    this->origin   = Point(scale_(-120.0), scale_(-110.0));
    this->f = fopen(afilename, "w");
    if (this->f == NULL) {
        return false;
    }

    fprintf(this->f,
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.0//EN\" \"http://www.w3.org/TR/2001/REC-SVG-20010904/DTD/svg10.dtd\">\n"
        "<svg height=\"2300\" width=\"2700\" viewBox=\"0 0 270 230\" xmlns=\"http://www.w3.org/2000/svg\" xmlns:svg=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\">\n"
        "   <rect width=\"100%%\" height=\"100%%\" fill=\"white\" />\n"
        "   <marker id=\"endArrow\" markerHeight=\"8\" markerUnits=\"strokeWidth\" markerWidth=\"10\" orient=\"auto\" refX=\"1\" refY=\"5\" viewBox=\"0 0 10 10\">\n"
        "      <polyline fill=\"darkblue\" points=\"0,0 10,5 0,10 1,5\" />\n"
        "   </marker>\n"
    );

    return true;
}

bool SVG::open(const char* afilename, const BoundingBox &bbox, const coord_t bbox_offset, bool aflipY)
{
    if (this->f != NULL) {
        Close();
    }
    this->filename = afilename;
    this->origin   = bbox.min - Point(bbox_offset, bbox_offset);
    this->flipY    = aflipY;
    this->f        = ::fopen(afilename, "w");
    if (f == NULL)
        return false;
    float w = to_mm(bbox.max.x - bbox.min.x + 2 * bbox_offset);
    float h = to_mm(bbox.max.y - bbox.min.y + 2 * bbox_offset);
    fprintf(this->f,
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.0//EN\" \"http://www.w3.org/TR/2001/REC-SVG-20010904/DTD/svg10.dtd\">\n"
        "<svg height=\"%fmm\" width=\"%fmm\" viewBox=\"0 0 %f %f\" xmlns=\"http://www.w3.org/2000/svg\" xmlns:svg=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\">\n"
        "   <marker id=\"endArrow\" markerHeight=\"8\" markerUnits=\"strokeWidth\" markerWidth=\"10\" orient=\"auto\" refX=\"1\" refY=\"5\" viewBox=\"0 0 10 10\">\n"
        "      <polyline fill=\"darkblue\" points=\"0,0 10,5 0,10 1,5\" />\n"
        "   </marker>\n",
        h, w, w, h);
    return true;
}

void
SVG::draw(const Line &line, std::string stroke, coordf_t stroke_width)
{
    if (!this->f) return;
    const float sw = (stroke_width == 0) ? 0.1f : static_cast<float>(stroke_width);
    fprintf(this->f,
        "   <line x1=\"%f\" y1=\"%f\" x2=\"%f\" y2=\"%f\" style=\"stroke: %s; stroke-width: %f\"",
        to_mm(line.a.x - origin.x), to_mm(line.a.y - origin.y),
        to_mm(line.b.x - origin.x), to_mm(line.b.y - origin.y),
        stroke.c_str(), sw);
    if (this->arrows)
        fprintf(this->f, " marker-end=\"url(#endArrow)\"");
    fprintf(this->f, "/>\n");
}

void SVG::draw(const ThickLine &line, const std::string &fill, const std::string &stroke, coordf_t stroke_width)
{
    if (!this->f) return;
    Pointf dir(line.b.x-line.a.x, line.b.y-line.a.y);
    Pointf perp(-dir.y, dir.x);
    coordf_t len = sqrt(perp.x*perp.x + perp.y*perp.y);
    coordf_t da  = coordf_t(0.5)*line.a_width/len;
    coordf_t db  = coordf_t(0.5)*line.b_width/len;
    fprintf(this->f,
        "   <polygon points=\"%f,%f %f,%f %f,%f %f,%f\" style=\"fill:%s; stroke: %s; stroke-width: %f\"/>\n",
        to_mm_f(line.a.x-da*perp.x-origin.x),
        to_mm_f(line.a.y-da*perp.y-origin.y),
        to_mm_f(line.b.x-db*perp.x-origin.x),
        to_mm_f(line.b.y-db*perp.y-origin.y),
        to_mm_f(line.b.x+db*perp.x-origin.x),
        to_mm_f(line.b.y+db*perp.y-origin.y),
        to_mm_f(line.a.x+da*perp.x-origin.x),
        to_mm_f(line.a.y+da*perp.y-origin.y),
        fill.c_str(), stroke.c_str(),
        (stroke_width == 0) ? 0.1f : static_cast<float>(stroke_width));
}

void
SVG::draw(const Lines &lines, std::string stroke, coordf_t stroke_width)
{
    for (Lines::const_iterator it = lines.begin(); it != lines.end(); ++it)
        this->draw(*it, stroke, stroke_width);
}

void
SVG::draw(const IntersectionLines &lines, std::string stroke)
{
    for (IntersectionLines::const_iterator it = lines.begin(); it != lines.end(); ++it)
        this->draw((Line)*it, stroke);
}

void
SVG::draw(const ExPolygon &expolygon, std::string fill, const float fill_opacity)
{
    this->fill = fill;
    
    std::string d;
    Polygons pp = expolygon;
    for (Polygons::const_iterator p = pp.begin(); p != pp.end(); ++p) {
        d += this->get_path_d(*p, true) + " ";
    }
    this->path(d, true, 0, fill_opacity);
}

void 
SVG::draw_outline(const ExPolygon &expolygon, std::string stroke_outer, std::string stroke_holes, coordf_t stroke_width)
{
    draw_outline(expolygon.contour, stroke_outer, stroke_width);
    for (Polygons::const_iterator it = expolygon.holes.begin(); it != expolygon.holes.end(); ++ it) {
        draw_outline(*it, stroke_holes, stroke_width);
    }
}

void
SVG::draw(const ExPolygons &expolygons, std::string fill, const float fill_opacity)
{
    for (ExPolygons::const_iterator it = expolygons.begin(); it != expolygons.end(); ++it)
        this->draw(*it, fill, fill_opacity);
}

void 
SVG::draw_outline(const ExPolygons &expolygons, std::string stroke_outer, std::string stroke_holes, coordf_t stroke_width)
{
    for (ExPolygons::const_iterator it = expolygons.begin(); it != expolygons.end(); ++ it)
        draw_outline(*it, stroke_outer, stroke_holes, stroke_width);
}

void
SVG::draw(const Surface &surface, std::string fill, const float fill_opacity)
{
    draw(surface.expolygon, fill, fill_opacity);
}

void 
SVG::draw_outline(const Surface &surface, std::string stroke_outer, std::string stroke_holes, coordf_t stroke_width)
{
    draw_outline(surface.expolygon, stroke_outer, stroke_holes, stroke_width);
}

void
SVG::draw(const Surfaces &surfaces, std::string fill, const float fill_opacity)
{
    for (Surfaces::const_iterator it = surfaces.begin(); it != surfaces.end(); ++it)
        this->draw(*it, fill, fill_opacity);
}

void 
SVG::draw_outline(const Surfaces &surfaces, std::string stroke_outer, std::string stroke_holes, coordf_t stroke_width)
{
    for (Surfaces::const_iterator it = surfaces.begin(); it != surfaces.end(); ++ it)
        draw_outline(*it, stroke_outer, stroke_holes, stroke_width);
}

void
SVG::draw(const SurfacesPtr &surfaces, std::string fill, const float fill_opacity)
{
    for (SurfacesPtr::const_iterator it = surfaces.begin(); it != surfaces.end(); ++it)
        this->draw(*(*it), fill, fill_opacity);
}

void 
SVG::draw_outline(const SurfacesPtr &surfaces, std::string stroke_outer, std::string stroke_holes, coordf_t stroke_width)
{
    for (SurfacesPtr::const_iterator it = surfaces.begin(); it != surfaces.end(); ++ it)
        draw_outline(*(*it), stroke_outer, stroke_holes, stroke_width);
}

void
SVG::draw(const Polygon &polygon, std::string fill)
{
    this->fill = fill;
    this->path(this->get_path_d(polygon, true), !fill.empty(), 0, 1.f);
}

void
SVG::draw(const Polygons &polygons, std::string fill)
{
    for (Polygons::const_iterator it = polygons.begin(); it != polygons.end(); ++it)
        this->draw(*it, fill);
}

void
SVG::draw(const Polyline &polyline, std::string stroke, coordf_t stroke_width)
{
    this->stroke = stroke;
    this->path(this->get_path_d(polyline, false), false, stroke_width, 1.f);
}

void
SVG::draw(const Polylines &polylines, std::string stroke, coordf_t stroke_width)
{
    for (Polylines::const_iterator it = polylines.begin(); it != polylines.end(); ++it)
        this->draw(*it, stroke, stroke_width);
}

void SVG::draw(const ThickLines &thicklines, const std::string &fill, const std::string &stroke, coordf_t stroke_width)
{
    for (ThickLines::const_iterator it = thicklines.begin(); it != thicklines.end(); ++it)
        this->draw(*it, fill, stroke, stroke_width);
}

void
SVG::draw(const ThickPolylines &polylines, const std::string &stroke, coordf_t stroke_width)
{
    for (ThickPolylines::const_iterator it = polylines.begin(); it != polylines.end(); ++it)
        this->draw((Polyline)*it, stroke, stroke_width);
}

void 
SVG::draw(const ThickPolylines &thickpolylines, const std::string &fill, const std::string &stroke, coordf_t stroke_width)
{
    for (ThickPolylines::const_iterator it = thickpolylines.begin(); it != thickpolylines.end(); ++ it)
        draw(it->thicklines(), fill, stroke, stroke_width);
}

void
SVG::draw(const Point &point, std::string fill, coord_t iradius)
{
    if (!this->f) return;
    float radius = (iradius == 0) ? 0.3f : to_mm(iradius);
    std::ostringstream svg;
    svg << "   <circle cx=\"" << to_mm(point.x - origin.x) << "\" cy=\"" << to_mm(point.y - origin.y)
        << "\" r=\"" << radius << "\" "
        << "style=\"stroke:black; stroke-width: 0.1; fill: " << fill << "\" />";
    
    fprintf(this->f, "%s\n", svg.str().c_str());
}

void
SVG::draw(const Points &points, std::string fill, coord_t radius)
{
    for (Points::const_iterator it = points.begin(); it != points.end(); ++it)
        this->draw(*it, fill, radius);
}

void 
SVG::draw(const ClipperLib::Path &polygon, double scale, std::string stroke, coordf_t stroke_width)
{
    this->stroke = stroke;
    this->path(this->get_path_d(polygon, scale, true), false, stroke_width, 1.f);
}

void 
SVG::draw(const ClipperLib::Paths &polygons, double scale, std::string stroke, coordf_t stroke_width)
{
    for (ClipperLib::Paths::const_iterator it = polygons.begin(); it != polygons.end(); ++ it)
        draw(*it, scale, stroke, stroke_width);
}

void 
SVG::draw_outline(const Polygon &polygon, std::string stroke, coordf_t stroke_width)
{
    this->stroke = stroke;
    this->path(this->get_path_d(polygon, true), false, stroke_width, 1.f);
}

void 
SVG::draw_outline(const Polygons &polygons, std::string stroke, coordf_t stroke_width)
{
    for (Polygons::const_iterator it = polygons.begin(); it != polygons.end(); ++ it)
        draw_outline(*it, stroke, stroke_width);
}

void
SVG::path(const std::string &d, bool fill, coordf_t stroke_width, const float fill_opacity)
{
    if (!this->f) return;
    float lineWidth = 0.f;
    if (! fill)
        lineWidth = (stroke_width == 0) ? 0.2f : static_cast<float>(stroke_width);

    fprintf(
        this->f,
        "   <path d=\"%s\" style=\"fill: %s; stroke: %s; stroke-width: %f; fill-type: evenodd\" %s fill-opacity=\"%f\" />\n",
        d.c_str(),
        fill ? this->fill.c_str() : "none",
        this->stroke.c_str(),
        lineWidth, 
        (this->arrows && !fill) ? " marker-end=\"url(#endArrow)\"" : "",
        fill_opacity
    );
}

std::string
SVG::get_path_d(const MultiPoint &mp, bool closed) const
{
    std::ostringstream d;
    d << "M ";
    for (Points::const_iterator p = mp.points.begin(); p != mp.points.end(); ++p) {
        d << to_mm(p->x - origin.x) << "  ";
        d << to_mm(p->y - origin.y) << "  ";
    }
    if (closed) d << "Z";
    return d.str();
}

std::string
SVG::get_path_d(const ClipperLib::Path &path, double scale, bool closed) const
{
    std::ostringstream d;
    d << "M ";
    for (ClipperLib::Path::const_iterator p = path.begin(); p != path.end(); ++p) {
        d << to_mm_f(scale * p->X - origin.x) << " ";
        d << to_mm_f(scale * p->Y - origin.y) << " ";
    }
    if (closed) d << "z";
    return d.str();
}

void SVG::draw_text(const Point &pt, const char *text, const char *color)
{
    if (!this->f) return;
    fprintf(this->f,
        "<text x=\"%f\" y=\"%f\" font-family=\"sans-serif\" font-size=\"2.0\" fill=\"%s\">%s</text>",
        to_mm(pt.x - origin.x),
        to_mm(pt.y - origin.y),
        color, text);
}

void SVG::draw_legend(const Point &pt, const char *text, const char *color)
{
    if (!this->f) return;
    fprintf(this->f,
        "<circle cx=\"%f\" cy=\"%f\" r=\"1.0\" fill=\"%s\"/>",
        to_mm(pt.x - origin.x),
        to_mm(pt.y - origin.y),
        color);
    fprintf(this->f,
        "<text x=\"%f\" y=\"%f\" font-family=\"sans-serif\" font-size=\"1.0\" fill=\"%s\">%s</text>",
        to_mm(pt.x - origin.x) + 2.0f,
        to_mm(pt.y - origin.y),
        "black", text);
}

void SVG::draw_build_plate(float radius_mm)
{
    if (!this->f) return;

    // All coordinates are 1:1 physical millimeters (mm)
    const float cx = to_mm(0 - origin.x); // 120.0 mm
    const float cy = to_mm(0 - origin.y); // 110.0 mm
    const float r_mm = radius_mm;         // 80.0 mm (8 cm radius, 16 cm diameter)

    const int max_cm = 10;                // -10 cm to +10 cm outer coordinate frame
    const float ruler_half = max_cm * 10.0f; // 100.0 mm (10 cm)
    const float x_ruler_y = cy + ruler_half; // 210.0 mm (below build plate circle)
    const float y_ruler_x = cx - ruler_half; // 20.0 mm  (left of build plate circle)

    fprintf(this->f, "   <g id=\"build-plate\">\n");

    // Through-center X and Y axis reference lines (no text on build plate)
    fprintf(this->f,
        "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"#aaaaaa\" stroke-width=\"0.12\" stroke-dasharray=\"0.8,0.6\" />\n",
        cx - r_mm, cy, cx + r_mm, cy);
    fprintf(this->f,
        "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"#aaaaaa\" stroke-width=\"0.12\" stroke-dasharray=\"0.8,0.6\" />\n",
        cx, cy - r_mm, cx, cy + r_mm);

    // Tick marks along the through-center X and Y axes (every 5 cm = 50 mm major, 1 cm = 10 mm minor; no text on plate)
    const int plate_cm = static_cast<int>(radius_mm / 10.0f);
    for (int cm = -plate_cm; cm <= plate_cm; ++cm) {
        if (cm == 0) continue;
        const float offset_mm = cm * 10.0f;
        const bool is_major = (cm % 5 == 0);
        const float tick_half = is_major ? 1.2f : 0.5f;
        const char* tick_color = is_major ? "#555555" : "#bbbbbb";
        const float tick_width = is_major ? 0.18f : 0.10f;

        fprintf(this->f,
            "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"%s\" stroke-width=\"%.2f\" />\n",
            cx + offset_mm, cy - tick_half, cx + offset_mm, cy + tick_half, tick_color, tick_width);
        fprintf(this->f,
            "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"%s\" stroke-width=\"%.2f\" />\n",
            cx - tick_half, cy + offset_mm, cx + tick_half, cy + offset_mm, tick_color, tick_width);
    }

    // Build plate circle (80 mm radius)
    fprintf(this->f,
        "      <circle cx=\"%.2f\" cy=\"%.2f\" r=\"%.2f\" style=\"stroke: #222222; stroke-width: 0.25; fill: none\" />\n",
        cx, cy, r_mm);

    // Center dot at build plate origin (0, 0)
    fprintf(this->f,
        "      <circle cx=\"%.2f\" cy=\"%.2f\" r=\"0.55\" style=\"stroke: #8b0000; stroke-width: 0.15; fill: red\" />\n",
        cx, cy);

    // Outer X-axis scale line (below build plate circle)
    fprintf(this->f,
        "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"#222222\" stroke-width=\"0.20\" />\n",
        cx - ruler_half, x_ruler_y, cx + ruler_half, x_ruler_y);

    for (int cm = -max_cm; cm <= max_cm; ++cm) {
        const float x_pos = cx + cm * 10.0f;
        const bool is_major = (cm % 5 == 0);
        const float tick_len = is_major ? 1.8f : 0.9f;
        fprintf(this->f,
            "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"#222222\" stroke-width=\"%.2f\" />\n",
            x_pos, x_ruler_y, x_pos, x_ruler_y + tick_len, is_major ? 0.20f : 0.12f);
        if (is_major) {
            fprintf(this->f,
                "      <text x=\"%.2f\" y=\"%.2f\" font-family=\"sans-serif\" font-size=\"2.4\" text-anchor=\"middle\" fill=\"#222222\">%d cm</text>\n",
                x_pos, x_ruler_y + 4.6f, cm);
        }
    }
    fprintf(this->f,
        "      <text x=\"%.2f\" y=\"%.2f\" font-family=\"sans-serif\" font-size=\"2.6\" font-weight=\"bold\" text-anchor=\"middle\" fill=\"#222222\">X Axis (cm)</text>\n",
        cx, x_ruler_y + 9.2f);

    // Outer Y-axis scale line (left of build plate circle)
    fprintf(this->f,
        "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"#222222\" stroke-width=\"0.20\" />\n",
        y_ruler_x, cy - ruler_half, y_ruler_x, cy + ruler_half);

    for (int cm = -max_cm; cm <= max_cm; ++cm) {
        const float y_pos = cy + cm * 10.0f;
        const bool is_major = (cm % 5 == 0);
        const float tick_len = is_major ? 1.8f : 0.9f;
        fprintf(this->f,
            "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"#222222\" stroke-width=\"%.2f\" />\n",
            y_ruler_x - tick_len, y_pos, y_ruler_x, y_pos, is_major ? 0.20f : 0.12f);
        if (is_major) {
            fprintf(this->f,
                "      <text x=\"%.2f\" y=\"%.2f\" font-family=\"sans-serif\" font-size=\"2.4\" text-anchor=\"end\" dominant-baseline=\"middle\" fill=\"#222222\">%d cm</text>\n",
                y_ruler_x - 2.6f, y_pos, cm);
        }
    }
    fprintf(this->f,
        "      <text x=\"%.2f\" y=\"%.2f\" font-family=\"sans-serif\" font-size=\"2.6\" font-weight=\"bold\" text-anchor=\"middle\" fill=\"#222222\">Y Axis (cm)</text>\n",
        y_ruler_x, cy - ruler_half - 3.2f);

    fprintf(this->f, "   </g>\n");
}

void SVG::draw_legend_box(const std::vector<std::pair<std::string, std::string>>& items)
{
    if (!this->f || items.empty()) return;

    const float box_x = 206.0f;
    const float box_y = 6.0f;
    const float box_w = 60.0f;
    const float header_h = 6.2f;
    const float row_h = 3.6f;
    const float pad_bottom = 2.0f;
    const float box_h = header_h + items.size() * row_h + pad_bottom;

    fprintf(this->f, "   <g id=\"legend\">\n");
    fprintf(this->f,
        "      <rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" rx=\"0.8\" ry=\"0.8\" fill=\"#f8f9fa\" stroke=\"#333333\" stroke-width=\"0.20\" />\n",
        box_x, box_y, box_w, box_h);
    fprintf(this->f,
        "      <text x=\"%.2f\" y=\"%.2f\" font-family=\"sans-serif\" font-size=\"2.6\" font-weight=\"bold\" fill=\"#111111\">Scan Vector Groups</text>\n",
        box_x + 2.2f, box_y + 3.8f);
    fprintf(this->f,
        "      <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"#cccccc\" stroke-width=\"0.15\" />\n",
        box_x + 1.8f, box_y + 5.2f, box_x + box_w - 1.8f, box_y + 5.2f);

    for (size_t i = 0; i < items.size(); ++i) {
        const float row_y = box_y + header_h + 2.6f + static_cast<float>(i) * row_h;
        fprintf(this->f,
            "      <rect x=\"%.2f\" y=\"%.2f\" width=\"3.4\" height=\"1.8\" fill=\"%s\" stroke=\"#333333\" stroke-width=\"0.10\" />\n",
            box_x + 2.2f, row_y - 1.5f, items[i].second.c_str());
        fprintf(this->f,
            "      <text x=\"%.2f\" y=\"%.2f\" font-family=\"sans-serif\" font-size=\"2.2\" fill=\"#222222\">%s</text>\n",
            box_x + 7.0f, row_y, items[i].first.c_str());
    }
    fprintf(this->f, "   </g>\n");
}

void SVG::layer_section_start(const char *text)
{
    if (!this->f) return;
    fprintf(this->f, "<g id=\"%s\">\n", text);
}

void SVG::layer_section_end()
{
    if (!this->f) return;
    fprintf(this->f, "</g>\n");
}

void
SVG::Close()
{
    if (this->f == NULL) return;
    fprintf(this->f, "</svg>\n");
    fclose(this->f);
    this->f = NULL;
}

void SVG::export_expolygons(const char *path, const BoundingBox &bbox, const Slic3r::ExPolygons &expolygons, std::string stroke_outer, std::string stroke_holes, coordf_t stroke_width)
{
    SVG svg(path, bbox);
    svg.draw(expolygons);
    svg.draw_outline(expolygons, stroke_outer, stroke_holes, stroke_width);
    svg.Close();
}

}
