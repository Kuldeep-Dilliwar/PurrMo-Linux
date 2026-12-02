#pragma once

#include <QString>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace purrmo {

enum class SpeedPreset {
    NormalBoost = 0, // 1.0x FPS Boost
    Half = 1,        // 0.5x (2x slower)
    Quarter = 2,     // 0.25x (4x slower)
    Eighth = 3       // 0.125x (8x slower)
};

struct SpeedPresetInfo {
    SpeedPreset preset;
    float factor;
    QString label;
    QString multiplierText;
    int intermediateFrames;
    bool isFpsBoostOnly;
};

inline SpeedPresetInfo speedPresetInfo(SpeedPreset preset) {
    switch (preset) {
    case SpeedPreset::NormalBoost:
        return {preset, 1.0f, QStringLiteral("1x"), QStringLiteral("FPS Boost"), 0, true};
    case SpeedPreset::Half:
        return {preset, 0.5f, QStringLiteral("0.5x"), QStringLiteral("2\u00D7 slower"), 1, false};
    case SpeedPreset::Quarter:
        return {preset, 0.25f, QStringLiteral("0.25x"), QStringLiteral("4\u00D7 slower"), 3, false};
    case SpeedPreset::Eighth:
        return {preset, 0.125f, QStringLiteral("0.125x"), QStringLiteral("8\u00D7 slower"), 7, false};
    }
    return {SpeedPreset::Quarter, 0.25f, QStringLiteral("0.25x"), QStringLiteral("4\u00D7 slower"), 3, false};
}

inline SpeedPreset speedPresetFromFactor(float factor) {
    const SpeedPreset all[] = {
        SpeedPreset::NormalBoost,
        SpeedPreset::Half,
        SpeedPreset::Quarter,
        SpeedPreset::Eighth,
    };
    SpeedPreset best = SpeedPreset::Quarter;
    float bestDiff = 1e9f;
    for (SpeedPreset p : all) {
        float diff = std::abs(speedPresetInfo(p).factor - factor);
        if (diff < bestDiff) {
            bestDiff = diff;
            best = p;
        }
    }
    return best;
}

inline QString badgeLabelForClip(float speedFactor, int fps) {
    auto info = speedPresetInfo(speedPresetFromFactor(speedFactor));
    if (info.isFpsBoostOnly) {
        return QStringLiteral("%1fps").arg(fps);
    }
    return info.label;
}

enum class TargetFpsPreset {
    MatchSource = 0,
    Fps60 = 1,
    Fps120 = 2,
    Fps240 = 3,
    Custom = 4
};

struct TargetFpsInfo {
    TargetFpsPreset preset;
    int targetFps; // <= 0 means match source
    QString displayName;
    QString cuteHint;
};

inline TargetFpsInfo targetFpsInfo(TargetFpsPreset preset) {
    switch (preset) {
    case TargetFpsPreset::MatchSource:
        return {preset, 0, QStringLiteral("Match"), QStringLiteral("Native FPS")};
    case TargetFpsPreset::Fps60:
        return {preset, 60, QStringLiteral("60 fps"), QStringLiteral("Silky")};
    case TargetFpsPreset::Fps120:
        return {preset, 120, QStringLiteral("120 fps"), QStringLiteral("Purr")};
    case TargetFpsPreset::Fps240:
        return {preset, 240, QStringLiteral("240 fps"), QStringLiteral("Zoomies")};
    case TargetFpsPreset::Custom:
        return {preset, 144, QStringLiteral("Custom"), QStringLiteral("Any FPS")};
    }
    return {TargetFpsPreset::MatchSource, 0, QStringLiteral("Match"), QStringLiteral("Native FPS")};
}

inline int resolveTargetFps(
    TargetFpsPreset preset,
    int sourceFps,
    int maxHardwareFps = 360,
    int customFps = 144) {
    const int safeSource = std::clamp(sourceFps, 15, 360);
    const int safeCap = std::clamp(maxHardwareFps, 24, 360);
    int desired = safeSource;
    if (preset == TargetFpsPreset::Custom) {
        desired = std::clamp(customFps, 15, 360);
    } else if (preset != TargetFpsPreset::MatchSource) {
        desired = targetFpsInfo(preset).targetFps;
    }
    return std::clamp(desired, 15, safeCap);
}

enum class SmoothnessPreset {
    Fast = 0,
    Balanced = 1,
    Silky = 2
};

struct SmoothnessInfo {
    SmoothnessPreset preset;
    QString displayName;
    int maxFlowDimension;
    int pyramidLevels;
    int patchRadius;
    int iterationsPerLevel;
    int smoothingPasses;
};

inline SmoothnessInfo smoothnessInfo(SmoothnessPreset preset) {
    switch (preset) {
    case SmoothnessPreset::Fast:
        return {preset, QStringLiteral("Fast"), 288, 4, 3, 2, 1};
    case SmoothnessPreset::Balanced:
        return {preset, QStringLiteral("Balanced"), 416, 4, 4, 3, 2};
    case SmoothnessPreset::Silky:
        return {preset, QStringLiteral("Silky"), 576, 5, 4, 4, 3};
    }
    return {SmoothnessPreset::Balanced, QStringLiteral("Balanced"), 416, 4, 4, 3, 2};
}

