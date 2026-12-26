#pragma once
// =============================================================================
// ExportMarcSlice.hpp
// -----------------------------------------------------------------------------
// Slic3r-to-Marc geometry conversion adapter.
// Includes the standalone zero-dependency MarcFormatV2.hpp (which Machine
// Control Software consumes directly without depending on libslic3r).
// =============================================================================

#include "MarcFormatV2.hpp"
#include "../libslic3r/ExPolygon.hpp"
#include "../libslic3r/Line.hpp"
#include "../libslic3r/Surface.hpp"
#include <cstdint>
#include <ctime>
#include <vector>

namespace Marc {

/// @brief Geometry tag helper used by in-memory polygon/polyline conversion helpers
struct GeometryTag {
    GeometryType     type       = GeometryType::Undefined;
    GeometryCategory category   = GeometryCategory::Point;
    uint32_t         pointCount = 0;

    constexpr GeometryTag() noexcept = default;
    constexpr GeometryTag(GeometryType t, GeometryCategory c, uint32_t count) noexcept
        : type(t), category(c), pointCount(count) {}

    [[nodiscard]] constexpr uint32_t typeAsUint() const noexcept {
        return static_cast<uint32_t>(type);
    }
    [[nodiscard]] constexpr uint32_t categoryAsUint() const noexcept {
        return static_cast<uint32_t>(category);
    }
};

struct Circle {
    GeometryTag tag;
    Point       center;
    float       radius = 0.0f;

    Circle() noexcept = default;
    explicit Circle(Point c, float r) noexcept
        : tag(GeometryType::SupportStructure, GeometryCategory::Circle, 1)
        , center(c)
        , radius(r) {}
};

struct Hatch {
    GeometryTag       tag;
    std::vector<Line> lines;

    Hatch() noexcept = default;
    explicit Hatch(GeometryType type) noexcept
        : tag(type, GeometryCategory::Hatch, 0) {}
};

struct Polyline {
    GeometryTag        tag;
    std::vector<Point> points;

    Polyline() noexcept = default;
    explicit Polyline(GeometryType type) noexcept
        : tag(type, GeometryCategory::Polyline, 0) {}
};

struct Polygon {
    GeometryTag        tag;
    std::vector<Point> points;

    Polygon() noexcept = default;
    explicit Polygon(GeometryType type) noexcept
        : tag(type, GeometryCategory::Polygon, 0) {}
};

/// @brief Converts Slic3r scaled integer geometry types to float32 mm Marc primitives
class ExportMarcSlice {
public:
    ExportMarcSlice() noexcept : origin_{0.0f, 0.0f} {}
    explicit ExportMarcSlice(const Point& origin) noexcept : origin_(origin) {}

    ~ExportMarcSlice() = default;
    ExportMarcSlice(const ExportMarcSlice&) = default;
    ExportMarcSlice& operator=(const ExportMarcSlice&) = default;
    ExportMarcSlice(ExportMarcSlice&&) noexcept = default;
    ExportMarcSlice& operator=(ExportMarcSlice&&) noexcept = default;

    [[nodiscard]] const Point& origin() const noexcept { return origin_; }

    void convrt(const Slic3r::Line& line, Line& m_line) const;
    void convrt(const Slic3r::Lines& lines, std::vector<Line>& m_lines) const;
    void convrt(const Slic3r::ExPolygon& expolygon, std::vector<Polygon>& m_polygons) const;
    void convrt(const Slic3r::ExPolygons& expolygons, std::vector<Polygon>& m_polygons) const;
    void convrt(const Slic3r::Surface& surface, std::vector<Polygon>& m_polygons) const;
    void convrt(const Slic3r::Surfaces& surfaces, std::vector<Polygon>& m_polygons) const;
    void convrt(const Slic3r::Polygon& polygon, Polygon& m_polygon) const;
    void convrt(const Slic3r::MultiPoint& mp, Polyline& m_polyline) const;
    void convrt(const Slic3r::Polygons& polygons, std::vector<Polygon>& m_polygons) const;
    void convrt(const Slic3r::Polyline& polyline, Polyline& m_polyline) const;
    void convrt(const Slic3r::Polylines& polylines, std::vector<Polyline>& m_polylines) const;
    void convrt(const Slic3r::Point& point, Point& m_point) const;
    void convrt(const Slic3r::Points& points, std::vector<Point>& m_points) const;

    void Close();

private:
    const Point origin_;
};

} // namespace Marc
