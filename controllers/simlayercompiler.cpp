#include "simlayercompiler.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

#include "io/thermalsegmentpalette.h"

namespace sim {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kMinJumpDistSqMm = 1e-6f; // (0.001 mm)^2

std::string safeFixedString(const char* p, std::size_t maxLen) {
    std::string out;
    out.reserve(maxLen);
    for (std::size_t i = 0; i < maxLen; ++i) {
        if (p[i] == '\0') break;
        out.push_back(p[i]);
    }
    return out;
}

bool isSupportBlock(const Marc::ScanBlock& blk) noexcept {
    if ((blk.header.flags & Marc::MARC_BLOCK_FLAG_IS_SUPPORT) != 0u) {
        return true;
    }
    using Marc::GeometryType;
    const GeometryType gt = blk.type();
    return gt == GeometryType::SupportStructure ||
           gt == GeometryType::Thermal_SupportContourVolume ||
           gt == GeometryType::Thermal_SupportHatch ||
           gt == GeometryType::Thermal_ExternalSupports;
}

bool isContourBlock(const Marc::ScanBlock& blk) noexcept {
    using Marc::GeometryCategory;
    using Marc::GeometryType;
    const GeometryCategory cat = blk.category();
    if (cat == GeometryCategory::Polygon || cat == GeometryCategory::Circle) {
        return true;
    }
    if (cat == GeometryCategory::Polyline &&
        (blk.header.flags & Marc::MARC_BLOCK_FLAG_CLOSED_LOOP) != 0u) {
        return true;
    }
    const GeometryType gt = blk.type();
    return gt == GeometryType::Perimeter ||
           gt == GeometryType::Thermal_CoreContour_Volume ||
           gt == GeometryType::Thermal_CoreContour_Overhang ||
           gt == GeometryType::Thermal_HollowShell1Contour_Volume ||
           gt == GeometryType::Thermal_HollowShell1Contour_Overhang ||
           gt == GeometryType::Thermal_HollowShell2Contour_Volume ||
           gt == GeometryType::Thermal_HollowShell2Contour_Overhang ||
           gt == GeometryType::Thermal_SupportContourVolume;
}

float pointToSegmentDistSq(Marc::Point p, Marc::Point a, Marc::Point b) noexcept {
    const float vx = b.x - a.x;
    const float vy = b.y - a.y;
    const float wx = p.x - a.x;
    const float wy = p.y - a.y;
    const float lenSq = vx * vx + vy * vy;
    if (lenSq <= 1e-10f) {
        return wx * wx + wy * wy;
    }
    float t = (wx * vx + wy * vy) / lenSq;
    t = (std::max)(0.0f, (std::min)(1.0f, t));
    const float projX = a.x + t * vx;
    const float projY = a.y + t * vy;
    const float dx = p.x - projX;
    const float dy = p.y - projY;
    return dx * dx + dy * dy;
}

// Iterative Ramer-Douglas-Peucker simplification on an open polyline chain.
std::vector<Marc::Point> simplifyChainRdp(const std::vector<Marc::Point>& pts, float tolMm) {
    if (pts.size() <= 3 || tolMm <= 0.0f) {
        return pts;
    }
    const float tolSq = tolMm * tolMm;
    std::vector<uint8_t> keep(pts.size(), 0u);
    keep.front() = 1u;
    keep.back() = 1u;

    std::vector<std::pair<std::size_t, std::size_t>> stack;
    stack.reserve(64);
    stack.emplace_back(0, pts.size() - 1);

    while (!stack.empty()) {
        const auto [first, last] = stack.back();
        stack.pop_back();
        if (last <= first + 1) continue;

        float maxDistSq = -1.0f;
        std::size_t splitIdx = first;
        for (std::size_t i = first + 1; i < last; ++i) {
            const float dSq = pointToSegmentDistSq(pts[i], pts[first], pts[last]);
            if (dSq > maxDistSq) {
                maxDistSq = dSq;
                splitIdx = i;
            }
        }

        if (maxDistSq > tolSq && splitIdx > first && splitIdx < last) {
            keep[splitIdx] = 1u;
            stack.emplace_back(first, splitIdx);
            stack.emplace_back(splitIdx, last);
        }
    }

    std::vector<Marc::Point> out;
    out.reserve(pts.size());
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if (keep[i]) out.push_back(pts[i]);
    }
    return out;
}

