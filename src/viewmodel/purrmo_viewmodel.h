#pragma once

#include "engine/device_hardware_inspector.h"
#include "models/purrmo_types.h"
#include "service/render_controller.h"
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

class QWindow;

namespace purrmo {

class ClipRepository;
class PortalFilePicker;

class PurrMoViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool darkThemeEnabled READ darkThemeEnabled NOTIFY uiStateChanged)
    Q_PROPERTY(int activeTab READ activeTab WRITE setActiveTab NOTIFY navigationChanged)
    Q_PROPERTY(bool showQueueSheet READ showQueueSheet WRITE setShowQueueSheet NOTIFY navigationChanged)
    Q_PROPERTY(qint64 pendingDetailClipId READ pendingDetailClipId NOTIFY navigationChanged)
    Q_PROPERTY(QString snackbarMessage READ snackbarMessage NOTIFY snackbarChanged)

    Q_PROPERTY(bool hasSourceVideo READ hasSourceVideo NOTIFY uiStateChanged)
    Q_PROPERTY(QString sourceVideoPath READ sourceVideoPath NOTIFY uiStateChanged)
    Q_PROPERTY(QUrl sourceVideoUrl READ sourceVideoUrl NOTIFY uiStateChanged)
    Q_PROPERTY(QString sourceDisplayName READ sourceDisplayName NOTIFY uiStateChanged)
    Q_PROPERTY(qint64 sourceDurationMs READ sourceDurationMs NOTIFY uiStateChanged)
    Q_PROPERTY(int sourceDisplayWidth READ sourceDisplayWidth NOTIFY uiStateChanged)
    Q_PROPERTY(int sourceDisplayHeight READ sourceDisplayHeight NOTIFY uiStateChanged)
    Q_PROPERTY(int sourceFps READ sourceFps NOTIFY uiStateChanged)
    Q_PROPERTY(bool sourceHasAudio READ sourceHasAudio NOTIFY uiStateChanged)
    Q_PROPERTY(int sourceAudioTrackCount READ sourceAudioTrackCount NOTIFY uiStateChanged)
    Q_PROPERTY(int sourceSubtitleTrackCount READ sourceSubtitleTrackCount NOTIFY uiStateChanged)
    Q_PROPERTY(QStringList filmstripThumbs READ filmstripThumbs NOTIFY uiStateChanged)
    Q_PROPERTY(QString firstFilmstripThumb READ firstFilmstripThumb NOTIFY uiStateChanged)

    Q_PROPERTY(bool isLoadingVideo READ isLoadingVideo NOTIFY uiStateChanged)
    Q_PROPERTY(bool isGeneratingSample READ isGeneratingSample NOTIFY uiStateChanged)
    Q_PROPERTY(qint64 trimStartMs READ trimStartMs NOTIFY uiStateChanged)
    Q_PROPERTY(qint64 trimEndMs READ trimEndMs NOTIFY uiStateChanged)
    Q_PROPERTY(qint64 trimmedDurationMs READ trimmedDurationMs NOTIFY uiStateChanged)
    Q_PROPERTY(qint64 projectedOutputDurationMs READ projectedOutputDurationMs NOTIFY uiStateChanged)

    Q_PROPERTY(int speedPresetIndex READ speedPresetIndex NOTIFY uiStateChanged)
    Q_PROPERTY(int targetFpsPresetIndex READ targetFpsPresetIndex NOTIFY uiStateChanged)
    Q_PROPERTY(int smoothnessPresetIndex READ smoothnessPresetIndex NOTIFY uiStateChanged)
    Q_PROPERTY(int outputQualityIndex READ outputQualityIndex NOTIFY uiStateChanged)
    Q_PROPERTY(bool muteAudio READ muteAudio NOTIFY uiStateChanged)
    Q_PROPERTY(int previewMode READ previewMode NOTIFY uiStateChanged)

    Q_PROPERTY(int resolvedTargetFps READ resolvedTargetFps NOTIFY uiStateChanged)
    Q_PROPERTY(int customFps READ customFps NOTIFY uiStateChanged)
    Q_PROPERTY(int projectedOutWidth READ projectedOutWidth NOTIFY uiStateChanged)
    Q_PROPERTY(int projectedOutHeight READ projectedOutHeight NOTIFY uiStateChanged)
    Q_PROPERTY(int currentMaxHardwareFps READ currentMaxHardwareFps NOTIFY uiStateChanged)
    Q_PROPERTY(bool isSpeedFpsBoostOnly READ isSpeedFpsBoostOnly NOTIFY uiStateChanged)
    Q_PROPERTY(QString speedPresetLabel READ speedPresetLabel NOTIFY uiStateChanged)
    Q_PROPERTY(QString outputQualityDisplayName READ outputQualityDisplayName NOTIFY uiStateChanged)
    Q_PROPERTY(QString primaryCtaLabel READ primaryCtaLabel NOTIFY uiStateChanged)

    Q_PROPERTY(bool isRendering READ isRendering NOTIFY renderChanged)
    Q_PROPERTY(bool isRenderCompleted READ isRenderCompleted NOTIFY renderChanged)
    Q_PROPERTY(bool isRenderError READ isRenderError NOTIFY renderChanged)
    Q_PROPERTY(QString renderErrorMessage READ renderErrorMessage NOTIFY renderChanged)
    Q_PROPERTY(bool isRenderDialogMinimized READ isRenderDialogMinimized NOTIFY uiStateChanged)
    Q_PROPERTY(bool suspendPreviewDecoder READ suspendPreviewDecoder NOTIFY previewPolicyChanged)
    Q_PROPERTY(QString suspendedPreviewBadge READ suspendedPreviewBadge NOTIFY previewPolicyChanged)
    Q_PROPERTY(bool canResumeSuspendedPreview READ canResumeSuspendedPreview NOTIFY previewPolicyChanged)

    Q_PROPERTY(QVariantMap renderProgress READ renderProgress NOTIFY renderChanged)
    Q_PROPERTY(QVariantMap completedClip READ completedClip NOTIFY renderChanged)
    Q_PROPERTY(QVariantMap hardwareProfile READ hardwareProfile NOTIFY hardwareChanged)
    Q_PROPERTY(QVariantList fpsPresetInfos READ fpsPresetInfos NOTIFY uiStateChanged)
    Q_PROPERTY(QVariantMap queueSnapshot READ queueSnapshot NOTIFY queueChanged)
    Q_PROPERTY(QVariantList savedClips READ savedClips NOTIFY clipsChanged)
    Q_PROPERTY(int savedClipsCount READ savedClipsCount NOTIFY clipsChanged)

