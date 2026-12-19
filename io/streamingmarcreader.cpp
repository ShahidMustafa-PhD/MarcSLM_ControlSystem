#include "streamingmarcreader.h"
#include <filesystem>

namespace marc {

static bool checkMagic(const char magic[4]) {
    return magic[0] == 'M' && magic[1] == 'A' && magic[2] == 'R' && magic[3] == 'C';
}

static bool openIfstream(std::ifstream& is, const std::filesystem::path& p) {
#if defined(_WIN32)
    is.open(p.wstring(), std::ios::binary);
#else
    is.open(p.string(), std::ios::binary);
#endif
    return static_cast<bool>(is);
}

// ============================================================================
// Constructor / Destructor
// ============================================================================

StreamingMarcReader::StreamingMarcReader(const std::wstring& path) {
    openFile(path);
    readHeader();
}

StreamingMarcReader::StreamingMarcReader(const std::string& path) {
    openFile(std::filesystem::path(path).wstring());
    readHeader();
}

StreamingMarcReader::~StreamingMarcReader() {
    if (m_ifstream.is_open()) {
        m_ifstream.close();
    }
}

// ============================================================================
// File I/O
// ============================================================================

void StreamingMarcReader::openFile(const std::wstring& path) {
    if (!openIfstream(m_ifstream, std::filesystem::path(path))) {
        throw std::runtime_error("Failed to open MARC file");
    }
}

void StreamingMarcReader::readHeader() {
    try {
        readBytes(&m_header, sizeof(MarcHeader));
        if (!checkMagic(m_header.magic)) {
            throw std::runtime_error("Invalid MARC magic number");
        }
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("Failed to read MARC header: ") + e.what());
    }
}

// ============================================================================
// Layer Reading (Streaming)
// ============================================================================

Layer StreamingMarcReader::readNextLayer() {
    if (!hasNextLayer()) {
        throw std::runtime_error("No more layers to read");
    }

    Layer L;
    if (m_bufferedLayer.has_value()) {
        L = std::move(*m_bufferedLayer);
        m_bufferedLayer.reset();
    } else {
        L = readLayer();
    }

    ++m_currentLayerIndex;

    // Derive dynamic layerThickness (mm) strictly from the .marc file when not serialized in v1.
    // For Layer 0, peek Layer 1 into the 1-layer lookahead buffer so Layer 0 gets the true .marc slice spacing
    // (avoiding any initial base Z-offset like 0.30 mm and never depending on GUI Powder Fill spinboxes).
    constexpr float kMinValidThicknessMm = 0.005f;
    constexpr float kMaxValidThicknessMm = 0.500f;

    if (L.layerThickness < kMinValidThicknessMm || L.layerThickness > kMaxValidThicknessMm) {
        if (!m_hasPrevLayer) {
            if (m_layersReadFromStream < m_header.totalLayers) {
                m_bufferedLayer = readLayer();
                const float dh = m_bufferedLayer->layerHeight - L.layerHeight;
                if (dh >= kMinValidThicknessMm && dh <= kMaxValidThicknessMm) {
                    L.layerThickness = dh;
                    m_lastValidThickness = dh;
                } else if (L.layerHeight >= kMinValidThicknessMm && L.layerHeight <= kMaxValidThicknessMm) {
                    L.layerThickness = L.layerHeight;
                    m_lastValidThickness = L.layerHeight;
                } else {
                    L.layerThickness = m_lastValidThickness;
                }
            } else {
                if (L.layerHeight >= kMinValidThicknessMm && L.layerHeight <= kMaxValidThicknessMm) {
                    L.layerThickness = L.layerHeight;
                    m_lastValidThickness = L.layerHeight;
                } else {
                    L.layerThickness = m_lastValidThickness;
                }
            }
        } else {
            const float dh = L.layerHeight - m_prevLayerHeight;
            if (dh >= kMinValidThicknessMm && dh <= kMaxValidThicknessMm) {
                L.layerThickness = dh;
                m_lastValidThickness = dh;
            } else {
                L.layerThickness = m_lastValidThickness;
            }
        }
    } else {
        m_lastValidThickness = L.layerThickness;
    }

    m_prevLayerHeight = L.layerHeight;
    m_hasPrevLayer = true;
    return L;
}

Layer StreamingMarcReader::readLayer() {
    Layer L{};
    try {
        readPod(L.layerNumber);
        readPod(L.layerHeight);

        if (m_header.version >= 2) {
            readPod(L.layerThickness);
        } else {
            L.layerThickness = 0.0f; // Derived from consecutive layerHeight in readNextLayer()
        }

        // Hatches
        uint32_t hatchCount = 0;
        readPod(hatchCount);
        L.hatches.reserve(hatchCount);
        for (uint32_t i = 0; i < hatchCount; ++i) {
            L.hatches.emplace_back(readHatch());
        }

        // Polylines
        uint32_t polylineCount = 0;
        readPod(polylineCount);
        L.polylines.reserve(polylineCount);
        for (uint32_t i = 0; i < polylineCount; ++i) {
            L.polylines.emplace_back(readPolyline());
        }

        // Polygons
        uint32_t polygonCount = 0;
        readPod(polygonCount);
        L.polygons.reserve(polygonCount);
        for (uint32_t i = 0; i < polygonCount; ++i) {
            L.polygons.emplace_back(readPolygon());
        }

        // No circles
        L.support_circles.clear();

        ++m_layersReadFromStream;
        return L;
    } catch (const std::exception& e) {
        throw std::runtime_error(
            std::string("Failed to read layer ") + std::to_string(m_layersReadFromStream) + 
            std::string(": ") + e.what()
        );
    }
}

// ============================================================================
// Geometry Reading
// ============================================================================

GeometryTag StreamingMarcReader::readGeometryTag() {
    GeometryTag tag{};
    readPod(tag.type);
    readPod(tag.category);
    readPod(tag.pointCount);
    return tag;
}

Hatch StreamingMarcReader::readHatch() {
    Hatch h{};
    h.tag = readGeometryTag();
    uint32_t vertices = h.tag.pointCount;
    uint32_t lineCount = vertices / 2;
    h.lines.resize(lineCount);
    for (uint32_t i = 0; i < lineCount; ++i) {
        readPod(h.lines[i].a);
        readPod(h.lines[i].b);
    }
    if (vertices % 2 == 1) {
        Point dummy{};
        readPod(dummy);
    }
    return h;
}

Polyline StreamingMarcReader::readPolyline() {
    Polyline p{};
    p.tag = readGeometryTag();
    p.points.resize(p.tag.pointCount);
    for (uint32_t i = 0; i < p.tag.pointCount; ++i) {
        readPod(p.points[i]);
    }
    return p;
}

Polygon StreamingMarcReader::readPolygon() {
    Polygon p{};
    p.tag = readGeometryTag();
    p.points.resize(p.tag.pointCount);
    for (uint32_t i = 0; i < p.tag.pointCount; ++i) {
        readPod(p.points[i]);
    }
    return p;
}

Circle StreamingMarcReader::readCircle() {
    Circle c{};
    c.tag = readGeometryTag();
    readPod(c.center);
    readPod(c.radius);
    return c;
}

} // namespace marc
