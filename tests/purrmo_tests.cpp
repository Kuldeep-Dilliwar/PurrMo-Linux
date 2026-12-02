#include <QtTest>

#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <atomic>
#include <cmath>
#include <vector>

#include "data/clip_repository.h"
#include "engine/cpu_optical_flow_engine.h"
#include "engine/cuda_optical_flow.cuh"
#include "engine/device_hardware_inspector.h"
#include "engine/gl_compute_warp_engine.h"
#include "engine/media_export_helper.h"
#include "engine/sample_cat_clip_generator.h"
#include "engine/slowmo_video_processor.h"
#include "engine/video_warp_engine.h"
#include "models/frame_rate_scheduler.h"
#include "models/output_resolution_helper.h"
#include "models/purrmo_types.h"
#include "models/render_progress_tracker.h"
#include "models/render_queue_operations.h"
#include "service/portal_file_picker.h"
#include "service/render_controller.h"
#include "ui/rounded_image_item.h"
#include "viewmodel/purrmo_viewmodel.h"

extern "C" {
#include <libavformat/avformat.h>
}

using namespace purrmo;

namespace {

struct ScopedEnvVar {
    QByteArray key;
    QByteArray prevValue;
    bool hadPrev = false;

    ScopedEnvVar(const char *k, const char *v) : key(k) {
        hadPrev = qEnvironmentVariableIsSet(k);
        if (hadPrev) prevValue = qgetenv(k);
        qputenv(k, v);
    }

    ~ScopedEnvVar() {
        if (hadPrev) {
            qputenv(key.constData(), prevValue);
        } else {
            qunsetenv(key.constData());
        }
    }
};

void buildSyntheticMotionBlobs(int w, int h, float shiftX, float shiftY, std::vector<float> &prev, std::vector<float> &curr) {
    prev.resize(static_cast<size_t>(w) * h);
    curr.resize(static_cast<size_t>(w) * h);
    const float cx = static_cast<float>(w) * 0.5f;
    const float cy = static_cast<float>(h) * 0.5f;
    constexpr float sigmaSq = 120.0f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float dx0 = x - cx;
            const float dy0 = y - cy;
            prev[y * w + x] = 255.0f * std::exp(-(dx0 * dx0 + dy0 * dy0) / (2.0f * sigmaSq));

            const float dx1 = x - (cx + shiftX);
            const float dy1 = y - (cy + shiftY);
            curr[y * w + x] = 255.0f * std::exp(-(dx1 * dx1 + dy1 * dy1) / (2.0f * sigmaSq));
        }
    }
}

void verifyFlowCenter(const FlowField &flow) {
    QVERIFY(flow.width > 0 && flow.height > 0);
    QCOMPARE(static_cast<int>(flow.data.size()), flow.width * flow.height * 2);
    const int centerIdx = ((flow.height / 2) * flow.width + (flow.width / 2)) * 2;
    const float estDx = flow.data[centerIdx];
    const float estDy = flow.data[centerIdx + 1];

    QVERIFY2(std::isfinite(estDx) && estDx > 1.8f && estDx < 6.8f,
             qPrintable(QString("Expected dx ~4.0, got %1").arg(estDx)));
    QVERIFY2(std::isfinite(estDy) && estDy < -0.6f && estDy > -4.2f,
             qPrintable(QString("Expected dy ~-2.0, got %1").arg(estDy)));
}

} // namespace

class PurrMoTests : public QObject {
    Q_OBJECT

private slots:
    // 1a. DenseOpticalFlowTest (NVIDIA CUDA GPU when built & present)
    void cudaDenseOpticalFlowRecoversGaussianBlobMotion() {
#if PURRMO_HAS_CUDA
        const auto cuda = probeCudaDevice();
        if (!cuda.available) {
            QSKIP("No NVIDIA CUDA device present on this machine");
        }
        std::vector<float> prev, curr;
        buildSyntheticMotionBlobs(96, 96, 4.0f, -2.0f, prev, curr);
        const FlowField flow = computeOpticalFlowCuda(
            prev.data(), curr.data(), 96, 96, SmoothnessPreset::Balanced);
        verifyFlowCenter(flow);
#else
        QSKIP("Built without CUDA Toolkit (PURRMO_HAS_CUDA=0)");
#endif
    }

    // 1b. DenseOpticalFlowTest (Universal OpenGL 4.3 Compute Shader across AMD/Intel/NVIDIA)
    void openGlComputeOpticalFlowRecoversGaussianBlobMotion() {
        const auto glInfo = probeGlComputeDevice();
        if (!glInfo.available) {
            QSKIP("Hardware OpenGL 4.3+ compute shader context unavailable in this environment");
        }
        std::vector<float> prev, curr;
        buildSyntheticMotionBlobs(96, 96, 4.0f, -2.0f, prev, curr);
        const FlowField flow = computeOpticalFlowGl(
            prev.data(), curr.data(), 96, 96, SmoothnessPreset::Balanced);
        verifyFlowCenter(flow);
    }

    // 1c. DenseOpticalFlowTest (Portable Multi-Core C++ CPU DIS fallback)
    void cpuOpticalFlowRecoversGaussianBlobMotion() {
        std::vector<float> prev, curr;
        buildSyntheticMotionBlobs(96, 96, 4.0f, -2.0f, prev, curr);
        const FlowField flow = computeOpticalFlowCpu(
            prev.data(), curr.data(), 96, 96, SmoothnessPreset::Balanced);
        verifyFlowCenter(flow);
    }

