#pragma once

#include "models/purrmo_types.h"
#include <QMutex>
#include <QObject>
#include <atomic>
#include <optional>
#include <thread>
#include <vector>

namespace purrmo {

class ClipRepository;

struct RenderJobRequest {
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
};

struct EnqueueOutcome {
    qint64 jobId = 0;
    bool startedImmediately = false;
    int queuePosition = 0;
};

struct RenderQueueSnapshot {
    std::optional<QueuedRenderJob> activeJob;
    std::optional<RenderProgress> activeProgress;
    std::vector<QueuedRenderJob> queuedJobs;
    std::vector<SlowMoClip> completedInBatch;
    int batchTotalCount = 0;

    bool isActive() const { return activeJob.has_value(); }
    int pendingCount() const { return static_cast<int>(queuedJobs.size()); }
    int totalRemainingCount() const { return (activeJob.has_value() ? 1 : 0) + pendingCount(); }
    int currentBatchIndex() const {
        if (activeJob.has_value()) {
            return std::min<int>(static_cast<int>(completedInBatch.size()) + 1, std::max(1, batchTotalCount));
        }
        return static_cast<int>(completedInBatch.size());
    }
};

enum class RenderLifecyclePhase {
    Idle = 0,
    Rendering = 1,
    Completed = 2,
    Error = 3
};

struct ControllerRenderState {
    RenderLifecyclePhase phase = RenderLifecyclePhase::Idle;
    RenderProgress progress;
    SlowMoClip completedClip;
    int requestedFps = 30;
    qint64 renderElapsedMs = 0;
    float averageRenderFps = 0.0f;
    QString errorMessage;

    bool wasFpsHardwareCapped() const {
        return phase == RenderLifecyclePhase::Completed && requestedFps > completedClip.fps;
    }
};

class RenderController : public QObject {
    Q_OBJECT
public:
    explicit RenderController(ClipRepository *repository, QObject *parent = nullptr);
    ~RenderController() override;

    EnqueueOutcome enqueueRender(const RenderJobRequest &request);
    void moveQueuedJobUp(qint64 jobId);
    void moveQueuedJobDown(qint64 jobId);
    void moveQueuedJobToNext(qint64 jobId);
    bool removeQueuedJob(qint64 jobId);
    void cancelCurrentJob();
    void cancelAll();
    void resetIfNotRendering();

    void updateClipInCompletedState(const SlowMoClip &updated);
    void clearCompletedClipIfMatches(qint64 clipId);

    RenderQueueSnapshot queueSnapshot() const;
    ControllerRenderState renderState() const;

signals:
    void renderStateChanged();
    void queueSnapshotChanged();

private:
    void startWorkerIfNeeded();
    void drainLoop();
    void executeSingleJob(const QueuedRenderJob &job);
    void setRenderState(const ControllerRenderState &state);

    ClipRepository *m_repository = nullptr;
    mutable QMutex m_mutex;
    std::atomic<qint64> m_jobIdCounter{1};
    std::atomic<bool> m_cancelCurrent{false};
    std::atomic<bool> m_cancelAll{false};
    std::atomic<bool> m_workerRunning{false};
    std::atomic<bool> m_shuttingDown{false};

    std::optional<QueuedRenderJob> m_activeJob;
    std::optional<RenderProgress> m_activeProgress;
    std::vector<QueuedRenderJob> m_pendingQueue;
    std::vector<SlowMoClip> m_completedInBatch;
    int m_batchTotalCount = 0;

    ControllerRenderState m_state;
    std::thread m_workerThread;
};

} // namespace purrmo