public:
    explicit PurrMoViewModel(
        ClipRepository *repository,
        RenderController *renderController,
        PortalFilePicker *filePicker,
        QObject *parent = nullptr);

    bool darkThemeEnabled() const { return m_darkThemeEnabled; }
    int activeTab() const { return m_activeTab; }
    void setActiveTab(int tab);
    bool showQueueSheet() const { return m_showQueueSheet; }
    void setShowQueueSheet(bool show);
    qint64 pendingDetailClipId() const { return m_pendingDetailClipId; }
    QString snackbarMessage() const { return m_snackbarMessage; }

    bool hasSourceVideo() const { return m_sourceVideo.isValid(); }
    QString sourceVideoPath() const { return m_sourceVideo.filePath; }
    QUrl sourceVideoUrl() const { return m_sourceVideo.isValid() ? QUrl::fromLocalFile(m_sourceVideo.filePath) : QUrl(); }
    QString sourceDisplayName() const { return m_sourceVideo.displayName; }
    qint64 sourceDurationMs() const { return m_sourceVideo.durationMs; }
    int sourceDisplayWidth() const { return m_sourceVideo.displayWidth(); }
    int sourceDisplayHeight() const { return m_sourceVideo.displayHeight(); }
    int sourceFps() const { return m_sourceVideo.fps; }
    bool sourceHasAudio() const { return m_sourceVideo.hasAudio; }
    int sourceAudioTrackCount() const { return m_sourceVideo.audioTrackCount; }
    int sourceSubtitleTrackCount() const { return m_sourceVideo.subtitleTrackCount; }
    QStringList filmstripThumbs() const;
    QString firstFilmstripThumb() const;

    bool isLoadingVideo() const { return m_isLoadingVideo; }
    bool isGeneratingSample() const { return m_isGeneratingSample; }
    qint64 trimStartMs() const { return m_trimStartMs; }
    qint64 trimEndMs() const { return m_trimEndMs; }
    qint64 trimmedDurationMs() const { return std::max<qint64>(0, m_trimEndMs - m_trimStartMs); }
    qint64 projectedOutputDurationMs() const;

    int speedPresetIndex() const { return static_cast<int>(m_speedPreset); }
    int targetFpsPresetIndex() const { return static_cast<int>(m_targetFpsPreset); }
    int smoothnessPresetIndex() const { return static_cast<int>(m_smoothnessPreset); }
    int outputQualityIndex() const { return static_cast<int>(m_outputQuality); }
    bool muteAudio() const { return m_muteAudio; }
    int previewMode() const { return m_previewMode; }

    int resolvedTargetFps() const;
    int customFps() const { return m_customFps; }
    int projectedOutWidth() const;
    int projectedOutHeight() const;
    int currentMaxHardwareFps() const;
    bool isSpeedFpsBoostOnly() const { return speedPresetInfo(m_speedPreset).isFpsBoostOnly; }
    QString speedPresetLabel() const { return speedPresetInfo(m_speedPreset).label; }
    QString outputQualityDisplayName() const { return outputQualityInfo(m_outputQuality).displayName; }
    QString primaryCtaLabel() const;

    bool isRendering() const { return m_cachedRenderState.phase == RenderLifecyclePhase::Rendering; }
    bool isRenderCompleted() const { return m_cachedRenderState.phase == RenderLifecyclePhase::Completed; }
    bool isRenderError() const { return m_cachedRenderState.phase == RenderLifecyclePhase::Error; }
    QString renderErrorMessage() const { return m_cachedRenderState.errorMessage; }
    bool isRenderDialogMinimized() const { return m_isRenderDialogMinimized; }
    bool suspendPreviewDecoder() const;
    QString suspendedPreviewBadge() const;
    bool canResumeSuspendedPreview() const;

    QVariantMap renderProgress() const;
    QVariantMap completedClip() const;
    QVariantMap hardwareProfile() const;
    QVariantList fpsPresetInfos() const;
    QVariantMap queueSnapshot() const;
    QVariantList savedClips() const;
    int savedClipsCount() const { return static_cast<int>(m_savedClips.size()); }

    Q_INVOKABLE void pickVideo(QWindow *window = nullptr);
    Q_INVOKABLE void loadVideoFromPathOrUrl(const QString &pathOrUrl, bool fromExternalOpen = false);
    Q_INVOKABLE void loadSampleCatClip();
    Q_INVOKABLE void updateTrimRange(qint64 startMs, qint64 endMs);
    Q_INVOKABLE void setTrimStartInput(const QString &text);
    Q_INVOKABLE void setTrimEndInput(const QString &text);
    Q_INVOKABLE void selectSpeedPreset(int index);
    Q_INVOKABLE void selectTargetFps(int index);
    Q_INVOKABLE void setCustomFps(int fps);
    Q_INVOKABLE void setCustomFpsInput(const QString &text);
    Q_INVOKABLE void selectSmoothnessPreset(int index);
    Q_INVOKABLE void selectOutputQuality(int index);
    Q_INVOKABLE void setMuteAudio(bool muted);
    Q_INVOKABLE void setPreviewMode(int mode);
    Q_INVOKABLE void clearSourceVideo();

    Q_INVOKABLE void startRender();
    Q_INVOKABLE void minimizeRenderDialog();
    Q_INVOKABLE void expandRenderDialog();
    Q_INVOKABLE void cancelRender();
    Q_INVOKABLE void cancelAllRenders();
    Q_INVOKABLE void dismissRenderError();
    Q_INVOKABLE void resumeSuspendedPreview();

    Q_INVOKABLE void moveQueuedJobUp(qint64 jobId);
    Q_INVOKABLE void moveQueuedJobDown(qint64 jobId);
    Q_INVOKABLE void moveQueuedJobToNext(qint64 jobId);
    Q_INVOKABLE void removeQueuedJob(qint64 jobId);

    Q_INVOKABLE void saveClipToGallery(qint64 clipId);
    Q_INVOKABLE void copyClipToClipboard(const QString &filePath);
    Q_INVOKABLE void revealInFileManager(const QString &filePath);
    Q_INVOKABLE void openInDefaultPlayer(const QString &filePath);
    Q_INVOKABLE void renameClip(qint64 clipId, const QString &newTitle);
    Q_INVOKABLE void deleteClip(qint64 clipId);

    Q_INVOKABLE void openClipDetailInGallery(qint64 clipId);
    Q_INVOKABLE void clearPendingDetailClip();
    Q_INVOKABLE void toggleDarkTheme();
    Q_INVOKABLE void consumeSnackbar();
    Q_INVOKABLE QString formatDuration(qint64 ms) const;
    Q_INVOKABLE QString formatTrimTimestamp(qint64 ms) const;
    Q_INVOKABLE QString formatClipDate(qint64 createdAtMs) const;

    static std::optional<qint64> parseTrimTimestamp(const QString &text);
    static std::optional<int> parseCustomFps(const QString &text);

