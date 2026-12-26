#include "marcv2svg.h"
#include "thermalsegmentpalette.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>
#include <vector>

namespace marc {

namespace {

std::string xmlEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;";  break;
            case '<': out += "&lt;";   break;
            case '>': out += "&gt;";   break;
            case '"': out += "&quot;"; break;
            default:  out += c;        break;
        }
    }
    return out;
}

std::string fmt(double v) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3) << v;
    return oss.str();
}

} // namespace

bool MarcV2SvgWriter::writeLayer(const Marc::MarcV2Reader& reader,
                                 const Marc::LayerV2& layer,
                                 const std::string& filePath) const {
    std::ofstream os(filePath, std::ios::out | std::ios::trunc);
    if (!os) return false;

    const double bedW = reader.header().bedWidth > 0.0f
        ? static_cast<double>(reader.header().bedWidth) : m_opt.defaultBedMm;
    const double bedD = reader.header().bedDepth > 0.0f
        ? static_cast<double>(reader.header().bedDepth) : m_opt.defaultBedMm;
    const double margin = m_opt.marginMm;

    const double minX = -(bedW / 2.0 + margin);
    const double minY = -(bedD / 2.0 + margin);
    const double w = bedW + 2.0 * margin;
    const double h = bedD + 2.0 * margin;

    os << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    os << "<svg xmlns=\"http://www.w3.org/2000/svg\" version=\"1.1\" viewBox=\""
       << fmt(minX) << " " << fmt(minY) << " " << fmt(w) << " " << fmt(h) << "\">\n";
    os << "  <title>Layer " << layer.header.layerNumber
       << " Z=" << fmt(static_cast<double>(layer.header.zHeight)) << " mm</title>\n";

    os << "  <g id=\"build-plate\">\n";
    os << "    <rect x=\"" << fmt(-bedW / 2.0) << "\" y=\"" << fmt(-bedD / 2.0)
       << "\" width=\"" << fmt(bedW) << "\" height=\"" << fmt(bedD)
       << "\" fill=\"none\" stroke=\"#222222\" stroke-width=\"0.25\"/>\n";
    os << "    <line x1=\"" << fmt(-bedW / 2.0) << "\" y1=\"0\" x2=\"" << fmt(bedW / 2.0)
       << "\" y2=\"0\" stroke=\"#aaaaaa\" stroke-width=\"0.12\" stroke-dasharray=\"0.8,0.6\"/>\n";
    os << "    <line x1=\"0\" y1=\"" << fmt(-bedD / 2.0) << "\" x2=\"0\" y2=\"" << fmt(bedD / 2.0)
       << "\" stroke=\"#aaaaaa\" stroke-width=\"0.12\" stroke-dasharray=\"0.8,0.6\"/>\n";
    os << "    <circle cx=\"0\" cy=\"0\" r=\"0.55\" fill=\"red\" stroke=\"#8b0000\" stroke-width=\"0.15\"/>\n";
    os << "  </g>\n";

    std::vector<std::pair<std::string, std::string>> legend;
    auto recordLegend = [&legend](const std::string& label, const std::string& color) {
        for (const auto& e : legend) if (e.first == label) return;
        legend.emplace_back(label, color);
    };

    for (const Marc::ScanBlock& blk : layer.blocks) {
        const Marc::GeometryType gtype = blk.type();
        const Marc::GeometryCategory cat = blk.category();
        const ThermalSegmentStyle style = thermalSegmentStyle(gtype, cat);

        const Marc::PartEntry* part = reader.findPartById(blk.header.partId);
        const Marc::LaserParamRecord* param = reader.findParamById(blk.header.paramSetId);
        const std::string partName = part ? std::string(part->partName) : std::string();
        const std::string paramName = param ? std::string(param->name) : std::string();

        recordLegend(style.label, style.color);

        os << "  <g data-part-id=\"" << blk.header.partId
           << "\" data-part-name=\"" << xmlEscape(partName)
           << "\" data-param-set-id=\"" << blk.header.paramSetId
           << "\" data-param-name=\"" << xmlEscape(paramName)
           << "\" data-segment=\"" << static_cast<uint32_t>(gtype)
           << "\" data-category=\"" << static_cast<uint32_t>(cat)
           << "\" data-scan-order=\"" << blk.header.scanOrder
           << "\" data-is-support=\"" << ((blk.header.flags & Marc::MARC_BLOCK_FLAG_IS_SUPPORT) ? 1u : 0u)
           << "\" data-closed-loop=\"" << ((blk.header.flags & Marc::MARC_BLOCK_FLAG_CLOSED_LOOP) ? 1u : 0u)
           << "\" stroke=\"" << style.color << "\" fill=\"none\">\n";

        switch (cat) {
            case Marc::GeometryCategory::Hatch: {
                for (const Marc::Line& ln : blk.lines) {
                    os << "    <line x1=\"" << fmt(static_cast<double>(ln.a.x)) << "\" y1=\"" << fmt(-static_cast<double>(ln.a.y))
                       << "\" x2=\"" << fmt(static_cast<double>(ln.b.x)) << "\" y2=\"" << fmt(-static_cast<double>(ln.b.y))
                       << "\" stroke-width=\"0.025\"/>\n";
                }
                break;
            }
            case Marc::GeometryCategory::Polyline:
            case Marc::GeometryCategory::Polygon: {
                if (blk.points.empty()) break;
                const bool closed = (cat == Marc::GeometryCategory::Polygon) ||
                                    ((blk.header.flags & Marc::MARC_BLOCK_FLAG_CLOSED_LOOP) != 0u);
                os << "    <polyline points=\"";
                for (size_t i = 0; i < blk.points.size(); ++i) {
                    if (i) os << " ";
                    os << fmt(static_cast<double>(blk.points[i].x)) << ","
                       << fmt(-static_cast<double>(blk.points[i].y));
                }
                if (closed && blk.points.size() > 1) {
                    os << " " << fmt(static_cast<double>(blk.points[0].x)) << ","
                       << fmt(-static_cast<double>(blk.points[0].y));
                }
                os << "\" stroke-width=\"0.02\"/>\n";
                break;
            }
            case Marc::GeometryCategory::Point: {
                for (const Marc::Point& p : blk.points) {
                    os << "    <circle cx=\"" << fmt(static_cast<double>(p.x)) << "\" cy=\"" << fmt(-static_cast<double>(p.y))
                       << "\" r=\"0.08\" fill=\"" << style.color << "\"/>\n";
                }
                break;
            }
            case Marc::GeometryCategory::Circle: {
                for (const Marc::CirclePrim& c : blk.circles) {
                    const double r = std::max(0.08, static_cast<double>(c.radius));
                    os << "    <circle cx=\"" << fmt(static_cast<double>(c.center.x)) << "\" cy=\"" << fmt(-static_cast<double>(c.center.y))
                       << "\" r=\"" << fmt(r) << "\"/>\n";
                }
                break;
            }
            default:
                break;
        }

        os << "  </g>\n";
    }

    if (!legend.empty()) {
        const double boxX = minX + 2.0;
        const double boxY = minY + 2.0;
        const double boxW = 52.0;
        const double rowH = 3.6;
        const double boxH = 6.2 + legend.size() * rowH + 2.0;
        os << "  <g id=\"legend\">\n";
        os << "    <rect x=\"" << fmt(boxX) << "\" y=\"" << fmt(boxY)
           << "\" width=\"" << fmt(boxW) << "\" height=\"" << fmt(boxH)
           << "\" rx=\"0.8\" ry=\"0.8\" fill=\"#f8f9fa\" stroke=\"#333333\" stroke-width=\"0.2\"/>\n";
        os << "    <text x=\"" << fmt(boxX + 2.2) << "\" y=\"" << fmt(boxY + 3.8)
           << "\" font-family=\"sans-serif\" font-size=\"2.6\" font-weight=\"bold\" fill=\"#111111\">Scan Vector Groups</text>\n";
        for (size_t i = 0; i < legend.size(); ++i) {
            const double ry = boxY + 6.2 + 2.6 + i * rowH;
            os << "    <rect x=\"" << fmt(boxX + 2.2) << "\" y=\"" << fmt(ry - 1.5)
               << "\" width=\"3.4\" height=\"1.8\" fill=\"" << legend[i].second << "\" stroke=\"#333333\" stroke-width=\"0.1\"/>\n";
            os << "    <text x=\"" << fmt(boxX + 7.0) << "\" y=\"" << fmt(ry)
               << "\" font-family=\"sans-serif\" font-size=\"2.2\" fill=\"#222222\">"
               << xmlEscape(legend[i].first) << "</text>\n";
        }
        os << "  </g>\n";
    }

    os << "</svg>\n";
    return static_cast<bool>(os);
}

} // namespace marc

