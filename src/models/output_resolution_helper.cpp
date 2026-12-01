#include "output_resolution_helper.h"

#include <algorithm>
#include <cmath>

namespace purrmo {

int OutputResolutionHelper::alignDownOrNearest(int value, int alignment, int maxAllowed) {
    const int nearest = ((value + alignment / 2) / alignment) * alignment;
    if (nearest <= maxAllowed) {
        return nearest;
    }
    return (value / alignment) * alignment;
}

std::pair<int, int> OutputResolutionHelper::resolveWorkingDimensions(
    int rawWidth,
    int rawHeight,
    OutputQualityPreset preset,
    int alignment,
    int maxHardwareLongSide) {
    const int safeRawW = std::max(64, rawWidth);
    const int safeRawH = std::max(64, rawHeight);
    int safeAlign = std::max(2, alignment);
    if (safeAlign % 2 != 0) safeAlign += 1;

    const int presetCap = outputQualityInfo(preset).maxLongSide > 0
                              ? outputQualityInfo(preset).maxLongSide
                              : std::numeric_limits<int>::max();
    const int effectiveCap = std::min(presetCap, maxHardwareLongSide);
    const int rawLongSide = std::max(safeRawW, safeRawH);
    const float scale = (rawLongSide > effectiveCap)
                            ? static_cast<float>(effectiveCap) / static_cast<float>(rawLongSide)
                            : 1.0f;

    const int w = std::max(64, alignDownOrNearest(static_cast<int>(std::lround(safeRawW * scale)), safeAlign, effectiveCap));
    const int h = std::max(64, alignDownOrNearest(static_cast<int>(std::lround(safeRawH * scale)), safeAlign, effectiveCap));
    return {w, h};
}

std::pair<int, int> OutputResolutionHelper::resolveDisplayDimensions(
    int rawWidth,
    int rawHeight,
    int rotation,
    OutputQualityPreset preset) {
    auto [workW, workH] = resolveWorkingDimensions(rawWidth, rawHeight, preset, 2);
    const int normRot = ((rotation % 360) + 360) % 360;
    if (normRot == 90 || normRot == 270) {
        return {workH, workW};
    }
    return {workW, workH};
}

int OutputResolutionHelper::resolveTargetBitRate(
    int width,
    int height,
    int fps,
    OutputQualityPreset preset,
    int sourceBitRate) {
    const int safeFps = std::clamp(fps, 15, 240);
    const auto info = outputQualityInfo(preset);
    const qint64 computed = std::llround(
        static_cast<double>(width) * static_cast<double>(height) *
        static_cast<double>(safeFps) * info.bitsPerPixelFactor);

    qint64 target = computed;
    if (preset == OutputQualityPreset::Original && sourceBitRate > 0) {
        target = std::max<qint64>(computed, (static_cast<qint64>(sourceBitRate) * 115LL) / 100LL);
    }

    return static_cast<int>(std::clamp<qint64>(target, info.minBitRate, info.maxBitRate));
}

} // namespace purrmo