signals:
    void uiStateChanged();
    void renderChanged();
    void queueChanged();
    void clipsChanged();
    void hardwareChanged();
    void navigationChanged();
    void snackbarChanged();
    void previewPolicyChanged();
    void fallbackFileDialogRequested();

private slots:
    void onControllerRenderStateChanged();
    void onControllerQueueSnapshotChanged();
    void reloadSavedClips();

private:
    void setSnackbar(const QString &msg);
    static QVariantMap clipToMap(const SlowMoClip &clip);
    static QVariantMap progressToMap(const RenderProgress &p);

    ClipRepository *m_repository = nullptr;
    RenderController *m_renderController = nullptr;
    PortalFilePicker *m_filePicker = nullptr;

    bool m_darkThemeEnabled = false;
    int m_activeTab = 0; // 0 = Studio, 1 = My Clips
    bool m_showQueueSheet = false;
    qint64 m_pendingDetailClipId = 0;
    QString m_snackbarMessage;

    VideoMetadata m_sourceVideo;
    bool m_isLoadingVideo = false;
    bool m_isGeneratingSample = false;
    qint64 m_trimStartMs = 0;
    qint64 m_trimEndMs = 0;

    SpeedPreset m_speedPreset = SpeedPreset::Quarter;
    TargetFpsPreset m_targetFpsPreset = TargetFpsPreset::MatchSource;
    int m_customFps = 144;
    SmoothnessPreset m_smoothnessPreset = SmoothnessPreset::Balanced;
    OutputQualityPreset m_outputQuality = OutputQualityPreset::Original;
    bool m_muteAudio = true;
    int m_previewMode = 0; // 0 = Original, 1 = PurrMo
    bool m_isRenderDialogMinimized = false;
    bool m_userRequestedPlayDuringRender = false;

    bool m_hasHardwareProfile = false;
    DeviceHardwareProfile m_hardwareProfile;

    ControllerRenderState m_cachedRenderState;
    bool m_wasCompletedBefore = false;
    RenderQueueSnapshot m_cachedQueue;
    std::vector<SlowMoClip> m_savedClips;
};

} // namespace purrmo
