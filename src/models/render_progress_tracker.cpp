#include "render_progress_tracker.h"

#include <algorithm>
#include <cmath>

namespace purrmo {

RenderProgressTracker::RenderProgressTracker(qint64 trimStartMs, qint64 trimEndMs, bool includeAudioStage)
    : m_startUs(trimStartMs * 1000LL),
      m_trimDurationUs(std::max<qint64>(300, trimEndMs - trimStartMs) * 1000LL),
      m_videoStageEndFraction(includeAudioStage ? 0.90f : 0.97f) {}

RenderProgressTracker::ProgressUpdate RenderProgressTracker::onVideoFrame(
    qint64 ptsUs,
    int sourceFramesProcessed,
    int estimatedSourceFrames,
    qint64 elapsedMs) {
    float rawTimeRatio = 0.0f;
    if (ptsUs > m_startUs) {
        rawTimeRatio = std::clamp(
            static_cast<float>(static_cast<double>(ptsUs - m_startUs) / static_cast<double>(m_trimDurationUs)),
            0.0f,
            1.0f);
    } else if (sourceFramesProcessed <= 1) {
        rawTimeRatio = 0.0f;
    } else {
        const int safeEst = std::max(2, estimatedSourceFrames);
        rawTimeRatio = std::clamp(static_cast<float>(sourceFramesProcessed - 1) / static_cast<float>(safeEst), 0.0f, 0.99f);
    }

    const float targetFraction = std::clamp(rawTimeRatio * m_videoStageEndFraction, 0.0f, m_videoStageEndFraction);
    m_highestFraction = std::max(m_highestFraction, targetFraction);

    const qint64 etaMs = computeSmoothedEtaMs(m_highestFraction, elapsedMs, sourceFramesProcessed >= 3);
    return {m_highestFraction, etaMs};
}

RenderProgressTracker::ProgressUpdate RenderProgressTracker::onAudioStage(float audioRatio, qint64 elapsedMs) {
    const float clamped = std::clamp(audioRatio, 0.0f, 1.0f);
    const float span = std::max(0.01f, kAudioStageEndFraction - m_videoStageEndFraction);
    const float targetFraction = std::clamp(
        m_videoStageEndFraction + clamped * span,
        m_videoStageEndFraction,
        kAudioStageEndFraction);
    m_highestFraction = std::max(m_highestFraction, targetFraction);

    const qint64 etaMs = computeSmoothedEtaMs(m_highestFraction, elapsedMs, true);
    return {m_highestFraction, etaMs};
}

RenderProgressTracker::ProgressUpdate RenderProgressTracker::onFinalizing(qint64 elapsedMs) {
    m_highestFraction = std::max(m_highestFraction, 0.98f);
    const qint64 etaMs = computeSmoothedEtaMs(m_highestFraction, elapsedMs, true);
    return {m_highestFraction, etaMs};
}

RenderProgressTracker::ProgressUpdate RenderProgressTracker::onCompleted() {
    m_highestFraction = 1.0f;
    return {1.0f, -1};
}

qint64 RenderProgressTracker::computeSmoothedEtaMs(float fraction, qint64 elapsedMs, bool allowEstimate) {
    if (!allowEstimate || fraction < kMinFractionForEta || elapsedMs < kMinElapsedMsForEta) {
        return -1;
    }
    if (fraction >= 0.995f) return -1;

    const double rawRemaining = std::clamp(
        static_cast<double>(elapsedMs) * (1.0 - static_cast<double>(fraction)) / static_cast<double>(fraction),
        0.0,
        static_cast<double>(kMaxEtaMs));

    if (!m_hasSmoothedEta) {
        m_smoothedRemainingMs = rawRemaining;
        m_hasSmoothedEta = true;
    } else {
        m_smoothedRemainingMs = (1.0 - kEtaEmaAlpha) * m_smoothedRemainingMs + kEtaEmaAlpha * rawRemaining;
    }
    return std::max<qint64>(0, std::llround(m_smoothedRemainingMs));
}

QString RenderProgressTracker::formatEtaShort(qint64 remainingMs) {
    if (remainingMs < 0) return {};
    if (remainingMs < 1'000) return QStringLiteral("<1s left");
    const qint64 totalSeconds = (remainingMs + 500) / 1'000;
    if (totalSeconds >= 60) {
        const qint64 mins = totalSeconds / 60;
        const qint64 secs = totalSeconds % 60;
        return QStringLiteral("~%1m %2s left")
            .arg(mins)
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("~%1s left").arg(totalSeconds);
}

} // namespace purrmo
