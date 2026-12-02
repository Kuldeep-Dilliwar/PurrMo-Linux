#include "frame_rate_scheduler.h"

#include <algorithm>
#include <cmath>

namespace purrmo {

FrameRateScheduler::FrameRateScheduler(float speedFactor, int targetFps)
    : m_safeSpeed(std::clamp(static_cast<double>(speedFactor), 0.125, 1.0)),
      m_safeFps(std::clamp<qint64>(targetFps, 15, 360)) {}

ScheduledFrame FrameRateScheduler::onFirstSourceFrame(qint64 srcPtsUs) {
    m_hasFirstFrame = true;
    m_prevSrcPtsUs = srcPtsUs;
    m_prevOutUs = 0;
    m_nextOutputFrameIndex = 1;
    return ScheduledFrame{0.0f, 0};
}

std::vector<ScheduledFrame> FrameRateScheduler::onNextSourceFrame(qint64 currSrcPtsUs) {
    if (!m_hasFirstFrame) {
        return {onFirstSourceFrame(currSrcPtsUs)};
    }

    const qint64 srcDeltaUs = std::clamp<qint64>(
        currSrcPtsUs - m_prevSrcPtsUs, kMinSrcDeltaUs, kMaxSrcDeltaUs);
    const qint64 outDeltaUs = std::max<qint64>(1, std::llround(static_cast<double>(srcDeltaUs) / m_safeSpeed));
    const qint64 currOutUs = m_prevOutUs + outDeltaUs;

    std::vector<ScheduledFrame> frames;
    frames.reserve(16);
    while (true) {
        const qint64 nextOutUs = (m_nextOutputFrameIndex * 1'000'000LL) / m_safeFps;
        if (nextOutUs > currOutUs) break;
        const float t = std::clamp(
            static_cast<float>(static_cast<double>(nextOutUs - m_prevOutUs) / static_cast<double>(outDeltaUs)),
            0.0f,
            1.0f);
        frames.push_back(ScheduledFrame{t, nextOutUs});
        m_nextOutputFrameIndex++;
    }

    m_prevSrcPtsUs = currSrcPtsUs;
    m_prevOutUs = currOutUs;
    return frames;
}

bool FrameRateScheduler::requiresOpticalFlow(const std::vector<ScheduledFrame> &frames) {
    return std::any_of(frames.begin(), frames.end(), [](const ScheduledFrame &f) {
        return f.t > 0.002f && f.t < 0.998f;
    });
}

int FrameRateScheduler::resolveSafeOutputFps(
    int sourceFps,
    TargetFpsPreset preset,
    int maxHardwareFps,
    int customFps) {
    const int safeCap = std::clamp(maxHardwareFps, 24, 360);
    const int desired = resolveTargetFps(preset, sourceFps, safeCap, customFps);
    return std::clamp(desired, 15, safeCap);
}

std::optional<qint64> FrameRateScheduler::shiftPassthroughAudioPtsUs(
    qint64 sampleTimeUs,
    qint64 videoOriginPtsUs,
    qint64 maxVideoDurationUs,
    qint64 lastWrittenAudioPtsUs) {
    const qint64 relativeUs = sampleTimeUs - videoOriginPtsUs;
    if (relativeUs < -kAudioLeadToleranceUs) return std::nullopt;
    if (maxVideoDurationUs > 0 && relativeUs > maxVideoDurationUs + kAudioTailToleranceUs) {
        return std::nullopt;
    }
    const qint64 basePts = std::max<qint64>(0, relativeUs);
    if (lastWrittenAudioPtsUs >= 0 && basePts <= lastWrittenAudioPtsUs) {
        return lastWrittenAudioPtsUs + 1;
    }
    return basePts;
}

int FrameRateScheduler::resolveStretchedAudioOutFrames(
    int inPcmFrames,
    int sampleRate,
    float speedFactor,
    qint64 actualVideoDurationUs) {
    const qint64 safeInFrames = std::max(1, inPcmFrames);
    const double stretchRatio = std::clamp(1.0 / std::clamp(static_cast<double>(speedFactor), 0.125, 1.0), 1.0, 8.0);
    const qint64 naturalOutFrames = std::max<qint64>(1, std::llround(static_cast<double>(safeInFrames) * stretchRatio));
    if (actualVideoDurationUs <= 0 || sampleRate <= 0) {
        return static_cast<int>(naturalOutFrames);
    }
    const qint64 targetFromVideo = std::max<qint64>(
        1,
        std::llround((static_cast<double>(actualVideoDurationUs) / 1'000'000.0) * static_cast<double>(sampleRate)));
    const qint64 minReasonable = std::max<qint64>(1, (naturalOutFrames * 50LL) / 100LL);
    const qint64 maxReasonable = std::max<qint64>(1, (naturalOutFrames * 150LL) / 100LL);
    return static_cast<int>(std::clamp(targetFromVideo, minReasonable, maxReasonable));
}

} // namespace purrmo