    // 2. OutputResolutionHelperTest
    void outputResolutionPreservesNativeAndClampsCorrectly() {
        QCOMPARE(OutputResolutionHelper::resolveWorkingDimensions(1920, 1080, OutputQualityPreset::Original),
                 std::make_pair(1920, 1080));
        QCOMPARE(OutputResolutionHelper::resolveWorkingDimensions(3840, 2160, OutputQualityPreset::Original),
                 std::make_pair(3840, 2160));
        QCOMPARE(OutputResolutionHelper::resolveWorkingDimensions(640, 480, OutputQualityPreset::Original),
                 std::make_pair(640, 480));
        QCOMPARE(OutputResolutionHelper::resolveWorkingDimensions(3840, 2160, OutputQualityPreset::FullHd),
                 std::make_pair(1920, 1080));

        auto [cw, ch] = OutputResolutionHelper::resolveWorkingDimensions(1920, 1080, OutputQualityPreset::Compact, 2);
        QCOMPARE(cw, 720);
        QCOMPARE(ch, 406);
        QCOMPARE(cw % 2, 0);
        QCOMPARE(ch % 2, 0);

        QCOMPARE(OutputResolutionHelper::resolveDisplayDimensions(1920, 1080, 90, OutputQualityPreset::Original),
                 std::make_pair(1080, 1920));
        QCOMPARE(OutputResolutionHelper::resolveDisplayDimensions(1920, 1080, 270, OutputQualityPreset::Original),
                 std::make_pair(1080, 1920));

        const int origRate = OutputResolutionHelper::resolveTargetBitRate(
            1920, 1080, 30, OutputQualityPreset::Original, 24'000'000);
        QVERIFY(origRate >= 24'000'000);
        QVERIFY(origRate <= 80'000'000);

        // Original quality 720p @ 240fps retains full 0.30 bpp bitrate target (~66.4 Mbps, no quality reduction)
        const int boost720pRate = OutputResolutionHelper::resolveTargetBitRate(
            1280, 720, 240, OutputQualityPreset::Original, 2'800'000);
        QVERIFY(boost720pRate >= 60'000'000 && boost720pRate <= 80'000'000);
    }

