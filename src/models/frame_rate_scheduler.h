#pragma once

#include "purrmo_types.h"
#include <optional>
#include <vector>

namespace purrmo {

struct ScheduledFrame {
    float t = 0.0f;
    qint64 presentationTimeUs = 0;
};

class FrameRateScheduler {
public:
    FrameRateScheduler(float speedFactor, int targetFps);

    ScheduledFrame onFirstSourceFrame(qint64 srcPtsUs);
    std::vector<ScheduledFrame> onNextSourceFrame(qint64 currSrcPtsUs);

    qint64 totalScheduledDurationUs() const { return m_prevOutUs; }

    static bool requiresOpticalFlow(const std::vector<ScheduledFrame> &frames);

    static int resolveSafeOutputFps(
        int sourceFps,
        TargetFpsPreset preset,
        int maxHardwareFps,
        int customFps = 144);

    static std::optional<qint64> shiftPassthroughAudioPtsUs(
        qint64 sampleTimeUs,
        qint64 videoOriginPtsUs,
        qint64 maxVideoDurationUs,
        qint64 lastWrittenAudioPtsUs);

    static int resolveStretchedAudioOutFrames(
        int inPcmFrames,
        int sampleRate,
        float speedFactor,
        qint64 actualVideoDurationUs);

private:
    static constexpr qint64 kMinSrcDeltaUs = 1'000;
    static constexpr qint64 kMaxSrcDeltaUs = 2'000'000;
    static constexpr qint64 kAudioLeadToleranceUs = 5'000;
    static constexpr qint64 kAudioTailToleranceUs = 20'000;

    double m_safeSpeed;
    qint64 m_safeFps;
    bool m_hasFirstFrame = false;
    qint64 m_prevSrcPtsUs = 0;
    qint64 m_prevOutUs = 0;
    qint64 m_nextOutputFrameIndex = 0;
};

} // namespace purrmo