void appendStrataEdge(Marc::Point a,
                      Marc::Point b,
                      float zTop,
                      float zBottom,
                      uint32_t wireRgba,
                      uint32_t quadTopRgba,
                      uint32_t quadBotRgba,
                      uint32_t flagsBits,
                      Tier1LayerStrata& out) {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float lenSq = dx * dx + dy * dy;
    if (lenSq < 1e-8f) return;

    out.wireVertices.push_back(SimLineVertex{a.x, a.y, zTop, wireRgba, flagsBits});
    out.wireVertices.push_back(SimLineVertex{b.x, b.y, zTop, wireRgba, flagsBits});

    const float invLen = 1.0f / std::sqrt(lenSq);
    const float nx = dy * invLen;
    const float ny = -dx * invLen;

    // Two triangles forming vertical side-wall ribbon [zBottom .. zTop]
    const SimStrataVertex v0{a.x, a.y, zBottom, nx, ny, 0.15f, quadBotRgba, flagsBits};
    const SimStrataVertex v1{b.x, b.y, zBottom, nx, ny, 0.15f, quadBotRgba, flagsBits};
    const SimStrataVertex v2{b.x, b.y, zTop,    nx, ny, 0.30f, quadTopRgba, flagsBits};
    const SimStrataVertex v3{a.x, a.y, zTop,    nx, ny, 0.30f, quadTopRgba, flagsBits};

    out.quadVertices.push_back(v0);
    out.quadVertices.push_back(v1);
    out.quadVertices.push_back(v2);

    out.quadVertices.push_back(v0);
    out.quadVertices.push_back(v2);
    out.quadVertices.push_back(v3);
}

uint32_t makeStrataMetallicColor(const marc::ThermalSegmentDarkColor& dc, bool isSupport, bool isBottom) noexcept {
    // Sintered Ti6Al4V / Inconel metallic sheen tinted subtly by thermal segment
    float r = 148.0f * 0.62f + static_cast<float>(dc.r) * 0.38f;
    float g = 158.0f * 0.62f + static_cast<float>(dc.g) * 0.38f;
    float b = 174.0f * 0.62f + static_cast<float>(dc.b) * 0.38f;
    if (isSupport) {
        r = 120.0f * 0.5f + static_cast<float>(dc.r) * 0.5f;
        g = 115.0f * 0.5f + static_cast<float>(dc.g) * 0.5f;
        b = 140.0f * 0.5f + static_cast<float>(dc.b) * 0.5f;
    }
    if (isBottom) {
        r *= 0.80f;
        g *= 0.80f;
        b *= 0.80f;
    }
    const auto clampU8 = [](float v) -> uint8_t {
        return static_cast<uint8_t>((std::max)(0.0f, (std::min)(255.0f, v)));
    };
    return marc::packRgba(clampU8(r), clampU8(g), clampU8(b), isSupport ? 200u : 242u);
}

} // namespace