enum class OutputQualityPreset {
    Compact = 0,
    FullHd = 1,
    Original = 2
};

struct OutputQualityInfo {
    OutputQualityPreset preset;
    QString displayName;
    QString shortHint;
    int maxLongSide; // 0 means unlimited
    double bitsPerPixelFactor;
    int minBitRate;
    int maxBitRate;
};

inline OutputQualityInfo outputQualityInfo(OutputQualityPreset preset) {
    switch (preset) {
    case OutputQualityPreset::Compact:
        return {preset, QStringLiteral("Compact"), QStringLiteral("720p \u00B7 Light"), 720, 0.17, 2'000'000, 8'000'000};
    case OutputQualityPreset::FullHd:
        return {preset, QStringLiteral("Full HD"), QStringLiteral("Up to 1080p"), 1920, 0.24, 4'000'000, 20'000'000};
    case OutputQualityPreset::Original:
        return {preset, QStringLiteral("Original"), QStringLiteral("Native Res"), 0, 0.30, 5'000'000, 80'000'000};
    }
    return {OutputQualityPreset::Original, QStringLiteral("Original"), QStringLiteral("Native Res"), 0, 0.30, 5'000'000, 80'000'000};
}

enum class AccelerationMode {
    Hardware = 0,
    Software = 1
};

enum class ResolutionTier {
    Hd720 = 0,
    Fhd1080 = 1,
    Uhd4k = 2
};

struct ResolutionFpsCapability {
    ResolutionTier tier = ResolutionTier::Hd720;
    QString label;
    QString shortLabel;
    int width = 1280;
    int height = 720;
    bool isSupported = true;
    int maxFps = 240;
};

enum class PreviewDecoderMode {
    ActivePlayback = 0,
    ReleasedForRenderModal = 1,
    ReleasedPausedUntilTap = 2
};

inline PreviewDecoderMode resolvePreviewDecoderMode(
    bool isRendering,
    bool isRenderDialogMinimized,
    bool userRequestedPlayDuringRender) {
    if (!isRendering) return PreviewDecoderMode::ActivePlayback;
    if (!isRenderDialogMinimized) return PreviewDecoderMode::ReleasedForRenderModal;
    return userRequestedPlayDuringRender
               ? PreviewDecoderMode::ActivePlayback
               : PreviewDecoderMode::ReleasedPausedUntilTap;
}

inline bool shouldReleasePreviewDecoder(PreviewDecoderMode mode) {
    return mode != PreviewDecoderMode::ActivePlayback;
}

struct VideoMetadata {
    QString filePath;
    QString displayName;
    qint64 durationMs = 0;
    int width = 0;
    int height = 0;
    int rotation = 0;
    int fps = 30;
    bool hasAudio = false;
    int audioTrackCount = 0;
    int subtitleTrackCount = 0;
    QStringList filmstripThumbPaths;

    int displayWidth() const { return (rotation == 90 || rotation == 270) ? height : width; }
    int displayHeight() const { return (rotation == 90 || rotation == 270) ? width : height; }
    bool isValid() const { return !filePath.isEmpty() && width > 0 && height > 0; }
};

struct RenderProgress {
    float fraction = 0.0f;
    int currentSourceFrame = 0;
    int estimatedSourceFrames = 0;
    int generatedOutputFrames = 0;
    QString stageLabel;
    float currentFps = 0.0f;
    qint64 elapsedMs = 0;
    qint64 estimatedRemainingMs = -1; // < 0 means null / unavailable
};

struct RenderResult {
    QString outputFilePath;
    QString thumbnailPath;
    int outputWidth = 0;
    int outputHeight = 0;
    int fps = 30;
    int requestedFps = 30;
    qint64 originalTrimDurationMs = 0;
    qint64 outputDurationMs = 0;
    int totalOutputFrames = 0;
    qint64 renderElapsedMs = 0;
    float averageRenderFps = 0.0f;

    bool wasFpsHardwareCapped() const { return requestedFps > fps; }
};

struct SlowMoClip {
    qint64 id = 0;
    QString title;
    QString filePath;
    QString thumbnailPath;
    float speedFactor = 0.25f;
    QString qualityPreset;
    qint64 originalDurationMs = 0;
    qint64 outputDurationMs = 0;
    int width = 0;
    int height = 0;
    int fps = 30;
    bool savedToGallery = false;
    qint64 createdAtMs = 0;
};

struct QueuedRenderJob {
    qint64 jobId = 0;
    QString inputPath;
    QString displayName;
    qint64 trimStartMs = 0;
    qint64 trimEndMs = 0;
    SpeedPreset speedPreset = SpeedPreset::Quarter;
    SmoothnessPreset smoothnessPreset = SmoothnessPreset::Balanced;
    OutputQualityPreset outputQuality = OutputQualityPreset::Original;
    TargetFpsPreset targetFpsPreset = TargetFpsPreset::MatchSource;
    int customFps = 144;
    bool muteAudio = true;
    QString previewThumbPath;

    qint64 trimmedDurationMs() const { return std::max<qint64>(0, trimEndMs - trimStartMs); }
    qint64 projectedOutputDurationMs() const {
        const float factor = speedPresetInfo(speedPreset).factor;
        return static_cast<qint64>(static_cast<double>(trimmedDurationMs()) / static_cast<double>(factor));
    }
};

} // namespace purrmo
