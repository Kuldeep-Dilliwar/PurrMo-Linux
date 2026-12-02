#include "purrmo_viewmodel.h"
#include "data/clip_repository.h"
#include "engine/media_export_helper.h"
#include "engine/sample_cat_clip_generator.h"
#include "models/output_resolution_helper.h"
#include "models/render_progress_tracker.h"
#include "service/portal_file_picker.h"

#include <QDateTime>
#include <QFileInfo>
#include <QMetaObject>
#include <QThreadPool>
#include <QUrl>
#include <QWindow>
#include <algorithm>
#include <cmath>

namespace purrmo {

PurrMoViewModel::PurrMoViewModel(
    ClipRepository *repository,
    RenderController *renderController,
    PortalFilePicker *filePicker,
    QObject *parent)
    : QObject(parent),
      m_repository(repository),
      m_renderController(renderController),
      m_filePicker(filePicker) {
    if (m_repository) {
        connect(m_repository, &ClipRepository::clipsChanged, this, &PurrMoViewModel::reloadSavedClips, Qt::QueuedConnection);
        reloadSavedClips();
    }
    if (m_renderController) {
        connect(m_renderController, &RenderController::renderStateChanged,
                this, &PurrMoViewModel::onControllerRenderStateChanged, Qt::QueuedConnection);
        connect(m_renderController, &RenderController::queueSnapshotChanged,
                this, &PurrMoViewModel::onControllerQueueSnapshotChanged, Qt::QueuedConnection);
        m_cachedRenderState = m_renderController->renderState();
        m_cachedQueue = m_renderController->queueSnapshot();
    }
    if (m_filePicker) {
        connect(m_filePicker, &PortalFilePicker::videoPicked, this, [this](const QString &path) {
            loadVideoFromPathOrUrl(path, false);
        });
        connect(m_filePicker, &PortalFilePicker::portalUnavailable, this, [this]() {
            emit fallbackFileDialogRequested();
        });
    }

    // Probe GPU compute (CUDA / OpenGL / CPU) + video encoders (NVENC / VA-API / QSV / x264) off the UI thread
    QThreadPool::globalInstance()->start([this]() {
        DeviceHardwareProfile profile = DeviceHardwareInspector::inspect();
        QMetaObject::invokeMethod(this, [this, profile]() {
            m_hardwareProfile = profile;
            m_hasHardwareProfile = true;
            emit hardwareChanged();
            emit uiStateChanged();
        }, Qt::QueuedConnection);
    });
}

void PurrMoViewModel::setActiveTab(int tab) {
    if (m_activeTab == tab) return;
    m_activeTab = tab;
    emit navigationChanged();
}

void PurrMoViewModel::setShowQueueSheet(bool show) {
    if (m_showQueueSheet == show) return;
    m_showQueueSheet = show;
    emit navigationChanged();
}

QStringList PurrMoViewModel::filmstripThumbs() const {
    QStringList urls;
    urls.reserve(m_sourceVideo.filmstripThumbPaths.size());
    for (const QString &p : m_sourceVideo.filmstripThumbPaths) {
        urls.append(QUrl::fromLocalFile(p).toString());
    }
    return urls;
}

QString PurrMoViewModel::firstFilmstripThumb() const {
    if (m_sourceVideo.filmstripThumbPaths.isEmpty()) return {};
    return QUrl::fromLocalFile(m_sourceVideo.filmstripThumbPaths.first()).toString();
}

qint64 PurrMoViewModel::projectedOutputDurationMs() const {
    const double factor = static_cast<double>(speedPresetInfo(m_speedPreset).factor);
    return static_cast<qint64>(static_cast<double>(trimmedDurationMs()) / factor);
}

int PurrMoViewModel::resolvedTargetFps() const {
    const int srcFps = m_sourceVideo.isValid() ? m_sourceVideo.fps : 30;
    return resolveTargetFps(m_targetFpsPreset, srcFps, currentMaxHardwareFps(), m_customFps);
}

int PurrMoViewModel::projectedOutWidth() const {
    if (!m_sourceVideo.isValid()) return 1920;
    return OutputResolutionHelper::resolveDisplayDimensions(
               m_sourceVideo.width, m_sourceVideo.height, m_sourceVideo.rotation, m_outputQuality)
        .first;
}

int PurrMoViewModel::projectedOutHeight() const {
    if (!m_sourceVideo.isValid()) return 1080;
    return OutputResolutionHelper::resolveDisplayDimensions(
               m_sourceVideo.width, m_sourceVideo.height, m_sourceVideo.rotation, m_outputQuality)
        .second;
}

int PurrMoViewModel::currentMaxHardwareFps() const {
    if (!m_hasHardwareProfile) return 360;
    return m_hardwareProfile.maxFpsForDimensions(projectedOutWidth(), projectedOutHeight());
}

QString PurrMoViewModel::primaryCtaLabel() const {
    const bool queueActive = isRendering();
    const bool boostOnly = isSpeedFpsBoostOnly();
    const int outFps = resolvedTargetFps();
    const QString spLbl = speedPresetLabel();
    const QString qualLbl = outputQualityDisplayName();

    if (queueActive && boostOnly) {
        return QStringLiteral("Add to Queue \u00B7 %1fps Boost").arg(outFps);
    }
    if (queueActive) {
        return QStringLiteral("Add to Queue \u00B7 %1 \u00B7 %2fps").arg(spLbl).arg(outFps);
    }
    if (boostOnly) {
        return QStringLiteral("Boost to %1 fps \u00B7 %2").arg(outFps).arg(qualLbl);
    }
    if (m_targetFpsPreset != TargetFpsPreset::MatchSource) {
        return QStringLiteral("Create PurrMo \u00B7 %1 \u00B7 %2fps").arg(spLbl).arg(outFps);
    }
    return QStringLiteral("Create PurrMo \u00B7 %1 \u00B7 %2").arg(spLbl, qualLbl);
}

bool PurrMoViewModel::suspendPreviewDecoder() const {
    const auto mode = resolvePreviewDecoderMode(isRendering(), m_isRenderDialogMinimized, m_userRequestedPlayDuringRender);
    return shouldReleasePreviewDecoder(mode);
}

QString PurrMoViewModel::suspendedPreviewBadge() const {
    const auto mode = resolvePreviewDecoderMode(isRendering(), m_isRenderDialogMinimized, m_userRequestedPlayDuringRender);
    switch (mode) {
    case PreviewDecoderMode::ReleasedForRenderModal:
        return QStringLiteral("Hardware dedicated to rendering");
    case PreviewDecoderMode::ReleasedPausedUntilTap:
        return QStringLiteral("Paused for max render speed \u00B7 Tap to play");
    default:
        return {};
    }
}

bool PurrMoViewModel::canResumeSuspendedPreview() const {
    const auto mode = resolvePreviewDecoderMode(isRendering(), m_isRenderDialogMinimized, m_userRequestedPlayDuringRender);
    return mode == PreviewDecoderMode::ReleasedPausedUntilTap;
}

QVariantMap PurrMoViewModel::progressToMap(const RenderProgress &p) {
    QVariantMap m;
    const int pct = std::clamp(static_cast<int>(std::lround(p.fraction * 100.0f)), 0, 100);
    m.insert(QStringLiteral("fraction"), p.fraction);
    m.insert(QStringLiteral("pct"), pct);
    m.insert(QStringLiteral("currentSourceFrame"), p.currentSourceFrame);
    m.insert(QStringLiteral("estimatedSourceFrames"), p.estimatedSourceFrames);
    m.insert(QStringLiteral("generatedOutputFrames"), p.generatedOutputFrames);
    m.insert(QStringLiteral("stageLabel"), p.stageLabel);
    m.insert(QStringLiteral("currentFps"), p.currentFps);
    m.insert(QStringLiteral("elapsedMs"), p.elapsedMs);
    m.insert(QStringLiteral("estimatedRemainingMs"), p.estimatedRemainingMs);
    m.insert(QStringLiteral("etaShort"), RenderProgressTracker::formatEtaShort(p.estimatedRemainingMs));
    return m;
}

QVariantMap PurrMoViewModel::clipToMap(const SlowMoClip &clip) {
    QVariantMap m;
    m.insert(QStringLiteral("id"), clip.id);
    m.insert(QStringLiteral("title"), clip.title);
    m.insert(QStringLiteral("filePath"), clip.filePath);
    m.insert(QStringLiteral("fileUrl"), QUrl::fromLocalFile(clip.filePath).toString());
    m.insert(QStringLiteral("thumbnailPath"), clip.thumbnailPath);
    m.insert(QStringLiteral("thumbnailUrl"), clip.thumbnailPath.isEmpty() ? QString() : QUrl::fromLocalFile(clip.thumbnailPath).toString());
    m.insert(QStringLiteral("speedFactor"), clip.speedFactor);
    m.insert(QStringLiteral("badgeLabel"), badgeLabelForClip(clip.speedFactor, clip.fps));
    m.insert(QStringLiteral("speedLabel"), speedPresetInfo(speedPresetFromFactor(clip.speedFactor)).label);
    m.insert(QStringLiteral("isBoostResult"), speedPresetInfo(speedPresetFromFactor(clip.speedFactor)).isFpsBoostOnly);
    m.insert(QStringLiteral("qualityPreset"), clip.qualityPreset);
    m.insert(QStringLiteral("originalDurationMs"), clip.originalDurationMs);
    m.insert(QStringLiteral("outputDurationMs"), clip.outputDurationMs);
    m.insert(QStringLiteral("width"), clip.width);
    m.insert(QStringLiteral("height"), clip.height);
    m.insert(QStringLiteral("fps"), clip.fps);
    m.insert(QStringLiteral("savedToGallery"), clip.savedToGallery);
    m.insert(QStringLiteral("createdAtMs"), clip.createdAtMs);
    return m;
}

QVariantMap PurrMoViewModel::renderProgress() const {
    return progressToMap(m_cachedRenderState.progress);
}

QVariantMap PurrMoViewModel::completedClip() const {
    if (m_cachedRenderState.phase != RenderLifecyclePhase::Completed) return {};
    QVariantMap m = clipToMap(m_cachedRenderState.completedClip);
    m.insert(QStringLiteral("requestedFps"), m_cachedRenderState.requestedFps);
    m.insert(QStringLiteral("wasFpsHardwareCapped"), m_cachedRenderState.wasFpsHardwareCapped());
    m.insert(QStringLiteral("renderElapsedMs"), m_cachedRenderState.renderElapsedMs);
    m.insert(QStringLiteral("averageRenderFps"), m_cachedRenderState.averageRenderFps);
    return m;
}

QVariantMap PurrMoViewModel::hardwareProfile() const {
    QVariantMap m;
    if (!m_hasHardwareProfile) {
        m.insert(QStringLiteral("ready"), false);
        m.insert(QStringLiteral("titleText"), QStringLiteral("Checking Purr Engine\u2026"));
        m.insert(QStringLiteral("subtitleText"), QStringLiteral("Probing GPU compute & video encoders"));
        return m;
    }

    const int outW = projectedOutWidth();
    const int outH = projectedOutHeight();
    const int maxFps = currentMaxHardwareFps();
    const QString resLabel = DeviceHardwareInspector::formatResolutionShortLabel(outW, outH);
    const bool isSwEnc = m_hardwareProfile.encoderAcceleration == AccelerationMode::Software;
    const bool isSwGpu = m_hardwareProfile.gpuAcceleration == AccelerationMode::Software;

    QString titleText;
    if (m_hardwareProfile.isFullyHardwareAccelerated()) {
        titleText = QStringLiteral("Hardware Accelerated");
    } else if (isSwEnc && isSwGpu) {
        titleText = QStringLiteral("Software Accelerated");
    } else if (isSwEnc) {
        titleText = QStringLiteral("GPU Warp \u00B7 Software Encoder");
    } else {
        titleText = QStringLiteral("Hardware Encoder \u00B7 Software GPU");
    }

    m.insert(QStringLiteral("ready"), true);
    m.insert(QStringLiteral("isFullyHardware"), m_hardwareProfile.isFullyHardwareAccelerated());
    m.insert(QStringLiteral("encoderIsHardware"), !isSwEnc);
    m.insert(QStringLiteral("gpuIsHardware"), !isSwGpu);
    m.insert(QStringLiteral("titleText"), titleText);
    m.insert(QStringLiteral("subtitleText"),
             QStringLiteral("Up to %1 fps at %2 \u00B7 Click for Purr Engine specs").arg(maxFps).arg(resLabel));
    m.insert(QStringLiteral("deviceChipLabel"), m_hardwareProfile.deviceChipLabel);
    m.insert(QStringLiteral("cuteSummary"), m_hardwareProfile.cuteSummaryForCurrentVideo(outW, outH, maxFps));
    m.insert(QStringLiteral("encoderName"), m_hardwareProfile.encoderName);
    m.insert(QStringLiteral("encoderVendorLabel"), m_hardwareProfile.encoderVendorLabel);
    m.insert(QStringLiteral("maxSupportedWidth"), m_hardwareProfile.maxSupportedWidth);
    m.insert(QStringLiteral("maxSupportedHeight"), m_hardwareProfile.maxSupportedHeight);
    m.insert(QStringLiteral("gpuRenderer"), m_hardwareProfile.gpuRenderer);
    m.insert(QStringLiteral("gpuVendor"), m_hardwareProfile.gpuVendor);
    m.insert(QStringLiteral("cpuCoreCount"), m_hardwareProfile.cpuCoreCount);
    m.insert(QStringLiteral("cudaVersionLabel"), m_hardwareProfile.cudaVersionLabel);
    m.insert(QStringLiteral("warpShortTag"), m_hardwareProfile.warpEngineShortTag);
    m.insert(QStringLiteral("warpHostSummary"), m_hardwareProfile.warpHostSummaryLabel);
    m.insert(QStringLiteral("vaapiDevicePath"), m_hardwareProfile.vaapiDevicePath);

    const ResolutionTier activeTier = m_hardwareProfile.matchingTierForDimensions(outW, outH);
    QVariantList tiersList;
    for (const auto &t : m_hardwareProfile.allTiers()) {
        QVariantMap tm;
        tm.insert(QStringLiteral("label"), t.label);
        tm.insert(QStringLiteral("shortLabel"), t.shortLabel);
        tm.insert(QStringLiteral("width"), t.width);
        tm.insert(QStringLiteral("height"), t.height);
        tm.insert(QStringLiteral("isSupported"), t.isSupported);
        tm.insert(QStringLiteral("maxFps"), t.maxFps);
        tm.insert(QStringLiteral("isCurrentTier"), t.tier == activeTier);
        tiersList.append(tm);
    }
    m.insert(QStringLiteral("tiers"), tiersList);
    return m;
}

QVariantList PurrMoViewModel::fpsPresetInfos() const {
    QVariantList out;
    const int srcFps = m_sourceVideo.isValid() ? m_sourceVideo.fps : 30;
    const int maxHw = currentMaxHardwareFps();
    const TargetFpsPreset presets[] = {
        TargetFpsPreset::MatchSource,
        TargetFpsPreset::Fps60,
        TargetFpsPreset::Fps120,
        TargetFpsPreset::Fps240,
        TargetFpsPreset::Custom,
    };

    for (int i = 0; i < 5; ++i) {
        const auto p = presets[i];
        const auto info = targetFpsInfo(p);
        const int cappedAt = m_hasHardwareProfile
                                 ? DeviceHardwareInspector::cappedFpsForPreset(p, srcFps, maxHw, m_customFps)
                                 : 0;
        const bool isCapped = cappedAt > 0;
        QString subtitle;
        if (isCapped) {
            subtitle = QStringLiteral("Cap %1").arg(cappedAt);
        } else if (p == TargetFpsPreset::MatchSource) {
            subtitle = QStringLiteral("%1 fps").arg(srcFps);
        } else if (p == TargetFpsPreset::Custom) {
            subtitle = QStringLiteral("%1 fps").arg(m_customFps);
        } else {
            subtitle = info.cuteHint;
        }

        QString iconName;
        if (p == TargetFpsPreset::Custom) iconName = QStringLiteral("Tune");
        else if (isCapped || p == TargetFpsPreset::Fps60) iconName = QStringLiteral("Pets");
        else if (p == TargetFpsPreset::Fps120) iconName = QStringLiteral("AutoAwesome");
        else if (p == TargetFpsPreset::Fps240) iconName = QStringLiteral("Bolt");

        QVariantMap m;
        m.insert(QStringLiteral("index"), i);
        m.insert(QStringLiteral("displayName"), info.displayName);
        m.insert(QStringLiteral("subtitleText"), subtitle);
        m.insert(QStringLiteral("iconName"), iconName);
        m.insert(QStringLiteral("isHardwareCapped"), isCapped);
        m.insert(QStringLiteral("cappedAtFps"), cappedAt);
        out.append(m);
    }
    return out;
}

QVariantMap PurrMoViewModel::queueSnapshot() const {
    QVariantMap m;
    m.insert(QStringLiteral("isActive"), m_cachedQueue.isActive());
    m.insert(QStringLiteral("pendingCount"), m_cachedQueue.pendingCount());
    m.insert(QStringLiteral("totalRemainingCount"), m_cachedQueue.totalRemainingCount());
    m.insert(QStringLiteral("currentBatchIndex"), m_cachedQueue.currentBatchIndex());
    m.insert(QStringLiteral("batchTotalCount"), m_cachedQueue.batchTotalCount);

    auto jobToMap = [](const QueuedRenderJob &j) {
        QVariantMap jm;
        jm.insert(QStringLiteral("jobId"), j.jobId);
        jm.insert(QStringLiteral("displayName"), j.displayName);
        jm.insert(QStringLiteral("speedLabel"), speedPresetInfo(j.speedPreset).label);
        jm.insert(QStringLiteral("fpsLabel"),
                  j.targetFpsPreset == TargetFpsPreset::Custom
                      ? QStringLiteral("%1 fps").arg(j.customFps)
                      : targetFpsInfo(j.targetFpsPreset).displayName);
        jm.insert(QStringLiteral("qualityLabel"), outputQualityInfo(j.outputQuality).displayName);
        jm.insert(QStringLiteral("trimmedDurationMs"), j.trimmedDurationMs());
        jm.insert(QStringLiteral("projectedOutputDurationMs"), j.projectedOutputDurationMs());
        jm.insert(QStringLiteral("thumbUrl"), j.previewThumbPath.isEmpty() ? QString() : QUrl::fromLocalFile(j.previewThumbPath).toString());
        return jm;
    };

    m.insert(QStringLiteral("hasActiveJob"), m_cachedQueue.activeJob.has_value());
    if (m_cachedQueue.activeJob.has_value()) {
        m.insert(QStringLiteral("activeJob"), jobToMap(*m_cachedQueue.activeJob));
    }
    if (m_cachedQueue.activeProgress.has_value()) {
        m.insert(QStringLiteral("activeProgress"), progressToMap(*m_cachedQueue.activeProgress));
    }

    QVariantList queued;
    for (const auto &j : m_cachedQueue.queuedJobs) {
        queued.append(jobToMap(j));
    }
    m.insert(QStringLiteral("queuedJobs"), queued);

    QVariantList doneList;
    for (auto it = m_cachedQueue.completedInBatch.rbegin(); it != m_cachedQueue.completedInBatch.rend(); ++it) {
        doneList.append(clipToMap(*it));
    }
    m.insert(QStringLiteral("completedInBatch"), doneList);
    return m;
}

QVariantList PurrMoViewModel::savedClips() const {
    QVariantList out;
    out.reserve(static_cast<int>(m_savedClips.size()));
    for (const auto &c : m_savedClips) {
        out.append(clipToMap(c));
    }
    return out;
}

void PurrMoViewModel::pickVideo(QWindow *window) {
    if (m_filePicker) {
        m_filePicker->openVideoPicker(window);
    } else {
        emit fallbackFileDialogRequested();
    }
}

void PurrMoViewModel::loadVideoFromPathOrUrl(const QString &pathOrUrl, bool fromExternalOpen) {
    QString localPath = pathOrUrl.trimmed();
    if (localPath.startsWith(QStringLiteral("file://"))) {
        localPath = QUrl(localPath).toLocalFile();
    }
    if (localPath.isEmpty() || !QFileInfo::exists(localPath)) {
        setSnackbar(fromExternalOpen
                        ? QStringLiteral("Could not open that shared video. Try an MP4 or MOV clip.")
                        : QStringLiteral("Could not open that video."));
        return;
    }

    const bool currentlyRendering = isRendering();
    if (m_renderController) m_renderController->resetIfNotRendering();

    m_isLoadingVideo = true;
    m_previewMode = 0;
    if (currentlyRendering) m_isRenderDialogMinimized = true;
    emit uiStateChanged();
    emit previewPolicyChanged();

    const QString cacheDir = MediaExportHelper::getCacheDirectory();
    QThreadPool::globalInstance()->start([this, localPath, cacheDir, fromExternalOpen]() {
        VideoMetadata meta = MediaExportHelper::inspectVideo(localPath, cacheDir);
        QMetaObject::invokeMethod(this, [this, meta, fromExternalOpen]() {
            m_isLoadingVideo = false;
            if (!meta.isValid()) {
                setSnackbar(fromExternalOpen
                                ? QStringLiteral("Could not open that shared video. Try an MP4 or MOV clip.")
                                : QStringLiteral("Could not open that video (unsupported format)."));
                emit uiStateChanged();
                return;
            }
            m_sourceVideo = meta;
            m_trimStartMs = 0;
            m_trimEndMs = meta.durationMs;
            if (!meta.hasAudio) m_muteAudio = true;
            m_previewMode = 0;
            m_userRequestedPlayDuringRender = false;
            const bool stillRendering = isRendering();
            if (stillRendering) m_isRenderDialogMinimized = true;
            if (fromExternalOpen) {
                setActiveTab(0);
                setShowQueueSheet(false);
                setSnackbar(stillRendering
                                ? QStringLiteral("Loaded in Studio \u2014 trim & tap Add to Queue while your current PurrMo finishes!")
                                : QStringLiteral("Meow! Video loaded in Studio \u2014 ready to purr-fect!"));
            }
            emit uiStateChanged();
            emit previewPolicyChanged();
        }, Qt::QueuedConnection);
    });
}

void PurrMoViewModel::loadSampleCatClip() {
    if (m_isGeneratingSample || m_isLoadingVideo) return;
    if (m_renderController) m_renderController->resetIfNotRendering();
    m_isGeneratingSample = true;
    emit uiStateChanged();

    const QString cacheDir = MediaExportHelper::getCacheDirectory();
    QThreadPool::globalInstance()->start([this, cacheDir]() {
        const QString samplePath = SampleCatClipGenerator::getOrCreateSampleClip(cacheDir);
        VideoMetadata meta;
        if (!samplePath.isEmpty()) {
            meta = MediaExportHelper::inspectVideo(samplePath, cacheDir);
            meta.displayName = QStringLiteral("Kitten Yarn Leap");
        }
        QMetaObject::invokeMethod(this, [this, meta]() {
            m_isGeneratingSample = false;
            if (!meta.isValid()) {
                setSnackbar(QStringLiteral("Could not create sample clip (codec error)."));
                emit uiStateChanged();
                return;
            }
            m_sourceVideo = meta;
            m_trimStartMs = 0;
            m_trimEndMs = meta.durationMs;
            m_muteAudio = true;
            m_previewMode = 0;
            m_userRequestedPlayDuringRender = false;
            emit uiStateChanged();
            emit previewPolicyChanged();
        }, Qt::QueuedConnection);
    });
}

void PurrMoViewModel::updateTrimRange(qint64 startMs, qint64 endMs) {
    if (!m_sourceVideo.isValid()) return;
    const qint64 minSpan = std::min<qint64>(500, m_sourceVideo.durationMs);
    const qint64 clampedStart = std::clamp<qint64>(startMs, 0, std::max<qint64>(0, m_sourceVideo.durationMs - minSpan));
    const qint64 clampedEnd = std::clamp<qint64>(endMs, clampedStart + minSpan, m_sourceVideo.durationMs);
    if (m_renderController) m_renderController->resetIfNotRendering();
    m_trimStartMs = clampedStart;
    m_trimEndMs = clampedEnd;
    m_previewMode = 0;
    emit uiStateChanged();
}

void PurrMoViewModel::setTrimStartInput(const QString &text) {
    if (!m_sourceVideo.isValid()) return;
    const auto parsed = parseTrimTimestamp(text);
    if (!parsed.has_value()) {
        emit uiStateChanged();
        return;
    }
    const qint64 minSpan = std::min<qint64>(500, m_sourceVideo.durationMs);
    const qint64 maxStart = std::max<qint64>(0, m_sourceVideo.durationMs - minSpan);
    const qint64 nextStart = std::clamp<qint64>(*parsed, 0, maxStart);
    qint64 nextEnd = m_trimEndMs;
    if (nextStart + minSpan > nextEnd) {
        nextEnd = std::clamp<qint64>(nextStart + std::max<qint64>(minSpan, 1000), minSpan, m_sourceVideo.durationMs);
    }
    updateTrimRange(nextStart, nextEnd);
}

void PurrMoViewModel::setTrimEndInput(const QString &text) {
    if (!m_sourceVideo.isValid()) return;
    const auto parsed = parseTrimTimestamp(text);
    if (!parsed.has_value()) {
        emit uiStateChanged();
        return;
    }
    const qint64 minSpan = std::min<qint64>(500, m_sourceVideo.durationMs);
    const qint64 nextEnd = std::clamp<qint64>(*parsed, minSpan, m_sourceVideo.durationMs);
    qint64 nextStart = m_trimStartMs;
    if (nextEnd - minSpan < nextStart) {
        nextStart = std::clamp<qint64>(nextEnd - minSpan, 0, nextEnd - minSpan);
    }
    updateTrimRange(nextStart, nextEnd);
}

void PurrMoViewModel::selectSpeedPreset(int index) {
    if (index < 0 || index > 3) return;
    if (m_renderController) m_renderController->resetIfNotRendering();
    const auto preset = static_cast<SpeedPreset>(index);
    m_speedPreset = preset;

    const int srcFps = m_sourceVideo.isValid() ? m_sourceVideo.fps : 30;
    if (speedPresetInfo(preset).isFpsBoostOnly && m_targetFpsPreset == TargetFpsPreset::MatchSource) {
        if (srcFps >= 120) m_targetFpsPreset = TargetFpsPreset::Fps240;
        else if (srcFps >= 60) m_targetFpsPreset = TargetFpsPreset::Fps120;
        else m_targetFpsPreset = TargetFpsPreset::Fps60;
    }
    if (speedPresetInfo(preset).isFpsBoostOnly && m_sourceVideo.hasAudio) {
        m_muteAudio = false;
    }
    emit uiStateChanged();
}

void PurrMoViewModel::selectTargetFps(int index) {
    if (index < 0 || index > 4) return;
    if (m_renderController) m_renderController->resetIfNotRendering();
    const auto preset = static_cast<TargetFpsPreset>(index);
    if (preset == TargetFpsPreset::MatchSource && speedPresetInfo(m_speedPreset).isFpsBoostOnly) {
        m_speedPreset = SpeedPreset::Half;
    }
    m_targetFpsPreset = preset;
    emit uiStateChanged();
}

void PurrMoViewModel::setCustomFps(int fps) {
    if (m_renderController) m_renderController->resetIfNotRendering();
    m_customFps = std::clamp(fps, 15, 360);
    m_targetFpsPreset = TargetFpsPreset::Custom;
    emit uiStateChanged();
}

void PurrMoViewModel::setCustomFpsInput(const QString &text) {
    const auto parsed = parseCustomFps(text);
    if (!parsed.has_value()) {
        emit uiStateChanged();
        return;
    }
    setCustomFps(*parsed);
}

void PurrMoViewModel::selectSmoothnessPreset(int index) {
    if (index < 0 || index > 2) return;
    if (m_renderController) m_renderController->resetIfNotRendering();
    m_smoothnessPreset = static_cast<SmoothnessPreset>(index);
    emit uiStateChanged();
}

void PurrMoViewModel::selectOutputQuality(int index) {
    if (index < 0 || index > 2) return;
    if (m_renderController) m_renderController->resetIfNotRendering();
    m_outputQuality = static_cast<OutputQualityPreset>(index);
    emit uiStateChanged();
}

void PurrMoViewModel::setMuteAudio(bool muted) {
    if (m_muteAudio == muted) return;
    m_muteAudio = muted;
    emit uiStateChanged();
}

void PurrMoViewModel::setPreviewMode(int mode) {
    if (m_previewMode == mode) return;
    m_previewMode = mode;
    emit uiStateChanged();
}

void PurrMoViewModel::clearSourceVideo() {
    if (m_renderController) m_renderController->resetIfNotRendering();
    m_sourceVideo = VideoMetadata{};
    m_trimStartMs = 0;
    m_trimEndMs = 0;
    m_previewMode = 0;
    m_userRequestedPlayDuringRender = false;
    emit uiStateChanged();
    emit previewPolicyChanged();
}

void PurrMoViewModel::startRender() {
    if (!m_sourceVideo.isValid() || !m_renderController) return;
    RenderJobRequest req;
    req.inputPath = m_sourceVideo.filePath;
    req.displayName = m_sourceVideo.displayName;
    req.trimStartMs = m_trimStartMs;
    req.trimEndMs = m_trimEndMs;
    req.speedPreset = m_speedPreset;
    req.smoothnessPreset = m_smoothnessPreset;
    req.outputQuality = m_outputQuality;
    req.targetFpsPreset = m_targetFpsPreset;
    req.customFps = m_customFps;
    req.muteAudio = m_muteAudio || !m_sourceVideo.hasAudio;
    req.previewThumbPath = m_sourceVideo.filmstripThumbPaths.isEmpty()
                               ? QString()
                               : m_sourceVideo.filmstripThumbPaths.first();

    const EnqueueOutcome outcome = m_renderController->enqueueRender(req);
    m_userRequestedPlayDuringRender = false;
    if (outcome.startedImmediately) {
        m_isRenderDialogMinimized = false;
    } else {
        m_isRenderDialogMinimized = true;
        setSnackbar(QStringLiteral("Added to PurrMo Queue (#%1) \u2014 we'll meow as each clip finishes!")
                        .arg(outcome.queuePosition));
    }
    emit uiStateChanged();
    emit previewPolicyChanged();
}

void PurrMoViewModel::minimizeRenderDialog() {
    m_isRenderDialogMinimized = true;
    setSnackbar(QStringLiteral("Rendering in background \u2014 PurrMo will meow when it's ready!"));
    emit uiStateChanged();
    emit previewPolicyChanged();
}

void PurrMoViewModel::expandRenderDialog() {
    m_isRenderDialogMinimized = false;
    m_userRequestedPlayDuringRender = false;
    emit uiStateChanged();
    emit previewPolicyChanged();
}

void PurrMoViewModel::cancelRender() {
    if (m_renderController) m_renderController->cancelCurrentJob();
    m_isRenderDialogMinimized = true;
    setSnackbar(QStringLiteral("Render cancelled gently."));
    emit uiStateChanged();
    emit previewPolicyChanged();
}

void PurrMoViewModel::cancelAllRenders() {
    if (m_renderController) m_renderController->cancelAll();
    m_isRenderDialogMinimized = false;
    setShowQueueSheet(false);
    setSnackbar(QStringLiteral("Render queue cleared gently."));
    emit uiStateChanged();
    emit previewPolicyChanged();
}

void PurrMoViewModel::dismissRenderError() {
    if (m_renderController) m_renderController->resetIfNotRendering();
}

void PurrMoViewModel::resumeSuspendedPreview() {
    m_userRequestedPlayDuringRender = true;
    emit previewPolicyChanged();
}

void PurrMoViewModel::moveQueuedJobUp(qint64 jobId) {
    if (m_renderController) m_renderController->moveQueuedJobUp(jobId);
}

void PurrMoViewModel::moveQueuedJobDown(qint64 jobId) {
    if (m_renderController) m_renderController->moveQueuedJobDown(jobId);
}

void PurrMoViewModel::moveQueuedJobToNext(qint64 jobId) {
    if (m_renderController) m_renderController->moveQueuedJobToNext(jobId);
}

void PurrMoViewModel::removeQueuedJob(qint64 jobId) {
    if (m_renderController && m_renderController->removeQueuedJob(jobId)) {
        setSnackbar(QStringLiteral("Removed from queue."));
    }
}

void PurrMoViewModel::saveClipToGallery(qint64 clipId) {
    if (!m_repository) return;
    const SlowMoClip clip = m_repository->getClipById(clipId);
    if (clip.id <= 0) return;

    QString savedPath;
    if (MediaExportHelper::saveToLinuxGallery(clip.filePath, clip.title, &savedPath)) {
        m_repository->markSavedToGallery(clip.id);
        SlowMoClip updated = clip;
        updated.savedToGallery = true;
        if (m_renderController) m_renderController->updateClipInCompletedState(updated);
        setSnackbar(QStringLiteral("Saved to Videos/PurrMo!"));
    } else {
        setSnackbar(QStringLiteral("Could not save to Videos/PurrMo."));
    }
}

void PurrMoViewModel::copyClipToClipboard(const QString &filePath) {
    MediaExportHelper::copyClipToClipboard(filePath);
    setSnackbar(QStringLiteral("Video file copied to clipboard!"));
}

void PurrMoViewModel::revealInFileManager(const QString &filePath) {
    if (MediaExportHelper::revealInFileManager(filePath)) {
        setSnackbar(QStringLiteral("Opened clip location in file manager."));
    }
}

void PurrMoViewModel::openInDefaultPlayer(const QString &filePath) {
    MediaExportHelper::openInDefaultPlayer(filePath);
}

void PurrMoViewModel::renameClip(qint64 clipId, const QString &newTitle) {
    if (!m_repository) return;
    if (m_repository->renameClip(clipId, newTitle)) {
        SlowMoClip updated = m_repository->getClipById(clipId);
        if (m_renderController) m_renderController->updateClipInCompletedState(updated);
        setSnackbar(QStringLiteral("Clip renamed."));
    }
}

void PurrMoViewModel::deleteClip(qint64 clipId) {
    if (!m_repository) return;
    const SlowMoClip clip = m_repository->getClipById(clipId);
    if (clip.id <= 0) return;
    m_repository->deleteClip(clip);
    if (m_renderController) m_renderController->clearCompletedClipIfMatches(clipId);
    if (m_cachedRenderState.phase == RenderLifecyclePhase::Completed &&
        m_cachedRenderState.completedClip.id == clipId) {
        m_previewMode = 0;
        emit uiStateChanged();
    }
    setSnackbar(QStringLiteral("Clip deleted."));
}

void PurrMoViewModel::openClipDetailInGallery(qint64 clipId) {
    m_pendingDetailClipId = clipId;
    m_activeTab = 1;
    emit navigationChanged();
}

void PurrMoViewModel::clearPendingDetailClip() {
    if (m_pendingDetailClipId == 0) return;
    m_pendingDetailClipId = 0;
    emit navigationChanged();
}

void PurrMoViewModel::toggleDarkTheme() {
    m_darkThemeEnabled = !m_darkThemeEnabled;
    emit uiStateChanged();
}

void PurrMoViewModel::consumeSnackbar() {
    if (m_snackbarMessage.isEmpty()) return;
    m_snackbarMessage.clear();
    emit snackbarChanged();
}

QString PurrMoViewModel::formatDuration(qint64 ms) const {
    const qint64 totalTenths = std::max<qint64>(0, ms) / 100;
    const qint64 seconds = totalTenths / 10;
    const qint64 tenths = totalTenths % 10;
    if (seconds >= 60) {
        const qint64 mins = seconds / 60;
        const qint64 remSecs = seconds % 60;
        return QStringLiteral("%1:%2.%3")
            .arg(mins)
            .arg(remSecs, 2, 10, QLatin1Char('0'))
            .arg(tenths);
    }
    return QStringLiteral("%1.%2s").arg(seconds).arg(tenths);
}

QString PurrMoViewModel::formatTrimTimestamp(qint64 ms) const {
    const qint64 totalTenths = std::llround(static_cast<double>(std::max<qint64>(0, ms)) / 100.0);
    const qint64 tenths = totalTenths % 10;
    const qint64 totalSecs = totalTenths / 10;
    const qint64 hrs = totalSecs / 3600;
    const qint64 mins = (totalSecs % 3600) / 60;
    const qint64 secs = totalSecs % 60;
    if (hrs > 0) {
        return QStringLiteral("%1:%2:%3.%4")
            .arg(hrs)
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'))
            .arg(tenths);
    }
    return QStringLiteral("%1:%2.%3")
        .arg(mins)
        .arg(secs, 2, 10, QLatin1Char('0'))
        .arg(tenths);
}

std::optional<qint64> PurrMoViewModel::parseTrimTimestamp(const QString &text) {
    QString s = text.trimmed();
    if (s.isEmpty() || s.startsWith(QLatin1Char('-'))) return std::nullopt;
    s.replace(QLatin1Char(','), QLatin1Char('.'));

    if (!s.contains(QLatin1Char(':'))) {
        if (s.endsWith(QLatin1Char('s'), Qt::CaseInsensitive)) {
            s.chop(1);
            s = s.trimmed();
        }
        bool ok = false;
        const double sec = s.toDouble(&ok);
        if (!ok || !std::isfinite(sec) || sec < 0.0) return std::nullopt;
        return std::llround(sec * 1000.0);
    }

    const QStringList parts = s.split(QLatin1Char(':'));
    if (parts.size() == 2) {
        bool okM = false;
        bool okS = false;
        const qint64 mins = parts[0].trimmed().toLongLong(&okM);
        const double secs = parts[1].trimmed().toDouble(&okS);
        if (!okM || !okS || mins < 0 || !std::isfinite(secs) || secs < 0.0) return std::nullopt;
        return mins * 60'000LL + std::llround(secs * 1000.0);
    }
    if (parts.size() == 3) {
        bool okH = false;
        bool okM = false;
        bool okS = false;
        const qint64 hrs = parts[0].trimmed().toLongLong(&okH);
        const qint64 mins = parts[1].trimmed().toLongLong(&okM);
        const double secs = parts[2].trimmed().toDouble(&okS);
        if (!okH || !okM || !okS || hrs < 0 || mins < 0 || !std::isfinite(secs) || secs < 0.0) {
            return std::nullopt;
        }
        return hrs * 3'600'000LL + mins * 60'000LL + std::llround(secs * 1000.0);
    }
    return std::nullopt;
}

std::optional<int> PurrMoViewModel::parseCustomFps(const QString &text) {
    QString s = text.trimmed();
    if (s.endsWith(QStringLiteral("fps"), Qt::CaseInsensitive)) {
        s.chop(3);
    } else if (s.endsWith(QStringLiteral("hz"), Qt::CaseInsensitive)) {
        s.chop(2);
    }
    s = s.trimmed();
    if (s.isEmpty()) return std::nullopt;
    bool ok = false;
    const double val = s.toDouble(&ok);
    if (!ok || !std::isfinite(val) || val <= 0.0) return std::nullopt;
    return std::clamp(static_cast<int>(std::llround(val)), 15, 360);
}

QString PurrMoViewModel::formatClipDate(qint64 createdAtMs) const {
    return QDateTime::fromMSecsSinceEpoch(createdAtMs).toString(QStringLiteral("MMM d"));
}

void PurrMoViewModel::onControllerRenderStateChanged() {
    if (!m_renderController) return;
    const bool prevRendering = isRendering();
    m_cachedRenderState = m_renderController->renderState();
    const bool nowCompleted = (m_cachedRenderState.phase == RenderLifecyclePhase::Completed);
    const bool becameCompleted = nowCompleted && !m_wasCompletedBefore;
    m_wasCompletedBefore = nowCompleted;

    if (becameCompleted) {
        m_previewMode = 1; // Switch cleanly to PurrMo Result!
        if (m_cachedRenderState.wasFpsHardwareCapped()) {
            setSnackbar(QStringLiteral("Hardware capped %1 fps \u2192 %2 fps at %3\u00D7%4 to keep video razor sharp.")
                            .arg(m_cachedRenderState.requestedFps)
                            .arg(m_cachedRenderState.completedClip.fps)
                            .arg(m_cachedRenderState.completedClip.width)
                            .arg(m_cachedRenderState.completedClip.height));
        }
    }
    if (m_cachedRenderState.phase != RenderLifecyclePhase::Rendering) {
        m_isRenderDialogMinimized = false;
        m_userRequestedPlayDuringRender = false;
    }

    emit renderChanged();
    if (becameCompleted || prevRendering != isRendering()) {
        emit uiStateChanged();
        emit previewPolicyChanged();
    }
}

void PurrMoViewModel::onControllerQueueSnapshotChanged() {
    if (!m_renderController) return;
    m_cachedQueue = m_renderController->queueSnapshot();
    emit queueChanged();
}

void PurrMoViewModel::reloadSavedClips() {
    if (!m_repository) return;
    m_savedClips = m_repository->getAllClips();
    emit clipsChanged();
}

void PurrMoViewModel::setSnackbar(const QString &msg) {
    m_snackbarMessage = msg;
    emit snackbarChanged();
}

} // namespace purrmo
