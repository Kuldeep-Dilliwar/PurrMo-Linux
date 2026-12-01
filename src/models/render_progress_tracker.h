#pragma once

#include <QString>
#include <QtGlobal>

namespace purrmo {

class RenderProgressTracker {
public:
    struct ProgressUpdate {
        float fraction = 0.0f;
        qint64 estimatedRemainingMs = -1; // < 0 means unavailable
    };

    RenderProgressTracker(qint64 trimStartMs, qint64 trimEndMs, bool includeAudioStage);

    float videoStageEndFraction() const { return m_videoStageEndFraction; }
    float audioStageEndFraction() const { return kAudioStageEndFraction; }

    ProgressUpdate onVideoFrame(
        qint64 ptsUs,
        int sourceFramesProcessed,
        int estimatedSourceFrames,
        qint64 elapsedMs);

    ProgressUpdate onAudioStage(float audioRatio, qint64 elapsedMs);
    ProgressUpdate onFinalizing(qint64 elapsedMs);
    ProgressUpdate onCompleted();

    static QString formatEtaShort(qint64 remainingMs);

private:
    static constexpr float kAudioStageEndFraction = 0.98f;
    static constexpr float kMinFractionForEta = 0.025f;
    static constexpr qint64 kMinElapsedMsForEta = 500;
    static constexpr double kEtaEmaAlpha = 0.25;
    static constexpr qint64 kMaxEtaMs = 60LL * 60LL * 1000LL;

    qint64 computeSmoothedEtaMs(float fraction, qint64 elapsedMs, bool allowEstimate);

    qint64 m_startUs;
    qint64 m_trimDurationUs;
    float m_videoStageEndFraction;
    float m_highestFraction = 0.0f;
    bool m_hasSmoothedEta = false;
    double m_smoothedRemainingMs = 0.0;
};

} // namespace purrmo
