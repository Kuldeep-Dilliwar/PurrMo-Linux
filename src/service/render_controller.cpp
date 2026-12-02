#include "render_controller.h"
#include "data/clip_repository.h"
#include "engine/media_export_helper.h"
#include "engine/slowmo_video_processor.h"
#include "models/render_queue_operations.h"
#include "service/linux_notifications.h"

#include <QDateTime>
#include <QDir>
#include <QMutexLocker>

namespace purrmo {

RenderController::RenderController(ClipRepository *repository, QObject *parent)
    : QObject(parent), m_repository(repository) {}

RenderController::~RenderController() {
    m_shuttingDown.store(true);
    m_cancelAll.store(true);
    m_cancelCurrent.store(true);
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
}

EnqueueOutcome RenderController::enqueueRender(const RenderJobRequest &request) {
    const qint64 jobId = m_jobIdCounter.fetch_add(1);
    QueuedRenderJob job;
    job.jobId = jobId;
    job.inputPath = request.inputPath;
    job.displayName = request.displayName;
    job.trimStartMs = request.trimStartMs;
    job.trimEndMs = request.trimEndMs;
    job.speedPreset = request.speedPreset;
    job.smoothnessPreset = request.smoothnessPreset;
    job.outputQuality = request.outputQuality;
    job.targetFpsPreset = request.targetFpsPreset;
    job.customFps = request.customFps;
    job.muteAudio = request.muteAudio;
    job.previewThumbPath = request.previewThumbPath;

    bool shouldStart = false;
    int queuePosition = 1;

    {
        QMutexLocker lock(&m_mutex);
        m_cancelAll.store(false);
        const bool alreadyBusy = m_activeJob.has_value() || m_workerRunning.load();
        if (!alreadyBusy) {
            m_completedInBatch.clear();
            m_batchTotalCount = 1;
            m_pendingQueue.push_back(job);
            shouldStart = true;
            queuePosition = 1;

            ControllerRenderState st;
            st.phase = RenderLifecyclePhase::Rendering;
            st.progress.fraction = 0.0f;
            st.progress.currentSourceFrame = 0;
            st.progress.estimatedSourceFrames = 1;
            st.progress.generatedOutputFrames = 0;
            st.progress.stageLabel = QStringLiteral("Warming up PurrMo Studio\u2026");
            m_state = st;
        } else {
            m_pendingQueue.push_back(job);
            m_batchTotalCount += 1;
            shouldStart = !m_workerRunning.load();
            queuePosition = static_cast<int>(m_pendingQueue.size()) + (m_activeJob.has_value() ? 1 : 0);
        }
    }

    emit queueSnapshotChanged();
    if (shouldStart) {
        emit renderStateChanged();
        startWorkerIfNeeded();
    }

    return EnqueueOutcome{jobId, queuePosition == 1 && shouldStart, queuePosition};
}

void RenderController::moveQueuedJobUp(qint64 jobId) {
    {
        QMutexLocker lock(&m_mutex);
        m_pendingQueue = RenderQueueOperations::moveUp(
            std::move(m_pendingQueue), [jobId](const QueuedRenderJob &j) { return j.jobId == jobId; });
    }
    emit queueSnapshotChanged();
}

void RenderController::moveQueuedJobDown(qint64 jobId) {
    {
        QMutexLocker lock(&m_mutex);
        m_pendingQueue = RenderQueueOperations::moveDown(
            std::move(m_pendingQueue), [jobId](const QueuedRenderJob &j) { return j.jobId == jobId; });
    }
    emit queueSnapshotChanged();
}

void RenderController::moveQueuedJobToNext(qint64 jobId) {
    {
        QMutexLocker lock(&m_mutex);
        m_pendingQueue = RenderQueueOperations::moveToTop(
            std::move(m_pendingQueue), [jobId](const QueuedRenderJob &j) { return j.jobId == jobId; });
    }
    emit queueSnapshotChanged();
}

bool RenderController::removeQueuedJob(qint64 jobId) {
    bool removed = false;
    {
        QMutexLocker lock(&m_mutex);
        const size_t before = m_pendingQueue.size();
        m_pendingQueue = RenderQueueOperations::removeMatching(
            std::move(m_pendingQueue), [jobId](const QueuedRenderJob &j) { return j.jobId == jobId; });
        removed = m_pendingQueue.size() < before;
        if (removed) {
            const int minTotal = static_cast<int>(m_completedInBatch.size()) +
                                 (m_activeJob.has_value() ? 1 : 0) +
                                 static_cast<int>(m_pendingQueue.size());
            m_batchTotalCount = std::max(minTotal, m_batchTotalCount - 1);
        }
    }
    if (removed) emit queueSnapshotChanged();
    return removed;
}

void RenderController::cancelCurrentJob() {
    m_cancelCurrent.store(true);
    if (!m_workerRunning.load()) {
        {
            QMutexLocker lock(&m_mutex);
            m_activeJob.reset();
            m_activeProgress.reset();
            m_state = ControllerRenderState{};
        }
        emit queueSnapshotChanged();
        emit renderStateChanged();
    }
}

void RenderController::cancelAll() {
    m_cancelAll.store(true);
    m_cancelCurrent.store(true);
    bool wasRunning = m_workerRunning.load();
    {
        QMutexLocker lock(&m_mutex);
        m_pendingQueue.clear();
        m_batchTotalCount = static_cast<int>(m_completedInBatch.size()) + (m_activeJob.has_value() ? 1 : 0);
        if (!wasRunning) {
            m_activeJob.reset();
            m_activeProgress.reset();
            m_state = ControllerRenderState{};
        }
    }
    emit queueSnapshotChanged();
    if (!wasRunning) emit renderStateChanged();
}

void RenderController::resetIfNotRendering() {
    bool changed = false;
    {
        QMutexLocker lock(&m_mutex);
        const bool busy = m_activeJob.has_value() || !m_pendingQueue.empty() ||
                          m_state.phase == RenderLifecyclePhase::Rendering;
        if (!busy && m_state.phase != RenderLifecyclePhase::Idle) {
            m_state = ControllerRenderState{};
            changed = true;
        }
    }
    if (changed) emit renderStateChanged();
}

void RenderController::updateClipInCompletedState(const SlowMoClip &updated) {
    bool changed = false;
    {
        QMutexLocker lock(&m_mutex);
        if (m_state.phase == RenderLifecyclePhase::Completed && m_state.completedClip.id == updated.id) {
            m_state.completedClip = updated;
            changed = true;
        }
    }
    if (changed) emit renderStateChanged();
}

void RenderController::clearCompletedClipIfMatches(qint64 clipId) {
    bool changed = false;
    {
        QMutexLocker lock(&m_mutex);
        if (m_state.phase == RenderLifecyclePhase::Completed && m_state.completedClip.id == clipId) {
            m_state = ControllerRenderState{};
            changed = true;
        }
    }
    if (changed) emit renderStateChanged();
}

RenderQueueSnapshot RenderController::queueSnapshot() const {
    QMutexLocker lock(&m_mutex);
    RenderQueueSnapshot snap;
    snap.activeJob = m_activeJob;
    snap.activeProgress = m_activeProgress;
    snap.queuedJobs = m_pendingQueue;
    snap.completedInBatch = m_completedInBatch;
    snap.batchTotalCount = m_batchTotalCount;
    return snap;
}

ControllerRenderState RenderController::renderState() const {
    QMutexLocker lock(&m_mutex);
    return m_state;
}

void RenderController::startWorkerIfNeeded() {
    if (m_workerRunning.exchange(true)) return;
    if (m_workerThread.joinable()) m_workerThread.join();
    m_workerThread = std::thread([this]() { drainLoop(); });
}

void RenderController::drainLoop() {
    while (!m_cancelAll.load() && !m_shuttingDown.load()) {
        std::optional<QueuedRenderJob> nextJob;
        {
            QMutexLocker lock(&m_mutex);
            if (m_cancelAll.load() || m_pendingQueue.empty()) {
                m_activeJob.reset();
                m_activeProgress.reset();
            } else {
                nextJob = m_pendingQueue.front();
                m_pendingQueue.erase(m_pendingQueue.begin());
                m_cancelCurrent.store(false);
                m_activeJob = nextJob;
                RenderProgress initP;
                initP.fraction = 0.0f;
                initP.estimatedSourceFrames = 1;
                initP.stageLabel = QStringLiteral("Preparing \"%1\"\u2026").arg(nextJob->displayName);
                m_activeProgress = initP;
            }
        }
        emit queueSnapshotChanged();
        if (!nextJob.has_value()) break;

        executeSingleJob(*nextJob);
    }

    std::vector<SlowMoClip> batchDone;
    bool resetToIdle = false;
    {
        QMutexLocker lock(&m_mutex);
        batchDone = m_completedInBatch;
        m_activeJob.reset();
        m_activeProgress.reset();
        if (m_state.phase == RenderLifecyclePhase::Rendering) {
            m_state = ControllerRenderState{};
            resetToIdle = true;
        }
    }
    m_workerRunning.store(false);
    emit queueSnapshotChanged();
    if (resetToIdle) emit renderStateChanged();

    if (batchDone.size() >= 2 && !m_cancelAll.load() && !m_shuttingDown.load()) {
        LinuxNotifications::postBatchAllDoneNotification(batchDone);
    }
}

void RenderController::executeSingleJob(const QueuedRenderJob &job) {
    const qint64 ts = QDateTime::currentMSecsSinceEpoch();
    const QString clipsDir = MediaExportHelper::getClipsDirectory();
    const QString outVideo = QDir(clipsDir).filePath(QStringLiteral("purrmo_%1_%2.mp4").arg(ts).arg(job.jobId));
    const QString outThumb = QDir(clipsDir).filePath(QStringLiteral("purrmo_%1_%2_thumb.jpg").arg(ts).arg(job.jobId));

    ProcessVideoRequest req;
    req.inputPath = job.inputPath;
    req.outputFilePath = outVideo;
    req.thumbnailFilePath = outThumb;
    req.tempDir = MediaExportHelper::getCacheDirectory();
    req.trimStartMs = job.trimStartMs;
    req.trimEndMs = job.trimEndMs;
    req.speedPreset = job.speedPreset;
    req.smoothnessPreset = job.smoothnessPreset;
    req.outputQuality = job.outputQuality;
    req.targetFpsPreset = job.targetFpsPreset;
    req.customFps = job.customFps;
    req.muteAudio = job.muteAudio;

    QString errMsg;
    const RenderResult res = SlowMoVideoProcessor::processVideo(
        req, m_cancelCurrent,
        [this](const RenderProgress &prog) {
            {
                QMutexLocker lock(&m_mutex);
                m_activeProgress = prog;
                m_state.phase = RenderLifecyclePhase::Rendering;
                m_state.progress = prog;
            }
            emit queueSnapshotChanged();
            emit renderStateChanged();
        },
        &errMsg);

    if (m_cancelCurrent.load() || m_cancelAll.load() || m_shuttingDown.load()) {
        int remaining = 0;
        {
            QMutexLocker lock(&m_mutex);
            m_activeJob.reset();
            m_activeProgress.reset();
            remaining = static_cast<int>(m_pendingQueue.size());
            if (remaining == 0 || m_cancelAll.load()) {
                m_state = ControllerRenderState{};
            }
        }
        emit queueSnapshotChanged();
        if (remaining == 0 || m_cancelAll.load()) emit renderStateChanged();
        return;
    }

    if (res.outputFilePath.isEmpty() || res.totalOutputFrames < 2) {
        const QString finalErr = errMsg.isEmpty()
                                     ? QStringLiteral("Rendering hit a snag. Try a shorter trim or Fast smoothness.")
                                     : errMsg;
        int remaining = 0;
        {
            QMutexLocker lock(&m_mutex);
            m_activeJob.reset();
            m_activeProgress.reset();
            remaining = static_cast<int>(m_pendingQueue.size());
            if (remaining == 0) {
                m_state = ControllerRenderState{};
                m_state.phase = RenderLifecyclePhase::Error;
                m_state.errorMessage = finalErr;
            }
        }
        emit queueSnapshotChanged();
        if (remaining == 0) emit renderStateChanged();
        LinuxNotifications::postErrorNotification(job.displayName, finalErr);
        return;
    }

    const auto spInfo = speedPresetInfo(job.speedPreset);
    QString modeSuffix;
    if (spInfo.isFpsBoostOnly) {
        modeSuffix = QStringLiteral("%1fps Boost").arg(res.fps);
    } else if (job.targetFpsPreset != TargetFpsPreset::MatchSource) {
        modeSuffix = QStringLiteral("%1 \u00B7 %2fps").arg(spInfo.label).arg(res.fps);
    } else {
        modeSuffix = spInfo.label;
    }

    SlowMoClip entity;
    entity.title = QStringLiteral("%1 (%2)").arg(job.displayName, modeSuffix);
    entity.filePath = res.outputFilePath;
    entity.thumbnailPath = res.thumbnailPath;
    entity.speedFactor = spInfo.factor;
    entity.qualityPreset = QStringLiteral("%1 \u00B7 %2fps \u00B7 %3")
                               .arg(outputQualityInfo(job.outputQuality).displayName)
                               .arg(res.fps)
                               .arg(smoothnessInfo(job.smoothnessPreset).displayName);
    entity.originalDurationMs = res.originalTrimDurationMs;
    entity.outputDurationMs = res.outputDurationMs;
    entity.width = res.outputWidth;
    entity.height = res.outputHeight;
    entity.fps = res.fps;
    entity.savedToGallery = false;
    entity.createdAtMs = QDateTime::currentMSecsSinceEpoch();

    const qint64 insertedId = m_repository ? m_repository->insertClip(entity) : 0;
    entity.id = insertedId;

    int remainingInQueue = 0;
    {
        QMutexLocker lock(&m_mutex);
        m_completedInBatch.push_back(entity);
        m_activeJob.reset();
        m_activeProgress.reset();
        remainingInQueue = static_cast<int>(m_pendingQueue.size());
        if (remainingInQueue == 0) {
            ControllerRenderState done;
            done.phase = RenderLifecyclePhase::Completed;
            done.completedClip = entity;
            done.requestedFps = res.requestedFps;
            done.renderElapsedMs = res.renderElapsedMs;
            done.averageRenderFps = res.averageRenderFps;
            m_state = done;
        }
    }
    emit queueSnapshotChanged();
    if (remainingInQueue == 0) emit renderStateChanged();
    LinuxNotifications::postCompletionNotification(entity, remainingInQueue);
}

void RenderController::setRenderState(const ControllerRenderState &state) {
    {
        QMutexLocker lock(&m_mutex);
        m_state = state;
    }
    emit renderStateChanged();
}

} // namespace purrmo
