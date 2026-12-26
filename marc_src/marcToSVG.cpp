#include "marcToSVG.hpp"
#include <iostream>

// All Marc::Point / Marc::Line / Marc::Polygon coordinates in .marc files are ALREADY
// unscaled physical millimeters (mm). Display zoom is handled cleanly by SVG
// viewBox="0 0 270 230" -> width="2700" height="2300", eliminating any *10 macro!

namespace Marc {

bool marcToSVG::open(const char* afilename)
{
    if (this->f != NULL) {
        Close();
    }
    this->filename = afilename;
    this->origin.x = -120.0f;
    this->origin.y = -110.0f;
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

void
marcToSVG::draw(const Line &line, std::string stroke, float stroke_width)
{
    if (!this->f) return;
    const float sw = (stroke_width == 0.0f) ? 0.1f : stroke_width;
    fprintf(this->f,
        "   <line x1=\"%f\" y1=\"%f\" x2=\"%f\" y2=\"%f\" style=\"stroke: %s; stroke-width: %f\"",
        line.a.x - origin.x, line.a.y - origin.y,
        line.b.x - origin.x, line.b.y - origin.y,
        stroke.c_str(), sw);
    if (this->arrows)
        fprintf(this->f, " marker-end=\"url(#endArrow)\"");
    fprintf(this->f, "/>\n");
}

void
marcToSVG::draw(const std::vector<Line> &lines, std::string stroke, float stroke_width)
{
    for (std::vector<Line>::const_iterator it = lines.begin(); it != lines.end(); ++it)
        this->draw(*it, stroke, stroke_width);
}

void
marcToSVG::draw(const Polyline &polyline, std::string stroke, float stroke_width)
{
    this->stroke = stroke;
    this->path(this->get_path_d(polyline.points, false), false, stroke_width, 1.f);
}

void
marcToSVG::draw(const std::vector<Polyline> &polylines, std::string stroke, float stroke_width)
{
    for (std::vector<Polyline>::const_iterator it = polylines.begin(); it != polylines.end(); ++it)
        this->draw(*it, stroke, stroke_width);
}

void
marcToSVG::draw(const Polygon &polygon, std::string stroke, float stroke_width)
{
    this->stroke = stroke;
    this->path(this->get_path_d(polygon.points, true), false, stroke_width, 1.f);
}

void marcToSVG::draw(const std::vector<Polygon> &polygons, std::string stroke, float stroke_width)
{
    for (std::vector<Polygon>::const_iterator it = polygons.begin(); it != polygons.end(); ++it)
        this->draw(*it, stroke, stroke_width);
}

void
marcToSVG::draw(const Point &point, std::string fill, float iradius)
{
    if (!this->f) return;
    float radius = (iradius == 0.0f) ? 0.3f : iradius;
    std::ostringstream svg;
    svg << "   <circle cx=\"" << (point.x - origin.x) << "\" cy=\"" << (point.y - origin.y)
        << "\" r=\"" << radius << "\" "
        << "style=\"stroke:black; stroke-width: 0.1; fill: " << fill << "\" />";

    fprintf(this->f, "%s\n", svg.str().c_str());
}

void
marcToSVG::draw(const std::vector<Point> &points, std::string fill, float radius)
{
    for (std::vector<Point>::const_iterator it = points.begin(); it != points.end(); ++it)
        this->draw(*it, fill, radius);
}

void
marcToSVG::path(const std::string &d, bool fill, float stroke_width, const float fill_opacity)
{
    if (!this->f) return;
    float lineWidth = 0.f;
    if (!fill)
        lineWidth = (stroke_width == 0.0f) ? 0.2f : stroke_width;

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
marcToSVG::get_path_d(const std::vector<Point> &mp, bool closed) const
{
    std::ostringstream d;
    d << "M ";
    for (std::vector<Point>::const_iterator p = mp.begin(); p != mp.end(); ++p) {
        d << (p->x - origin.x) << "  ";
        d << (p->y - origin.y) << "  ";
    }
    if (closed) d << "Z";
    return d.str();
}

void marcToSVG::draw_text(const Point &pt, const char *text, const char *color)
{
    if (!this->f) return;
    fprintf(this->f,
        "<text x=\"%f\" y=\"%f\" font-family=\"sans-serif\" font-size=\"2.0\" fill=\"%s\">%s</text>",
        pt.x - origin.x,
        pt.y - origin.y,
        color, text);
}

void marcToSVG::draw_legend(const Point &pt, const char *text, const char *color)
{
    if (!this->f) return;
    fprintf(this->f,
        "<circle cx=\"%f\" cy=\"%f\" r=\"1.0\" fill=\"%s\"/>",
        pt.x - origin.x,
        pt.y - origin.y,
        color);
    fprintf(this->f,
        "<text x=\"%f\" y=\"%f\" font-family=\"sans-serif\" font-size=\"1.0\" fill=\"%s\">%s</text>",
        (pt.x - origin.x) + 2.0f,
        pt.y - origin.y,
        "black", text);
}

void marcToSVG::draw_build_plate(float radius_mm)
{
    if (!this->f) return;

    // All coordinates are 1:1 physical millimeters (mm)
    const float cx = 0.0f - origin.x;     // 120.0 mm
    const float cy = 0.0f - origin.y;     // 110.0 mm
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

void marcToSVG::draw_legend_box(const std::vector<std::pair<std::string, std::string>>& items)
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

void marcToSVG::layer_section_start(const char *text)
{
    if (!this->f) return;
    fprintf(this->f, "<g id=\"%s\">\n", text);
}

void marcToSVG::layer_section_end()
{
    if (!this->f) return;
    fprintf(this->f, "</g>\n");
}

void
marcToSVG::Close()
{
    if (this->f == NULL) return;
    fprintf(this->f, "</svg>\n");
    fclose(this->f);
    this->f = NULL;
}

}
