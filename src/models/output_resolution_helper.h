#pragma once

#include "purrmo_types.h"
#include <limits>
#include <utility>

namespace purrmo {

class OutputResolutionHelper {
public:
    static std::pair<int, int> resolveWorkingDimensions(
        int rawWidth,
        int rawHeight,
        OutputQualityPreset preset,
        int alignment = 2,
        int maxHardwareLongSide = std::numeric_limits<int>::max());

    static std::pair<int, int> resolveDisplayDimensions(
        int rawWidth,
        int rawHeight,
        int rotation,
        OutputQualityPreset preset);

    static int resolveTargetBitRate(
        int width,
        int height,
        int fps,
        OutputQualityPreset preset,
        int sourceBitRate = 0);

private:
    static int alignDownOrNearest(int value, int alignment, int maxAllowed);
};

} // namespace purrmo
