// =============================================================================
// [LEGACY DEAD CODE - COMMENTED OUT & PRESERVED]
// Superseded by the Modern C++ Slic3r::ScanPattern strategy engine
// (IScanStrategy / ScanStrategyFactory / LayerRegion::make_hatches).
// =============================================================================
#if 0
#include "slmHatches.hpp"
namespace Marc {
slmHatches::slmHatches(PrintObject* printObject, float infillDensity)
    : printObject(printObject), infillDensity(infillDensity) {}
float slmHatches::calculateHatchSpacing(float infillDensity) const {
    return 1.0f / sqrtf(infillDensity);
}
void slmHatches::generateHatches() {
    generateInfillHatches();
    generatePerimeterHatches();
}
void slmHatches::generateInfillHatches() {}
void slmHatches::generatePerimeterHatches() {}
std::vector<Polygon> slmHatches::generateHatchPathsForPolygon(const Polygon&, float) {
    return {};
}
void slmHatches::fill_hatches() {}
}
#endif