void SimLayerCompiler::extractTier1StrataOnly(uint32_t layerIndex,
                                              const Marc::LayerV2& layer,
                                              Tier1LayerStrata& outStrata,
                                              float simplifyTolMm,
                                              float extrudeHeightMm) {
    outStrata = Tier1LayerStrata{};
    outStrata.layerIndex = layerIndex;
    outStrata.zHeightMm = layer.header.zHeight;
    const float dz = (extrudeHeightMm > 1e-4f)
        ? extrudeHeightMm
        : (layer.header.layerThickness > 1e-4f ? layer.header.layerThickness : 0.05f);
    outStrata.thicknessMm = dz;
    const float zTop = layer.header.zHeight;
    const float zBot = zTop - dz;

    bool foundExplicitContours = false;
    for (const Marc::ScanBlock& blk : layer.blocks) {
        if (!isContourBlock(blk)) continue;

        const bool support = isSupportBlock(blk);
        const auto dc = marc::thermalSegmentDarkColor(blk.type(), blk.category());
        const uint32_t flagsBits = (1u << dc.bitIndex) | (support ? (1u << SIM_SUPPORT_HIDE_BIT) : 0u);
        const uint32_t wireRgba = marc::packRgba(dc.r, dc.g, dc.b, support ? 175u : 225u);
        const uint32_t topRgba = makeStrataMetallicColor(dc, support, false);
        const uint32_t botRgba = makeStrataMetallicColor(dc, support, true);

        const Marc::GeometryCategory cat = blk.category();
        if ((cat == Marc::GeometryCategory::Polygon || cat == Marc::GeometryCategory::Polyline) &&
            blk.points.size() >= 2) {
            foundExplicitContours = true;
            const bool closed = (cat == Marc::GeometryCategory::Polygon) ||
                                ((blk.header.flags & Marc::MARC_BLOCK_FLAG_CLOSED_LOOP) != 0u);
            std::vector<Marc::Point> chain = simplifyChainRdp(blk.points, simplifyTolMm);
            for (std::size_t i = 0; i + 1 < chain.size(); ++i) {
                appendStrataEdge(chain[i], chain[i + 1], zTop, zBot, wireRgba, topRgba, botRgba, flagsBits, outStrata);
            }
            if (closed && chain.size() >= 3) {
                appendStrataEdge(chain.back(), chain.front(), zTop, zBot, wireRgba, topRgba, botRgba, flagsBits, outStrata);
            }
        } else if (cat == Marc::GeometryCategory::Circle && !blk.circles.empty()) {
            foundExplicitContours = true;
            constexpr uint32_t kSegs = 16u;
            for (const Marc::CirclePrim& c : blk.circles) {
                if (c.radius <= 1e-4f) continue;
                Marc::Point prev{c.center.x + c.radius, c.center.y};
                for (uint32_t s = 1; s <= kSegs; ++s) {
                    const float ang = (2.0f * kPi * static_cast<float>(s)) / static_cast<float>(kSegs);
                    Marc::Point cur{c.center.x + c.radius * std::cos(ang),
                                    c.center.y + c.radius * std::sin(ang)};
                    appendStrataEdge(prev, cur, zTop, zBot, wireRgba, topRgba, botRgba, flagsBits, outStrata);
                    prev = cur;
                }
            }
        }
    }

    // Fallback for hatch-only layers: build a compact 24-bin Y-profile outer envelope per partId
    if (!foundExplicitContours) {
        struct PartBounds {
            float minY = (std::numeric_limits<float>::max)();
            float maxY = std::numeric_limits<float>::lowest();
            bool support = false;
            Marc::GeometryType gtype = Marc::GeometryType::CoreHatch;
        };
        std::unordered_map<uint32_t, PartBounds> boundsByPart;
        for (const Marc::ScanBlock& blk : layer.blocks) {
            if (blk.category() != Marc::GeometryCategory::Hatch || blk.lines.empty()) continue;
            auto& pb = boundsByPart[blk.header.partId];
            pb.gtype = blk.type();
            pb.support = isSupportBlock(blk);
            for (const Marc::Line& ln : blk.lines) {
                pb.minY = (std::min)(pb.minY, (std::min)(ln.a.y, ln.b.y));
                pb.maxY = (std::max)(pb.maxY, (std::max)(ln.a.y, ln.b.y));
            }
        }

        constexpr int kBins = 24;
        for (const auto& kv : boundsByPart) {
            const uint32_t pid = kv.first;
            const PartBounds& pb = kv.second;
            if (!(pb.maxY > pb.minY + 1e-4f)) continue;

            std::array<float, kBins> minX{};
            std::array<float, kBins> maxX{};
            std::array<float, kBins> sumY{};
            std::array<int, kBins> cnt{};
            minX.fill((std::numeric_limits<float>::max)());
            maxX.fill(std::numeric_limits<float>::lowest());

            const float invSpan = static_cast<float>(kBins) / (pb.maxY - pb.minY);
            auto addPt = [&](Marc::Point pt) {
                int bin = static_cast<int>((pt.y - pb.minY) * invSpan);
                bin = (std::max)(0, (std::min)(kBins - 1, bin));
                minX[bin] = (std::min)(minX[bin], pt.x);
                maxX[bin] = (std::max)(maxX[bin], pt.x);
                sumY[bin] += pt.y;
                cnt[bin] += 1;
            };

            for (const Marc::ScanBlock& blk : layer.blocks) {
                if (blk.header.partId != pid || blk.category() != Marc::GeometryCategory::Hatch) continue;
                for (const Marc::Line& ln : blk.lines) {
                    addPt(ln.a);
                    addPt(ln.b);
                }
            }

            std::vector<Marc::Point> rightSide;
            std::vector<Marc::Point> leftSide;
            rightSide.reserve(kBins);
            leftSide.reserve(kBins);
            for (int b = 0; b < kBins; ++b) {
                if (cnt[b] == 0) continue;
                const float yAvg = sumY[b] / static_cast<float>(cnt[b]);
                rightSide.emplace_back(maxX[b], yAvg);
                leftSide.emplace_back(minX[b], yAvg);
            }
            if (rightSide.size() < 2) continue;

            std::vector<Marc::Point> loop = rightSide;
            for (auto it = leftSide.rbegin(); it != leftSide.rend(); ++it) {
                loop.push_back(*it);
            }

            const auto dc = marc::thermalSegmentDarkColor(pb.gtype, Marc::GeometryCategory::Hatch);
            const uint32_t flagsBits = (1u << dc.bitIndex) | (pb.support ? (1u << SIM_SUPPORT_HIDE_BIT) : 0u);
            const uint32_t wireRgba = marc::packRgba(dc.r, dc.g, dc.b, 210u);
            const uint32_t topRgba = makeStrataMetallicColor(dc, pb.support, false);
            const uint32_t botRgba = makeStrataMetallicColor(dc, pb.support, true);

            for (std::size_t i = 0; i < loop.size(); ++i) {
                const Marc::Point& p0 = loop[i];
                const Marc::Point& p1 = loop[(i + 1) % loop.size()];
                appendStrataEdge(p0, p1, zTop, zBot, wireRgba, topRgba, botRgba, flagsBits, outStrata);
            }
        }
    }
}