    // 3. FrameRateSchedulerTest
    void frameRateSchedulerHandlesBoostSlowMoAndAudioLock() {
        FrameRateScheduler s30to60(1.0f, 60);
        std::vector<ScheduledFrame> out{s30to60.onFirstSourceFrame(0)};
        for (int i = 1; i <= 30; ++i) {
            auto step = s30to60.onNextSourceFrame((i * 1'000'000LL) / 30LL);
            out.insert(out.end(), step.begin(), step.end());
        }
        QCOMPARE(static_cast<int>(out.size()), 61);
        QCOMPARE(out.front().presentationTimeUs, 0LL);
        QCOMPARE(out.back().presentationTimeUs, 1'000'000LL);
        QVERIFY(FrameRateScheduler::requiresOpticalFlow(out));

        FrameRateScheduler sHalf60(0.5f, 60);
        std::vector<ScheduledFrame> outHalf{sHalf60.onFirstSourceFrame(0)};
        for (int i = 1; i <= 30; ++i) {
            auto step = sHalf60.onNextSourceFrame((i * 1'000'000LL) / 30LL);
            outHalf.insert(outHalf.end(), step.begin(), step.end());
        }
        QCOMPARE(static_cast<int>(outHalf.size()), 121);
        QCOMPARE(outHalf.back().presentationTimeUs, 2'000'000LL);

        QCOMPARE(FrameRateScheduler::resolveSafeOutputFps(30, TargetFpsPreset::Fps240, 120), 120);
        QCOMPARE(FrameRateScheduler::resolveSafeOutputFps(30, TargetFpsPreset::Fps240, 240), 240);
        QCOMPARE(FrameRateScheduler::resolveSafeOutputFps(30, TargetFpsPreset::Custom, 240, 144), 144);
        QCOMPARE(FrameRateScheduler::resolveSafeOutputFps(30, TargetFpsPreset::Custom, 120, 144), 120);

        QCOMPARE(badgeLabelForClip(1.0f, 60), QString("60fps"));
        QCOMPARE(badgeLabelForClip(0.25f, 30), QString("0.25x"));

        QVERIFY(!FrameRateScheduler::shiftPassthroughAudioPtsUs(1'950'000, 2'000'000, 1'500'000, -1).has_value());
        QCOMPARE(FrameRateScheduler::shiftPassthroughAudioPtsUs(2'012'000, 2'000'000, 1'500'000, -1).value(), 12'000LL);
        QCOMPARE(FrameRateScheduler::resolveStretchedAudioOutFrames(48'000, 48'000, 0.5f, 2'040'000), 97'920);

        // Corrupted giant PTS jump between 2 consecutive frames must clamp to <= 2s (<= 480 frames @ 240fps)
        FrameRateScheduler sJump(1.0f, 240);
        sJump.onFirstSourceFrame(0);
        auto jumpFrames = sJump.onNextSourceFrame(600'000'000LL);
        QVERIFY(jumpFrames.size() <= 485);
    }

    // 4. RenderProgressTrackerTest
    void renderProgressTrackerIsMonotonicAndFormatsEta() {
        RenderProgressTracker tracker(2'000, 12'000, false);
        const auto first = tracker.onVideoFrame(2'000'000, 1, 300, 40);
        QCOMPARE(first.fraction, 0.0f);
        QCOMPARE(first.estimatedRemainingMs, -1LL);

        float prevFrac = 0.0f;
        for (int i = 0; i < 240; ++i) {
            const qint64 pts = 2'000'000LL + (i * 10'000'000LL) / 239LL;
            const auto u = tracker.onVideoFrame(pts, i + 1, 600, (i + 1) * 50);
            QVERIFY(u.fraction >= prevFrac);
            prevFrac = u.fraction;
        }
        QVERIFY(std::abs(prevFrac - 0.97f) < 0.002f);
        QCOMPARE(tracker.onFinalizing(12'200).fraction, 0.98f);
        QCOMPARE(tracker.onCompleted().fraction, 1.0f);

        QVERIFY(RenderProgressTracker::formatEtaShort(-1).isEmpty());
        QCOMPARE(RenderProgressTracker::formatEtaShort(400), QString("<1s left"));
        QCOMPARE(RenderProgressTracker::formatEtaShort(12'100), QString("~12s left"));
        QCOMPARE(RenderProgressTracker::formatEtaShort(65'000), QString("~1m 05s left"));
    }

    // 5. RenderQueueOperationsTest
    void renderQueueOperationsReorderCleanly() {
        std::vector<int> list{10, 20, 30, 40};
        list = RenderQueueOperations::moveUp(list, [](int x) { return x == 30; });
        QCOMPARE(list, (std::vector<int>{10, 30, 20, 40}));
        list = RenderQueueOperations::moveToTop(list, [](int x) { return x == 40; });
        QCOMPARE(list, (std::vector<int>{40, 10, 30, 20}));
        list = RenderQueueOperations::moveDown(list, [](int x) { return x == 40; });
        QCOMPARE(list, (std::vector<int>{10, 40, 30, 20}));
        list = RenderQueueOperations::removeMatching(list, [](int x) { return x == 30; });
        QCOMPARE(list, (std::vector<int>{10, 40, 20}));
    }

    // 6. DeviceHardwareInspectorTest & PreviewHardwarePolicy
    void hardwareInspectorAndPreviewPolicy() {
        const auto profile = DeviceHardwareInspector::inspect();
        QVERIFY(!profile.encoderName.isEmpty());
        QVERIFY(!profile.gpuRenderer.isEmpty());
        QVERIFY(!profile.warpEngineShortTag.isEmpty());
        QVERIFY(!profile.cudaVersionLabel.isEmpty());
        QVERIFY(profile.cpuCoreCount >= 1);
        if (profile.isFullyHardwareAccelerated()) {
            QCOMPARE(profile.encoderAcceleration, AccelerationMode::Hardware);
            QCOMPARE(profile.gpuAcceleration, AccelerationMode::Hardware);
        }
        QVERIFY(profile.tier720p.isSupported);
        QVERIFY(profile.tier1080p.isSupported);

        QCOMPARE(resolvePreviewDecoderMode(false, false, false), PreviewDecoderMode::ActivePlayback);
        QCOMPARE(resolvePreviewDecoderMode(true, false, true), PreviewDecoderMode::ReleasedForRenderModal);
        QCOMPARE(resolvePreviewDecoderMode(true, true, false), PreviewDecoderMode::ReleasedPausedUntilTap);
        QCOMPARE(resolvePreviewDecoderMode(true, true, true), PreviewDecoderMode::ActivePlayback);
    }

    // 7. End-to-End Sample Cat Clip Generation + Real NVIDIA CUDA Optical Flow + NVENC Render + SQLite Repository
    void endToEndSampleCatClipCudaRender() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString samplePath = SampleCatClipGenerator::getOrCreateSampleClip(tempDir.path());
        QVERIFY2(!samplePath.isEmpty() && QFileInfo::exists(samplePath), "Sample cat MP4 generation failed");

        const VideoMetadata meta = MediaExportHelper::inspectVideo(samplePath, tempDir.path());
        QCOMPARE(meta.width, 480);
        QCOMPARE(meta.height, 640);
        QCOMPARE(meta.fps, 30);
        QVERIFY(meta.durationMs >= 1800);
        QCOMPARE(meta.filmstripThumbPaths.size(), 8);

        const QString outMp4 = tempDir.filePath("rendered_slowmo.mp4");
        const QString outThumb = tempDir.filePath("rendered_thumb.jpg");

        ProcessVideoRequest req;
        req.inputPath = samplePath;
        req.outputFilePath = outMp4;
        req.thumbnailFilePath = outThumb;
        req.tempDir = tempDir.path();
        req.trimStartMs = 0;
        req.trimEndMs = meta.durationMs;
        req.speedPreset = SpeedPreset::Half; // 0.5x slow-mo at 60fps
        req.smoothnessPreset = SmoothnessPreset::Fast;
        req.outputQuality = OutputQualityPreset::Original;
        req.targetFpsPreset = TargetFpsPreset::Fps60;
        req.muteAudio = false; // Source has no audio track: verifies direct MP4 output without spurious temp rename

        std::atomic<bool> cancelled{false};
        float lastFrac = -1.0f;
        QString err;
        const RenderResult res = SlowMoVideoProcessor::processVideo(
            req, cancelled,
            [&](const RenderProgress &p) {
                QVERIFY(p.fraction >= lastFrac);
                lastFrac = p.fraction;
            },
            &err);

        QVERIFY2(!res.outputFilePath.isEmpty(), qPrintable(err));
        QVERIFY(QFileInfo::exists(outMp4));
        QVERIFY(QFileInfo(outMp4).size() > 20'000);
        QVERIFY(QFileInfo::exists(res.thumbnailPath));
        QCOMPARE(res.outputWidth, 480);
        QCOMPARE(res.outputHeight, 640);
        QCOMPARE(res.fps, 60);
        QVERIFY(res.totalOutputFrames >= 200);
        QCOMPARE(lastFrac, 1.0f);

        // Verify SQLite persistence
        ClipRepository repo(tempDir.filePath("test_clips.db"));
        SlowMoClip clip;
        clip.title = QStringLiteral("Kitten Yarn Leap (0.5x \u00B7 60fps)");
        clip.filePath = res.outputFilePath;
        clip.thumbnailPath = res.thumbnailPath;
        clip.speedFactor = 0.5f;
        clip.qualityPreset = QStringLiteral("Original \u00B7 60fps \u00B7 Fast");
        clip.originalDurationMs = res.originalTrimDurationMs;
        clip.outputDurationMs = res.outputDurationMs;
        clip.width = res.outputWidth;
        clip.height = res.outputHeight;
        clip.fps = res.fps;

        const qint64 id = repo.insertClip(clip);
        QVERIFY(id > 0);
        auto all = repo.getAllClips();
        QCOMPARE(static_cast<int>(all.size()), 1);
        QVERIFY(repo.renameClip(id, "Renamed Kitten"));
        QCOMPARE(repo.getClipById(id).title, QString("Renamed Kitten"));
        QVERIFY(repo.markSavedToGallery(id));
        QVERIFY(repo.getClipById(id).savedToGallery);
        QVERIFY(repo.deleteClip(repo.getClipById(id)));
        QCOMPARE(static_cast<int>(repo.getAllClips().size()), 0);
    }

    // 7b. End-to-End Universal OpenGL 4.3 Compute + VA-API Hardware Render (AMD/Intel GPU pipeline)
    void endToEndOpenGlComputeWithVaapiRender() {
        const auto glInfo = probeGlComputeDevice();
        const QString vaapiNode = DeviceHardwareInspector::findWorkingVaapiRenderDevice(480, 640, 60);
        if (!glInfo.available || vaapiNode.isEmpty()) {
            QSKIP("OpenGL 4.3+ Compute or VA-API hardware encoder unavailable on this host");
        }

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString samplePath = SampleCatClipGenerator::getOrCreateSampleClip(tempDir.path());
        const VideoMetadata meta = MediaExportHelper::inspectVideo(samplePath, tempDir.path());
        const QString outMp4 = tempDir.filePath("rendered_gl_vaapi.mp4");
        const QString outThumb = tempDir.filePath("rendered_gl_vaapi.jpg");

        ScopedEnvVar forceBackend("PURRMO_FORCE_BACKEND", "gl");
        ScopedEnvVar forceEncoder("PURRMO_FORCE_ENCODER", "vaapi");

        ProcessVideoRequest req;
        req.inputPath = samplePath;
        req.outputFilePath = outMp4;
        req.thumbnailFilePath = outThumb;
        req.tempDir = tempDir.path();
        req.trimStartMs = 0;
        req.trimEndMs = meta.durationMs;
        req.speedPreset = SpeedPreset::Half;
        req.smoothnessPreset = SmoothnessPreset::Fast;
        req.outputQuality = OutputQualityPreset::Original;
        req.targetFpsPreset = TargetFpsPreset::Fps60;
        req.muteAudio = true;

        std::atomic<bool> cancelled{false};
        float lastFrac = -1.0f;
        QString err;
        const RenderResult res = SlowMoVideoProcessor::processVideo(
            req, cancelled,
            [&](const RenderProgress &p) {
                QVERIFY(p.fraction >= lastFrac);
                lastFrac = p.fraction;
            },
            &err);

        QVERIFY2(!res.outputFilePath.isEmpty(), qPrintable(err));
        QVERIFY(QFileInfo::exists(outMp4));
        QVERIFY(QFileInfo(outMp4).size() > 20'000);
        QCOMPARE(res.outputWidth, 480);
        QCOMPARE(res.outputHeight, 640);
        QCOMPARE(res.fps, 60);
        QVERIFY(res.totalOutputFrames >= 200);
        QCOMPARE(lastFrac, 1.0f);
    }

    // 7c. End-to-End Portable Multi-Core CPU + libx264 Software Fallback Render
    void endToEndCpuWithX264Render() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString samplePath = SampleCatClipGenerator::getOrCreateSampleClip(tempDir.path());
        const VideoMetadata meta = MediaExportHelper::inspectVideo(samplePath, tempDir.path());
        const QString outMp4 = tempDir.filePath("rendered_cpu_x264.mp4");
        const QString outThumb = tempDir.filePath("rendered_cpu_x264.jpg");

        ScopedEnvVar forceBackend("PURRMO_FORCE_BACKEND", "cpu");
        ScopedEnvVar forceEncoder("PURRMO_FORCE_ENCODER", "x264");

        ProcessVideoRequest req;
        req.inputPath = samplePath;
        req.outputFilePath = outMp4;
        req.thumbnailFilePath = outThumb;
        req.tempDir = tempDir.path();
        req.trimStartMs = 0;
        req.trimEndMs = meta.durationMs;
        req.speedPreset = SpeedPreset::Half;
        req.smoothnessPreset = SmoothnessPreset::Fast;
        req.outputQuality = OutputQualityPreset::Original;
        req.targetFpsPreset = TargetFpsPreset::Fps60;
        req.muteAudio = true;

        std::atomic<bool> cancelled{false};
        float lastFrac = -1.0f;
        QString err;
        const RenderResult res = SlowMoVideoProcessor::processVideo(
            req, cancelled,
            [&](const RenderProgress &p) {
                QVERIFY(p.fraction >= lastFrac);
                lastFrac = p.fraction;
            },
            &err);

        QVERIFY2(!res.outputFilePath.isEmpty(), qPrintable(err));
        QVERIFY(QFileInfo::exists(outMp4));
        QVERIFY(QFileInfo(outMp4).size() > 20'000);
        QCOMPARE(res.outputWidth, 480);
        QCOMPARE(res.outputHeight, 640);
        QCOMPARE(res.fps, 60);
        QVERIFY(res.totalOutputFrames >= 200);
        QCOMPARE(lastFrac, 1.0f);
    }

    // 8. End-to-End 1x FPS Boost (Audio Passthrough) + 0.5x Slow-Mo (Audio Stretch)
    void endToEndAudioPassthroughAndSlowMoStretch() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString srcAudioClip = tempDir.filePath("src_with_audio.mp4");
        QProcess ff;
        ff.start(QStringLiteral("ffmpeg"),
                 {QStringLiteral("-y"),
                  QStringLiteral("-f"), QStringLiteral("lavfi"),
                  QStringLiteral("-i"), QStringLiteral("testsrc=size=320x240:rate=30:duration=1.0"),
                  QStringLiteral("-f"), QStringLiteral("lavfi"),
                  QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=48000:duration=1.0"),
                  QStringLiteral("-c:v"), QStringLiteral("libx264"),
                  QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
                  QStringLiteral("-c:a"), QStringLiteral("aac"),
                  srcAudioClip});
        QVERIFY2(ff.waitForFinished(15000) && ff.exitCode() == 0, "ffmpeg failed to synthesize audio test clip");

        const VideoMetadata meta = MediaExportHelper::inspectVideo(srcAudioClip, tempDir.path());
        QVERIFY(meta.hasAudio);
        QCOMPARE(meta.width, 320);
        QCOMPARE(meta.height, 240);

        std::atomic<bool> cancelled{false};

        // 8a. 1x FPS Boost (30 -> 60fps) with 1x Original Audio Passthrough
        {
            ProcessVideoRequest boostReq;
            boostReq.inputPath = srcAudioClip;
            boostReq.outputFilePath = tempDir.filePath("boost_60_audio.mp4");
            boostReq.thumbnailFilePath = tempDir.filePath("boost_60_thumb.jpg");
            boostReq.tempDir = tempDir.path();
            boostReq.trimStartMs = 0;
            boostReq.trimEndMs = meta.durationMs;
            boostReq.speedPreset = SpeedPreset::NormalBoost;
            boostReq.smoothnessPreset = SmoothnessPreset::Fast;
            boostReq.outputQuality = OutputQualityPreset::Original;
            boostReq.targetFpsPreset = TargetFpsPreset::Fps60;
            boostReq.muteAudio = false;

            QString err;
            const RenderResult boostRes = SlowMoVideoProcessor::processVideo(boostReq, cancelled, nullptr, &err);
            QVERIFY2(!boostRes.outputFilePath.isEmpty(), qPrintable(err));
            QCOMPARE(boostRes.fps, 60);
            const VideoMetadata outMeta = MediaExportHelper::inspectVideo(boostRes.outputFilePath, tempDir.path());
            QVERIFY2(outMeta.hasAudio, "1x FPS Boost output lost audio track!");
            QCOMPARE(outMeta.fps, 60);
            QVERIFY(outMeta.durationMs >= 850 && outMeta.durationMs <= 1250);
        }

        // 8b. 0.5x Slow-Mo (30 -> 60fps) with Stretched Slow-Mo AAC Audio
        {
            ProcessVideoRequest slowReq;
            slowReq.inputPath = srcAudioClip;
            slowReq.outputFilePath = tempDir.filePath("slowmo_half_audio.mp4");
            slowReq.thumbnailFilePath = tempDir.filePath("slowmo_half_thumb.jpg");
            slowReq.tempDir = tempDir.path();
            slowReq.trimStartMs = 0;
            slowReq.trimEndMs = meta.durationMs;
            slowReq.speedPreset = SpeedPreset::Half;
            slowReq.smoothnessPreset = SmoothnessPreset::Fast;
            slowReq.outputQuality = OutputQualityPreset::Original;
            slowReq.targetFpsPreset = TargetFpsPreset::Fps60;
            slowReq.muteAudio = false;

            QString err;
            const RenderResult slowRes = SlowMoVideoProcessor::processVideo(slowReq, cancelled, nullptr, &err);
            QVERIFY2(!slowRes.outputFilePath.isEmpty(), qPrintable(err));
            QCOMPARE(slowRes.fps, 60);
            const VideoMetadata outMeta = MediaExportHelper::inspectVideo(slowRes.outputFilePath, tempDir.path());
            QVERIFY2(outMeta.hasAudio, "0.5x Slow-Mo output lost stretched audio track!");
            QCOMPARE(outMeta.fps, 60);
            QVERIFY(outMeta.durationMs >= 1800 && outMeta.durationMs <= 2300);
        }
    }

    // 9. RenderController Background Queue & Repository Integration
    void renderControllerEnqueuesReordersAndCompletes() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString samplePath = SampleCatClipGenerator::getOrCreateSampleClip(tempDir.path());
        QVERIFY(QFileInfo::exists(samplePath));
        const VideoMetadata meta = MediaExportHelper::inspectVideo(samplePath, tempDir.path());

        ClipRepository repo(tempDir.filePath("queue_test.db"));
        RenderController ctrl(&repo);

        RenderJobRequest req1;
        req1.inputPath = samplePath;
        req1.displayName = QStringLiteral("Queue Job 1");
        req1.trimStartMs = 0;
        req1.trimEndMs = meta.durationMs;
        req1.speedPreset = SpeedPreset::Half;
        req1.smoothnessPreset = SmoothnessPreset::Fast;
        req1.outputQuality = OutputQualityPreset::Original;
        req1.targetFpsPreset = TargetFpsPreset::MatchSource;
        req1.muteAudio = true;

        RenderJobRequest req2 = req1;
        req2.displayName = QStringLiteral("Queue Job 2");
        RenderJobRequest req3 = req1;
        req3.displayName = QStringLiteral("Queue Job 3");

        const EnqueueOutcome out1 = ctrl.enqueueRender(req1);
        const EnqueueOutcome out2 = ctrl.enqueueRender(req2);
        const EnqueueOutcome out3 = ctrl.enqueueRender(req3);
        QVERIFY(out1.startedImmediately);
        QVERIFY(!out2.startedImmediately);
        QVERIFY(!out3.startedImmediately);

        // Move Job 3 ahead of Job 2, then remove Job 2 so only Job 1 + Job 3 execute
        ctrl.moveQueuedJobToNext(out3.jobId);
        auto snapMid = ctrl.queueSnapshot();
        if (snapMid.queuedJobs.size() == 2) {
            QCOMPARE(snapMid.queuedJobs[0].jobId, out3.jobId);
        }
        QVERIFY(ctrl.removeQueuedJob(out2.jobId));

        QTRY_VERIFY_WITH_TIMEOUT(
            ctrl.renderState().phase == RenderLifecyclePhase::Completed &&
                ctrl.queueSnapshot().totalRemainingCount() == 0,
            20000);

        const auto clips = repo.getAllClips();
        QCOMPARE(static_cast<int>(clips.size()), 2);
        QVERIFY(QFileInfo::exists(clips[0].filePath));
        QVERIFY(QFileInfo::exists(clips[1].filePath));

        // Cleanup rendered files created in user data dir during test
        for (const auto &c : clips) {
            repo.deleteClip(c);
        }
    }

    // 10. QML Offscreen UI Load & Visual Verification
    void qmlMainWindowLoadsCleanly() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/fredoka.ttf"));
        QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/quicksand.ttf"));
        QQuickStyle::setStyle(QStringLiteral("Material"));
        qmlRegisterType<purrmo::RoundedImageItem>("PurrMo.UI", 1, 0, "RoundedImageItem");

        ClipRepository repo(tempDir.filePath("qml_test.db"));
        RenderController ctrl(&repo);
        PortalFilePicker picker;
        PurrMoViewModel vm(&repo, &ctrl, &picker);

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("vm"), &vm);
        engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
        QVERIFY2(!engine.rootObjects().isEmpty(), "Failed to load qrc:/qml/Main.qml");

        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(win != nullptr);
        QTest::qWait(250);

        const QString shotDir = qEnvironmentVariable("PURRMO_TEST_SCREENSHOT_DIR");
        if (!shotDir.isEmpty()) {
            QDir(shotDir).mkpath(QStringLiteral("."));
            win->grabWindow().save(QDir(shotDir).filePath(QStringLiteral("01_hero_light.png")));
        }

        // Load sample cat clip via ViewModel and verify UI switches cleanly to Editor
        vm.loadSampleCatClip();
        QTRY_VERIFY_WITH_TIMEOUT(vm.hasSourceVideo(), 10000);
        vm.selectTargetFps(4);
        vm.setCustomFps(144);
        QTest::qWait(250);
        if (!shotDir.isEmpty()) {
            win->grabWindow().save(QDir(shotDir).filePath(QStringLiteral("02_editor_light.png")));
        }

        // Toggle Velvet Berry dark theme
        vm.toggleDarkTheme();
        QVERIFY(vm.darkThemeEnabled());
        QTest::qWait(200);
        if (!shotDir.isEmpty()) {
            win->grabWindow().save(QDir(shotDir).filePath(QStringLiteral("03_editor_velvet_dark.png")));
        }

        // Switch to My Clips Gallery tab
        vm.setActiveTab(1);
        QTest::qWait(200);
        if (!shotDir.isEmpty()) {
            win->grabWindow().save(QDir(shotDir).filePath(QStringLiteral("04_gallery_empty_dark.png")));
        }
    }

    // 11. Trim Timestamp Parsing & Direct ViewModel Start/End Inputs
    void trimTimestampParsingAndDirectInputs() {
        QCOMPARE(PurrMoViewModel::parseTrimTimestamp(QStringLiteral("0")).value(), 0LL);
        QCOMPARE(PurrMoViewModel::parseTrimTimestamp(QStringLiteral("12.5")).value(), 12'500LL);
        QCOMPARE(PurrMoViewModel::parseTrimTimestamp(QStringLiteral("12.5s")).value(), 12'500LL);
        QCOMPARE(PurrMoViewModel::parseTrimTimestamp(QStringLiteral("12,5")).value(), 12'500LL);
        QCOMPARE(PurrMoViewModel::parseTrimTimestamp(QStringLiteral("1:30")).value(), 90'000LL);
        QCOMPARE(PurrMoViewModel::parseTrimTimestamp(QStringLiteral("01:05.5")).value(), 65'500LL);
        QCOMPARE(PurrMoViewModel::parseTrimTimestamp(QStringLiteral("1:02:03.2")).value(), 3'723'200LL);
        QVERIFY(!PurrMoViewModel::parseTrimTimestamp(QStringLiteral("")).has_value());
        QVERIFY(!PurrMoViewModel::parseTrimTimestamp(QStringLiteral("-4")).has_value());
        QVERIFY(!PurrMoViewModel::parseTrimTimestamp(QStringLiteral("abc")).has_value());
        QVERIFY(!PurrMoViewModel::parseTrimTimestamp(QStringLiteral("1:2:3:4")).has_value());

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        ClipRepository repo(tempDir.filePath("trim_vm.db"));
        RenderController ctrl(&repo);
        PortalFilePicker picker;
        PurrMoViewModel vm(&repo, &ctrl, &picker);

        QCOMPARE(vm.formatTrimTimestamp(0), QStringLiteral("0:00.0"));
        QCOMPARE(vm.formatTrimTimestamp(65'500), QStringLiteral("1:05.5"));
        QCOMPARE(vm.formatTrimTimestamp(3'723'200), QStringLiteral("1:02:03.2"));

        vm.loadSampleCatClip();
        QTRY_VERIFY_WITH_TIMEOUT(vm.hasSourceVideo(), 10000);

        vm.setTrimStartInput(QStringLiteral("0.4"));
        QCOMPARE(vm.trimStartMs(), 400LL);
        vm.setTrimEndInput(QStringLiteral("0:01.6"));
        QCOMPARE(vm.trimEndMs(), 1'600LL);
        QCOMPARE(vm.trimmedDurationMs(), 1'200LL);

        // Invalid input preserves existing trim cleanly
        vm.setTrimStartInput(QStringLiteral("not-a-time"));
        QCOMPARE(vm.trimStartMs(), 400LL);
    }

    // 12. Multi-Audio Track + Multi-Subtitle Preservation (1x Boost, 0.5x Slow-Mo, Muted with Subs)
    void endToEndMultiAudioAndSubtitlePreservation() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString srtEng = tempDir.filePath("eng.srt");
        const QString srtHin = tempDir.filePath("hin.srt");
        {
            QFile f1(srtEng);
            QVERIFY(f1.open(QIODevice::WriteOnly | QIODevice::Text));
            f1.write("1\n00:00:00,200 --> 00:00:01,600\nEnglish PurrMo Line\n\n");
            QFile f2(srtHin);
            QVERIFY(f2.open(QIODevice::WriteOnly | QIODevice::Text));
            f2.write("1\n00:00:00,300 --> 00:00:01,800\nHindi PurrMo Line\n\n");
        }

        const QString srcMkv = tempDir.filePath("multi_audio_sub.mkv");
        QProcess ff;
        ff.start(QStringLiteral("ffmpeg"),
                 {QStringLiteral("-y"),
                  QStringLiteral("-f"), QStringLiteral("lavfi"),
                  QStringLiteral("-i"), QStringLiteral("testsrc=size=320x240:rate=30:duration=2.0"),
                  QStringLiteral("-f"), QStringLiteral("lavfi"),
                  QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=48000:duration=2.0"),
                  QStringLiteral("-f"), QStringLiteral("lavfi"),
                  QStringLiteral("-i"), QStringLiteral("sine=frequency=880:sample_rate=48000:duration=2.0"),
                  QStringLiteral("-f"), QStringLiteral("srt"), QStringLiteral("-i"), srtEng,
                  QStringLiteral("-f"), QStringLiteral("srt"), QStringLiteral("-i"), srtHin,
                  QStringLiteral("-map"), QStringLiteral("0:v"),
                  QStringLiteral("-map"), QStringLiteral("1:a"),
                  QStringLiteral("-map"), QStringLiteral("2:a"),
                  QStringLiteral("-map"), QStringLiteral("3:s"),
                  QStringLiteral("-map"), QStringLiteral("4:s"),
                  QStringLiteral("-c:v"), QStringLiteral("libx264"),
                  QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
                  QStringLiteral("-c:a:0"), QStringLiteral("aac"),
                  QStringLiteral("-c:a:1"), QStringLiteral("libopus"),
                  QStringLiteral("-c:s"), QStringLiteral("srt"),
                  QStringLiteral("-metadata:s:a:0"), QStringLiteral("language=eng"),
                  QStringLiteral("-metadata:s:a:1"), QStringLiteral("language=hin"),
                  QStringLiteral("-metadata:s:s:0"), QStringLiteral("language=eng"),
                  QStringLiteral("-metadata:s:s:1"), QStringLiteral("language=hin"),
                  srcMkv});
        QVERIFY2(ff.waitForFinished(20000) && ff.exitCode() == 0, "ffmpeg failed to synthesize multi-audio/sub MKV");

        const VideoMetadata meta = MediaExportHelper::inspectVideo(srcMkv, tempDir.path());
        QVERIFY(meta.hasAudio);
        QCOMPARE(meta.audioTrackCount, 2);
        QCOMPARE(meta.subtitleTrackCount, 2);

        auto inspectOutputStreams = [](const QString &path, int &outAud, int &outSub, QStringList &outAudLangs, QStringList &outSubLangs, int &subPacketCount) {
            outAud = 0;
            outSub = 0;
            subPacketCount = 0;
            outAudLangs.clear();
            outSubLangs.clear();
            AVFormatContext *fmt = nullptr;
            if (avformat_open_input(&fmt, path.toUtf8().constData(), nullptr, nullptr) < 0) return false;
            if (avformat_find_stream_info(fmt, nullptr) < 0) {
                avformat_close_input(&fmt);
                return false;
            }
            for (unsigned i = 0; i < fmt->nb_streams; ++i) {
                AVStream *st = fmt->streams[i];
                const AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", nullptr, 0);
                const QString langStr = lang ? QString::fromUtf8(lang->value) : QString();
                if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                    outAud++;
                    outAudLangs.append(langStr);
                } else if (st->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE) {
                    outSub++;
                    outSubLangs.append(langStr);
                }
            }
            AVPacket *p = av_packet_alloc();
            while (av_read_frame(fmt, p) >= 0) {
                if (fmt->streams[p->stream_index]->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE && p->size > 2) {
                    subPacketCount++;
                }
                av_packet_unref(p);
            }
            av_packet_free(&p);
            avformat_close_input(&fmt);
            return true;
        };

        std::atomic<bool> cancelled{false};

        // 12a. 1x FPS Boost keeps BOTH audio (AAC passthrough + Opus->AAC transcode) AND BOTH subtitles!
        {
            ProcessVideoRequest req;
            req.inputPath = srcMkv;
            req.outputFilePath = tempDir.filePath("out_boost_multi.mp4");
            req.thumbnailFilePath = tempDir.filePath("out_boost_multi.jpg");
            req.tempDir = tempDir.path();
            req.trimStartMs = 0;
            req.trimEndMs = meta.durationMs;
            req.speedPreset = SpeedPreset::NormalBoost;
            req.smoothnessPreset = SmoothnessPreset::Fast;
            req.outputQuality = OutputQualityPreset::Original;
            req.targetFpsPreset = TargetFpsPreset::Fps60;
            req.muteAudio = false;

            QString err;
            const RenderResult res = SlowMoVideoProcessor::processVideo(req, cancelled, nullptr, &err);
            QVERIFY2(!res.outputFilePath.isEmpty(), qPrintable(err));

            int aCount = 0, sCount = 0, subPkts = 0;
            QStringList aLangs, sLangs;
            QVERIFY(inspectOutputStreams(res.outputFilePath, aCount, sCount, aLangs, sLangs, subPkts));
            QCOMPARE(aCount, 2);
            QCOMPARE(sCount, 2);
            QCOMPARE(aLangs, (QStringList{QStringLiteral("eng"), QStringLiteral("hin")}));
            QCOMPARE(sLangs, (QStringList{QStringLiteral("eng"), QStringLiteral("hin")}));
            QVERIFY2(subPkts >= 2, "Expected subtitle text packets in both tracks");
        }

        // 12b. 0.5x Slow-Mo stretches BOTH audio tracks AND retimes BOTH subtitles!
        {
            ProcessVideoRequest req;
            req.inputPath = srcMkv;
            req.outputFilePath = tempDir.filePath("out_slow_multi.mp4");
            req.thumbnailFilePath = tempDir.filePath("out_slow_multi.jpg");
            req.tempDir = tempDir.path();
            req.trimStartMs = 0;
            req.trimEndMs = meta.durationMs;
            req.speedPreset = SpeedPreset::Half;
            req.smoothnessPreset = SmoothnessPreset::Fast;
            req.outputQuality = OutputQualityPreset::Original;
            req.targetFpsPreset = TargetFpsPreset::Fps60;
            req.muteAudio = false;

            QString err;
            const RenderResult res = SlowMoVideoProcessor::processVideo(req, cancelled, nullptr, &err);
            QVERIFY2(!res.outputFilePath.isEmpty(), qPrintable(err));

            int aCount = 0, sCount = 0, subPkts = 0;
            QStringList aLangs, sLangs;
            QVERIFY(inspectOutputStreams(res.outputFilePath, aCount, sCount, aLangs, sLangs, subPkts));
            QCOMPARE(aCount, 2);
            QCOMPARE(sCount, 2);
            QVERIFY(subPkts >= 2);
            const VideoMetadata outMeta = MediaExportHelper::inspectVideo(res.outputFilePath, tempDir.path());
            QVERIFY(outMeta.durationMs >= 3400 && outMeta.durationMs <= 4500);
        }

        // 12c. Muted slow-mo with trim still preserves BOTH subtitle tracks!
        {
            ProcessVideoRequest req;
            req.inputPath = srcMkv;
            req.outputFilePath = tempDir.filePath("out_muted_subs.mp4");
            req.thumbnailFilePath = tempDir.filePath("out_muted_subs.jpg");
            req.tempDir = tempDir.path();
            req.trimStartMs = 150;
            req.trimEndMs = 1850;
            req.speedPreset = SpeedPreset::Half;
            req.smoothnessPreset = SmoothnessPreset::Fast;
            req.outputQuality = OutputQualityPreset::Original;
            req.targetFpsPreset = TargetFpsPreset::Fps60;
            req.muteAudio = true;

            QString err;
            const RenderResult res = SlowMoVideoProcessor::processVideo(req, cancelled, nullptr, &err);
            QVERIFY2(!res.outputFilePath.isEmpty(), qPrintable(err));

            int aCount = 0, sCount = 0, subPkts = 0;
            QStringList aLangs, sLangs;
            QVERIFY(inspectOutputStreams(res.outputFilePath, aCount, sCount, aLangs, sLangs, subPkts));
            QCOMPARE(aCount, 0);
            QCOMPARE(sCount, 2);
            QVERIFY(subPkts >= 2);
        }
    }

    // 13. Custom Exact FPS Parsing, ViewModel State & Real 144fps Render
    void customExactFpsViewModelAndEndToEnd144Fps() {
        QCOMPARE(PurrMoViewModel::parseCustomFps(QStringLiteral("144")).value(), 144);
        QCOMPARE(PurrMoViewModel::parseCustomFps(QStringLiteral("144fps")).value(), 144);
        QCOMPARE(PurrMoViewModel::parseCustomFps(QStringLiteral(" 165 hz ")).value(), 165);
        QCOMPARE(PurrMoViewModel::parseCustomFps(QStringLiteral("5")).value(), 15);
        QCOMPARE(PurrMoViewModel::parseCustomFps(QStringLiteral("500")).value(), 360);
        QVERIFY(!PurrMoViewModel::parseCustomFps(QStringLiteral("")).has_value());
        QVERIFY(!PurrMoViewModel::parseCustomFps(QStringLiteral("-10")).has_value());
        QVERIFY(!PurrMoViewModel::parseCustomFps(QStringLiteral("abc")).has_value());

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        ClipRepository repo(tempDir.filePath("custom_fps.db"));
        RenderController ctrl(&repo);
        PortalFilePicker picker;
        PurrMoViewModel vm(&repo, &ctrl, &picker);

        const QString samplePath = SampleCatClipGenerator::getOrCreateSampleClip(tempDir.path());
        QVERIFY(QFileInfo::exists(samplePath));
        vm.loadVideoFromPathOrUrl(samplePath);
        QTRY_VERIFY_WITH_TIMEOUT(vm.hasSourceVideo(), 10000);

        QCOMPARE(vm.fpsPresetInfos().size(), 5);
        vm.setCustomFpsInput(QStringLiteral("144fps"));
        QCOMPARE(vm.targetFpsPresetIndex(), 4);
        QCOMPARE(vm.customFps(), 144);
        QCOMPARE(vm.resolvedTargetFps(), 144);

        const VideoMetadata meta = MediaExportHelper::inspectVideo(samplePath, tempDir.path());
        ProcessVideoRequest req;
        req.inputPath = samplePath;
        req.outputFilePath = tempDir.filePath("out_144fps.mp4");
        req.thumbnailFilePath = tempDir.filePath("out_144fps.jpg");
        req.tempDir = tempDir.path();
        req.trimStartMs = 0;
        req.trimEndMs = meta.durationMs;
        req.speedPreset = SpeedPreset::NormalBoost;
        req.smoothnessPreset = SmoothnessPreset::Fast;
        req.outputQuality = OutputQualityPreset::Original;
        req.targetFpsPreset = TargetFpsPreset::Custom;
        req.customFps = 144;
        req.muteAudio = true;

        std::atomic<bool> cancelled{false};
        QString err;
        const RenderResult res = SlowMoVideoProcessor::processVideo(req, cancelled, nullptr, &err);
        QVERIFY2(!res.outputFilePath.isEmpty(), qPrintable(err));
        QCOMPARE(res.fps, 144);
        QCOMPARE(res.requestedFps, 144);

        const VideoMetadata outMeta = MediaExportHelper::inspectVideo(res.outputFilePath, tempDir.path());
        QCOMPARE(outMeta.fps, 144);

        // Verify AVStream exact avg_frame_rate == 144/1 and ~288 output frames for 2s 1x boost
        AVFormatContext *fmt = nullptr;
        QVERIFY(avformat_open_input(&fmt, res.outputFilePath.toUtf8().constData(), nullptr, nullptr) >= 0);
        QVERIFY(avformat_find_stream_info(fmt, nullptr) >= 0);
        const int vIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        QVERIFY(vIdx >= 0);
        AVStream *vSt = fmt->streams[vIdx];
        QVERIFY(std::abs(av_q2d(vSt->avg_frame_rate) - 144.0) < 0.5);
        QVERIFY(res.totalOutputFrames >= 260 && res.totalOutputFrames <= 310);
        avformat_close_input(&fmt);
    }
};

QTEST_MAIN(PurrMoTests)
#include "purrmo_tests.moc"
