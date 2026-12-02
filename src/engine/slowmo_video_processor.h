#pragma once

#include "models/purrmo_types.h"
#include <atomic>
#include <functional>

namespace purrmo {

struct ProcessVideoRequest {
    QString inputPath;
    QString outputFilePath;
    QString thumbnailFilePath;
    QString tempDir;
    qint64 trimStartMs = 0;
    qint64 trimEndMs = 0;
    SpeedPreset speedPreset = SpeedPreset::Quarter;
    SmoothnessPreset smoothnessPreset = SmoothnessPreset::Balanced;
    OutputQualityPreset outputQuality = OutputQualityPreset::Original;
    TargetFpsPreset targetFpsPreset = TargetFpsPreset::MatchSource;
    int customFps = 144;
    bool muteAudio = true;
};

class SlowMoVideoProcessor {
public:
    static RenderResult processVideo(
        const ProcessVideoRequest &request,
        std::atomic<bool> &isCancelled,
        const std::function<void(const RenderProgress &)> &onProgress,
        QString *outError = nullptr);
};

} // namespace purrmo