bool SimLayerCompiler::compileLayer(const Marc::MarcV2Reader& reader,
                                    uint32_t layerIndex,
                                    const Marc::LayerV2& layer,
                                    CompiledLayerPlayback& outCompiled,
                                    const CompileOptions& opts,
                                    std::string& outError) {
    outCompiled = CompiledLayerPlayback{};
    outCompiled.layerIndex = layerIndex;
    outCompiled.layerNumber = layer.header.layerNumber;
    outCompiled.zHeightMm = layer.header.zHeight;
    outCompiled.layerThicknessMm = (layer.header.layerThickness > 1e-5f)
        ? layer.header.layerThickness
        : (reader.header().layerThickness > 1e-5f ? reader.header().layerThickness : opts.fallbackThicknessMm);

    const float z = outCompiled.zHeightMm;
    outCompiled.blocks.reserve(layer.blocks.size());
    outCompiled.segments.reserve(static_cast<std::size_t>(layer.header.totalPrimitives) * 2u + 16u);
    outCompiled.markVertices.reserve(static_cast<std::size_t>(layer.header.totalPrimitives) * 2u);
    outCompiled.jumpVertices.reserve(static_cast<std::size_t>(layer.header.totalPrimitives) * 2u);

    const uint32_t jumpRgba = marc::packRgba(100, 116, 139, 120); // Subtle slate-cyan jump line
    const uint32_t jumpFlagsBits = (1u << SIM_JUMP_SEGMENT_BIT);

    bool hasPrevPos = false;
    Marc::Point prevPos{0.0f, 0.0f};
    double cumTimeSec = 0.0;

    auto emitJumpIfNeeded = [&](Marc::Point target,
                                uint32_t blockIdx,
                                float jumpSpeedMmS,
                                float jumpDelayUs,
                                uint8_t segBit,
                                bool support) {
        if (!hasPrevPos) {
            prevPos = target;
            hasPrevPos = true;
            return;
        }
        const float dx = target.x - prevPos.x;
        const float dy = target.y - prevPos.y;
        const float distSq = dx * dx + dy * dy;
        if (distSq <= kMinJumpDistSqMm) {
            prevPos = target;
            return;
        }
        const float distMm = std::sqrt(distSq);
        const float vJump = (std::max)(jumpSpeedMmS, 1.0f);
        const float dt = (distMm / vJump) + ((std::max)(0.0f, jumpDelayUs) * 1e-6f);

        outCompiled.jumpVertices.push_back(SimLineVertex{
            prevPos.x, prevPos.y, z, jumpRgba,
            jumpFlagsBits | (support ? (1u << SIM_SUPPORT_HIDE_BIT) : 0u)});
        outCompiled.jumpVertices.push_back(SimLineVertex{
            target.x, target.y, z, jumpRgba,
            jumpFlagsBits | (support ? (1u << SIM_SUPPORT_HIDE_BIT) : 0u)});

        SimSegment seg{};
        seg.x0 = prevPos.x;
        seg.y0 = prevPos.y;
        seg.x1 = target.x;
        seg.y1 = target.y;
        seg.blockIdx = blockIdx;
        seg.markVertexEnd = static_cast<uint32_t>(outCompiled.markVertices.size());
        seg.jumpVertexEnd = static_cast<uint32_t>(outCompiled.jumpVertices.size());
        seg.startTimeSec = static_cast<float>(cumTimeSec);
        seg.durationSec = dt;
        seg.rgba = jumpRgba;
        seg.segmentBit = segBit;
        seg.flags = SIM_SEG_FLAG_JUMP | (support ? SIM_SEG_FLAG_SUPPORT : 0u);
        outCompiled.segments.push_back(seg);

        cumTimeSec += static_cast<double>(dt);
        outCompiled.totalJumpLengthMm += static_cast<double>(distMm);
        prevPos = target;
    };

    auto emitMarkEdge = [&](Marc::Point a,
                            Marc::Point b,
                            uint32_t blockIdx,
                            float scanSpeedMmS,
                            float delayUs,
                            uint32_t rgba,
                            uint8_t segBit,
                            bool support) {
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        const float distMm = std::sqrt(dx * dx + dy * dy);
        const float vScan = (std::max)(scanSpeedMmS, 1.0f);
        const float dt = (distMm / vScan) + ((std::max)(0.0f, delayUs) * 1e-6f);

        const uint32_t vFlags = (1u << segBit) | (support ? (1u << SIM_SUPPORT_HIDE_BIT) : 0u);
        outCompiled.markVertices.push_back(SimLineVertex{a.x, a.y, z, rgba, vFlags});
        outCompiled.markVertices.push_back(SimLineVertex{b.x, b.y, z, rgba, vFlags});

        SimSegment seg{};
        seg.x0 = a.x;
        seg.y0 = a.y;
        seg.x1 = b.x;
        seg.y1 = b.y;
        seg.blockIdx = blockIdx;
        seg.markVertexEnd = static_cast<uint32_t>(outCompiled.markVertices.size());
        seg.jumpVertexEnd = static_cast<uint32_t>(outCompiled.jumpVertices.size());
        seg.startTimeSec = static_cast<float>(cumTimeSec);
        seg.durationSec = (std::max)(dt, 1e-6f);
        seg.rgba = rgba;
        seg.segmentBit = segBit;
        seg.flags = (support ? SIM_SEG_FLAG_SUPPORT : 0u);
        outCompiled.segments.push_back(seg);

        if (segBit < 22u) {
            outCompiled.segmentVectorCounts[segBit] += 1u;
        }
        cumTimeSec += static_cast<double>(seg.durationSec);
        outCompiled.totalMarkLengthMm += static_cast<double>(distMm);
        prevPos = b;
        hasPrevPos = true;
    };

    for (std::size_t bi = 0; bi < layer.blocks.size(); ++bi) {
        const Marc::ScanBlock& blk = layer.blocks[bi];
        const Marc::LaserParamRecord* rec = reader.findParamById(blk.header.paramSetId);
        if (!rec) {
            outError = "Layer " + std::to_string(layerIndex) + " ScanBlock " +
                       std::to_string(blk.header.scanOrder) + " references missing paramSetId=" +
                       std::to_string(blk.header.paramSetId);
            return false;
        }

        const Marc::PartEntry* part = reader.findPartById(blk.header.partId);
        const Marc::GeometryType gtype = blk.type();
        const Marc::GeometryCategory cat = blk.category();
        const auto style = marc::thermalSegmentStyle(gtype, cat);
        const auto darkColor = marc::thermalSegmentDarkColor(gtype, cat);
        const bool support = isSupportBlock(blk);

        SimBlockMeta meta{};
        meta.scanOrder = blk.header.scanOrder;
        meta.partId = blk.header.partId;
        meta.partName = (blk.header.partId == 0u)
            ? std::string("Global")
            : (part ? safeFixedString(part->partName, sizeof(part->partName)) : std::string("Unknown Part"));
        meta.paramSetId = rec->paramSetId;
        meta.geometryType = gtype;
        meta.category = cat;
        meta.segmentLabel = style.label;
        meta.segmentColorHex = darkColor.hex;
        meta.segmentBit = darkColor.bitIndex;
        meta.isSupport = support;
        meta.laserMode = rec->laserMode;
        meta.laserPowerW = rec->laserPower;
        meta.scanSpeedMmS = (rec->laserSpeed > 0.0f) ? rec->laserSpeed : 500.0f;
        meta.jumpSpeedMmS = (rec->jumpSpeed > 0.0f) ? rec->jumpSpeed : 1000.0f;
        meta.focusMm = rec->laserFocus;
        meta.vedJPerMm3 = rec->volumetricEnergyDensity;
        if (meta.vedJPerMm3 <= 0.0f && rec->laserSpeed > 0.0f &&
            rec->hatchSpacing > 0.0f && outCompiled.layerThicknessMm > 0.0f) {
            meta.vedJPerMm3 = rec->laserPower /
                (rec->laserSpeed * rec->hatchSpacing * outCompiled.layerThicknessMm);
        }
        meta.firstSegmentIdx = static_cast<uint32_t>(outCompiled.segments.size());

        const uint32_t blockIdx = static_cast<uint32_t>(outCompiled.blocks.size());
        outCompiled.blocks.push_back(meta);

        const uint32_t segRgba = marc::packRgba(darkColor.r, darkColor.g, darkColor.b, darkColor.a);

        switch (cat) {
            case Marc::GeometryCategory::Hatch: {
                for (const Marc::Line& ln : blk.lines) {
                    emitJumpIfNeeded(ln.a, blockIdx, meta.jumpSpeedMmS, rec->jumpDelay, darkColor.bitIndex, support);
                    emitMarkEdge(ln.a, ln.b, blockIdx, meta.scanSpeedMmS, rec->markDelay, segRgba, darkColor.bitIndex, support);
                }
                break;
            }
            case Marc::GeometryCategory::Polyline:
            case Marc::GeometryCategory::Polygon: {
                if (blk.points.size() >= 2) {
                    emitJumpIfNeeded(blk.points.front(), blockIdx, meta.jumpSpeedMmS, rec->jumpDelay, darkColor.bitIndex, support);
                    for (std::size_t pi = 0; pi + 1 < blk.points.size(); ++pi) {
                        const float delayUs = (pi + 2 == blk.points.size() && cat == Marc::GeometryCategory::Polyline)
                            ? rec->markDelay
                            : rec->polygonDelay;
                        emitMarkEdge(blk.points[pi], blk.points[pi + 1], blockIdx,
                                     meta.scanSpeedMmS, delayUs, segRgba, darkColor.bitIndex, support);
                    }
                    const bool closed = (cat == Marc::GeometryCategory::Polygon) ||
                                        ((blk.header.flags & Marc::MARC_BLOCK_FLAG_CLOSED_LOOP) != 0u);
                    if (closed && blk.points.size() >= 3) {
                        emitMarkEdge(blk.points.back(), blk.points.front(), blockIdx,
                                     meta.scanSpeedMmS, rec->markDelay, segRgba, darkColor.bitIndex, support);
                    }
                }
                break;
            }
            case Marc::GeometryCategory::Point: {
                const float ptExposureSec =
                    (static_cast<float>(rec->pointExposureTime) + static_cast<float>(rec->pointDelay)) * 1e-6f;
                const float dtPt = (std::max)(ptExposureSec, 50e-6f);
                const uint32_t vFlags = (1u << darkColor.bitIndex) | (support ? (1u << SIM_SUPPORT_HIDE_BIT) : 0u);
                constexpr float kCrossHalf = 0.08f;
                for (const Marc::Point& pt : blk.points) {
                    emitJumpIfNeeded(pt, blockIdx, meta.jumpSpeedMmS, rec->jumpDelay, darkColor.bitIndex, support);
                    // Small crisp cross tick in markVertices so pulsed points remain visible on the layer
                    outCompiled.markVertices.push_back(SimLineVertex{pt.x - kCrossHalf, pt.y, z, segRgba, vFlags});
                    outCompiled.markVertices.push_back(SimLineVertex{pt.x + kCrossHalf, pt.y, z, segRgba, vFlags});
                    outCompiled.markVertices.push_back(SimLineVertex{pt.x, pt.y - kCrossHalf, z, segRgba, vFlags});
                    outCompiled.markVertices.push_back(SimLineVertex{pt.x, pt.y + kCrossHalf, z, segRgba, vFlags});

                    SimSegment seg{};
                    seg.x0 = pt.x;
                    seg.y0 = pt.y;
                    seg.x1 = pt.x;
                    seg.y1 = pt.y;
                    seg.blockIdx = blockIdx;
                    seg.markVertexEnd = static_cast<uint32_t>(outCompiled.markVertices.size());
                    seg.jumpVertexEnd = static_cast<uint32_t>(outCompiled.jumpVertices.size());
                    seg.startTimeSec = static_cast<float>(cumTimeSec);
                    seg.durationSec = dtPt;
                    seg.rgba = segRgba;
                    seg.segmentBit = darkColor.bitIndex;
                    seg.flags = SIM_SEG_FLAG_POINT | (support ? SIM_SEG_FLAG_SUPPORT : 0u);
                    outCompiled.segments.push_back(seg);

                    if (darkColor.bitIndex < 22u) {
                        outCompiled.segmentVectorCounts[darkColor.bitIndex] += 1u;
                    }
                    cumTimeSec += static_cast<double>(dtPt);
                    prevPos = pt;
                    hasPrevPos = true;
                }
                break;
            }
            case Marc::GeometryCategory::Circle: {
                const uint32_t nSeg = (std::max)(8u, opts.circleTessSegments);
                for (const Marc::CirclePrim& c : blk.circles) {
                    if (c.radius <= 1e-5f) continue;
                    Marc::Point firstPt{c.center.x + c.radius, c.center.y};
                    emitJumpIfNeeded(firstPt, blockIdx, meta.jumpSpeedMmS, rec->jumpDelay, darkColor.bitIndex, support);
                    Marc::Point cur = firstPt;
                    for (uint32_t s = 1; s <= nSeg; ++s) {
                        const float ang = (2.0f * kPi * static_cast<float>(s)) / static_cast<float>(nSeg);
                        Marc::Point nxt{c.center.x + c.radius * std::cos(ang),
                                        c.center.y + c.radius * std::sin(ang)};
                        const float delayUs = (s == nSeg) ? rec->markDelay : rec->polygonDelay;
                        emitMarkEdge(cur, nxt, blockIdx, meta.scanSpeedMmS, delayUs, segRgba, darkColor.bitIndex, support);
                        cur = nxt;
                    }
                }
                break;
            }
            default:
                break;
        }

        outCompiled.blocks.back().segmentCount =
            static_cast<uint32_t>(outCompiled.segments.size()) - outCompiled.blocks.back().firstSegmentIdx;
    }

    outCompiled.totalDurationSec = static_cast<float>(cumTimeSec);
    extractTier1StrataOnly(layerIndex, layer, outCompiled.tier1Strata,
                           opts.perimeterSimplifyTolMm, outCompiled.layerThicknessMm);
    return true;
}

} // namespace sim
