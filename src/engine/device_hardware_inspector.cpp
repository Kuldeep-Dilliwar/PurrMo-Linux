#include "device_hardware_inspector.h"
#include "cuda_optical_flow.cuh"
#include "gl_compute_warp_engine.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
}

#include <QDir>
#include <QFile>
#include <QMutex>
#include <QRegularExpression>
#include <algorithm>
#include <thread>
#include <vector>

namespace purrmo {

namespace {

QString readCpuModelName() {
    QFile f(QStringLiteral("/proc/cpuinfo"));
    if (f.open(QIODevice::ReadOnly)) {
        const QString text = QString::fromUtf8(f.readAll());
        static const QRegularExpression rx(QStringLiteral("^model name\\s*:\\s*(.+)$"),
                                           QRegularExpression::MultilineOption);
        auto m = rx.match(text);
        if (m.hasMatch()) {
            return m.captured(1).trimmed();
        }
    }
    return QStringLiteral("Linux x86_64");
}

QString readDrmRenderVendorHex(const QString &renderName) {
    QFile f(QStringLiteral("/sys/class/drm/%1/device/vendor").arg(renderName));
    if (f.open(QIODevice::ReadOnly)) {
        return QString::fromUtf8(f.readAll()).trimmed().toLower();
    }
    return {};
}

QString friendlyDrmVendorName(const QString &vendorHex) {
    if (vendorHex == QStringLiteral("0x1002")) return QStringLiteral("AMD VA-API");
    if (vendorHex == QStringLiteral("0x8086")) return QStringLiteral("Intel VA-API");
    return QStringLiteral("VA-API Hardware");
}

QString shortenGlRendererLabel(const QString &renderer) {
    const int paren = renderer.indexOf(QLatin1Char('('));
    if (paren > 2) {
        return renderer.left(paren).trimmed();
    }
    return renderer.trimmed();
}

} // namespace

ResolutionTier DeviceHardwareProfile::matchingTierForDimensions(int width, int height) const {
    return DeviceHardwareInspector::resolveTierFromDimensions(width, height);
}

int DeviceHardwareProfile::maxFpsForDimensions(int width, int height) const {
    const int safeW = std::max(64, width);
    const int safeH = std::max(64, height);
    const auto tier = matchingTierForDimensions(safeW, safeH);
    const ResolutionFpsCapability *cap = &tier1080p;
    if (tier == ResolutionTier::Hd720) cap = &tier720p;
    else if (tier == ResolutionTier::Uhd4k) cap = &tier4k;

    if (cap->isSupported) {
        return std::clamp(cap->maxFps, 24, 240);
    }
    if (tier1080p.isSupported) {
        return std::clamp(tier1080p.maxFps, 24, 240);
    }
    return std::clamp(overallMaxFps, 24, 240);
}

QString DeviceHardwareProfile::cuteSummaryForCurrentVideo(
    int outputWidth,
    int outputHeight,
    int currentMaxFps) const {
    const QString resLabel = DeviceHardwareInspector::formatResolutionShortLabel(outputWidth, outputHeight);
    const int clampedMax = std::clamp(
        currentMaxFps > 0 ? currentMaxFps : maxFpsForDimensions(outputWidth, outputHeight),
        24,
        240);
    const QString computeLabel = warpEngineShortTag.isEmpty() ? QStringLiteral("GPU") : warpEngineShortTag;
    const QString encLabel = encoderVendorLabel.isEmpty() ? encoderName : encoderVendorLabel;

    if (encoderAcceleration == AccelerationMode::Software && gpuAcceleration == AccelerationMode::Software) {
        return QStringLiteral(
            "PurrMo is running in cozy %1 Multi-Core mode on this PC, so it smoothly caps %2 exports at up to %3 fps to keep every frame reliable and crash-free.")
            .arg(cpuCoreCount)
            .arg(resLabel)
            .arg(clampedMax);
    }
    if (encoderAcceleration == AccelerationMode::Software) {
        return QStringLiteral(
            "Your GPU warps frames via %1 hardware, while video saving uses %2 — so PurrMo gently caps %3 at up to %4 fps to keep exports crisp and worry-free.")
            .arg(computeLabel, encLabel, resLabel)
            .arg(clampedMax);
    }
    if (gpuAcceleration == AccelerationMode::Software) {
        return QStringLiteral(
            "PurrMo warps frames across %1 CPU cores and saves video using %2 hardware at up to %3 fps (%4).")
            .arg(cpuCoreCount)
            .arg(encLabel)
            .arg(clampedMax)
            .arg(resLabel);
    }
    if (clampedMax >= 240) {
        return QStringLiteral(
            "Full zoomies unlocked! Your %1 optical-flow engine and %2 encoder support up to 240 fps right at %3 with razor-sharp quality.")
            .arg(computeLabel, encLabel, resLabel);
    }

    const bool higherAt1080p = tier1080p.isSupported && tier1080p.maxFps > clampedMax &&
                               matchingTierForDimensions(outputWidth, outputHeight) == ResolutionTier::Uhd4k;
    const bool higherAt720p = tier720p.isSupported && tier720p.maxFps > clampedMax;

    if (higherAt1080p) {
        return QStringLiteral(
            "Your %1 + %2 hardware engine keeps %3 razor-sharp at up to %4 fps. Want even smoother motion? Switch Output Quality to Full HD (1080p) for up to %5 fps!")
            .arg(computeLabel, encLabel, resLabel)
            .arg(clampedMax)
            .arg(tier1080p.maxFps);
    }
    if (higherAt720p) {
        return QStringLiteral(
            "Your %1 + %2 hardware engine keeps %3 razor-sharp at up to %4 fps. Want higher zoomies? Switch Output Quality to Compact (720p) to unlock up to %5 fps!")
            .arg(computeLabel, encLabel, resLabel)
            .arg(clampedMax)
            .arg(tier720p.maxFps);
    }
    return QStringLiteral(
        "Your %1 + %2 Purr Engine is ready and keeps %3 razor-sharp at up to %4 fps — if you pick a higher FPS preset, PurrMo automatically caps safely without dropping resolution.")
        .arg(computeLabel, encLabel, resLabel)
        .arg(clampedMax);
}

DeviceHardwareProfile DeviceHardwareInspector::inspect() {
    static QMutex mutex;
    static bool hasCached = false;
    static DeviceHardwareProfile cached;

    QMutexLocker lock(&mutex);
    if (hasCached) return cached;
    cached = probeDeviceHardware();
    hasCached = true;
    return cached;
}

AccelerationMode DeviceHardwareInspector::classifyCodecAcceleration(const QString &codecName, bool isNvencOrHw) {
    if (isNvencOrHw) return AccelerationMode::Hardware;
    const QString lower = codecName.toLower();
    if (lower.contains(QStringLiteral("nvenc")) ||
        lower.contains(QStringLiteral("vaapi")) ||
        lower.contains(QStringLiteral("qsv")) ||
        lower.contains(QStringLiteral("vulkan"))) {
        return AccelerationMode::Hardware;
    }
    return AccelerationMode::Software;
}

AccelerationMode DeviceHardwareInspector::classifyGpuAcceleration(const QString &gpuRenderer, const QString &gpuVendor) {
    const QString combined = (gpuRenderer + QLatin1Char(' ') + gpuVendor).toLower();
    if (combined.trimmed().isEmpty() ||
        combined.contains(QStringLiteral("swiftshader")) ||
        combined.contains(QStringLiteral("llvmpipe")) ||
        combined.contains(QStringLiteral("softpipe")) ||
        combined.contains(QStringLiteral("software")) ||
        combined.contains(QStringLiteral("cpu"))) {
        return AccelerationMode::Software;
    }
    return AccelerationMode::Hardware;
}

QString DeviceHardwareInspector::friendlyEncoderVendor(const QString &codecName, AccelerationMode acceleration) {
    if (acceleration == AccelerationMode::Software) return QStringLiteral("CPU Software x264");
    const QString lower = codecName.toLower();
    if (lower.contains(QStringLiteral("nvenc"))) return QStringLiteral("NVIDIA NVENC");
    if (lower.contains(QStringLiteral("vaapi"))) return QStringLiteral("VA-API Hardware");
    if (lower.contains(QStringLiteral("qsv"))) return QStringLiteral("Intel Quick Sync");
    return QStringLiteral("Hardware Video Engine");
}

ResolutionTier DeviceHardwareInspector::resolveTierFromDimensions(int width, int height) {
    const int longSide = std::max(width, height);
    const int shortSide = std::min(width, height);
    if (longSide <= 1280 && shortSide <= 720) return ResolutionTier::Hd720;
    if (longSide <= 1920 && shortSide <= 1080) return ResolutionTier::Fhd1080;
    return ResolutionTier::Uhd4k;
}

QString DeviceHardwareInspector::formatResolutionShortLabel(int width, int height) {
    const int longSide = std::max(width, height);
    const int shortSide = std::min(width, height);
    if (longSide >= 3500 || shortSide >= 2000) return QStringLiteral("4K");
    if (longSide >= 2400 || shortSide >= 1350) return QStringLiteral("1440p");
    if (longSide >= 1700 || shortSide >= 1000) return QStringLiteral("1080p");
    if (longSide >= 1150 || shortSide >= 680) return QStringLiteral("720p");
    return QStringLiteral("%1\u00D7%2").arg(width).arg(height);
}

int DeviceHardwareInspector::cappedFpsForPreset(
    TargetFpsPreset preset,
    int sourceFps,
    int maxHardwareFps,
    int customFps) {
    if (preset == TargetFpsPreset::MatchSource) return 0;
    const int desired = resolveTargetFps(preset, sourceFps, 360, customFps);
    const int safeCap = std::clamp(maxHardwareFps, 24, 360);
    return (desired > safeCap) ? safeCap : 0;
}

bool DeviceHardwareInspector::testNvencOpen(int width, int height, int fps) {
    const AVCodec *codec = avcodec_find_encoder_by_name("h264_nvenc");
    if (!codec) return false;

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;

    ctx->width = width;
    ctx->height = height;
    ctx->time_base = AVRational{1, fps};
    ctx->framerate = AVRational{fps, 1};
    ctx->pix_fmt = AV_PIX_FMT_NV12;
    ctx->bit_rate = 8'000'000;
    ctx->gop_size = fps;
    ctx->max_b_frames = 0;

    av_opt_set(ctx->priv_data, "preset", "p4", 0);
    av_opt_set(ctx->priv_data, "tune", "hq", 0);
    av_opt_set(ctx->priv_data, "profile", "high", 0);

    const int rc = avcodec_open2(ctx, codec, nullptr);
    avcodec_free_context(&ctx);
    return rc >= 0;
}

bool DeviceHardwareInspector::testVaapiOpen(const QString &devicePath, int width, int height, int fps) {
    if (devicePath.isEmpty()) return false;
    const AVCodec *codec = avcodec_find_encoder_by_name("h264_vaapi");
    if (!codec) return false;

    AVBufferRef *hwDev = nullptr;
    if (av_hwdevice_ctx_create(&hwDev, AV_HWDEVICE_TYPE_VAAPI, devicePath.toUtf8().constData(), nullptr, 0) < 0) {
        return false;
    }

    auto tryOpen = [&](const char *profile) -> bool {
        AVCodecContext *ctx = avcodec_alloc_context3(codec);
        if (!ctx) return false;
        ctx->width = width;
        ctx->height = height;
        ctx->time_base = AVRational{1, fps * 100};
        ctx->framerate = AVRational{fps, 1};
        ctx->bit_rate = 12'000'000;
        ctx->gop_size = fps;
        ctx->max_b_frames = 0;

        AVBufferRef *framesRef = av_hwframe_ctx_alloc(hwDev);
        if (!framesRef) {
            avcodec_free_context(&ctx);
            return false;
        }
        auto *fc = reinterpret_cast<AVHWFramesContext *>(framesRef->data);
        fc->format = AV_PIX_FMT_VAAPI;
        fc->sw_format = AV_PIX_FMT_NV12;
        fc->width = width;
        fc->height = height;
        fc->initial_pool_size = 8;
        if (av_hwframe_ctx_init(framesRef) < 0) {
            av_buffer_unref(&framesRef);
            avcodec_free_context(&ctx);
            return false;
        }
        ctx->pix_fmt = AV_PIX_FMT_VAAPI;
        ctx->hw_frames_ctx = framesRef;
        if (profile) av_opt_set(ctx->priv_data, "profile", profile, 0);
        const int rc = avcodec_open2(ctx, codec, nullptr);
        avcodec_free_context(&ctx);
        return rc >= 0;
    };

    const bool ok = tryOpen("high") || tryOpen(nullptr);
    av_buffer_unref(&hwDev);
    return ok;
}

bool DeviceHardwareInspector::testQsvOpen(int width, int height, int fps) {
    const AVCodec *codec = avcodec_find_encoder_by_name("h264_qsv");
    if (!codec) return false;

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;
    ctx->width = width;
    ctx->height = height;
    ctx->time_base = AVRational{1, fps * 100};
    ctx->framerate = AVRational{fps, 1};
    ctx->pix_fmt = AV_PIX_FMT_NV12;
    ctx->bit_rate = 10'000'000;
    ctx->gop_size = fps;
    ctx->max_b_frames = 0;

    av_opt_set(ctx->priv_data, "preset", "fast", 0);
    const int rc = avcodec_open2(ctx, codec, nullptr);
    avcodec_free_context(&ctx);
    return rc >= 0;
}

QString DeviceHardwareInspector::findWorkingVaapiRenderDevice(int width, int height, int fps) {
    if (!avcodec_find_encoder_by_name("h264_vaapi")) return {};

    QDir driDir(QStringLiteral("/dev/dri"));
    if (!driDir.exists()) return {};
    const QStringList nodes = driDir.entryList({QStringLiteral("renderD*")}, QDir::System | QDir::Files, QDir::Name);

    std::vector<QString> prioritized;
    std::vector<QString> fallback;
    for (const QString &name : nodes) {
        const QString vendor = readDrmRenderVendorHex(name);
        const QString path = driDir.filePath(name);
        if (vendor == QStringLiteral("0x10de")) {
            // NVIDIA Linux proprietary VA-API stub only handles decode; skip on first pass to avoid stderr spam
            continue;
        }
        if (vendor == QStringLiteral("0x1002") || vendor == QStringLiteral("0x8086")) {
            prioritized.push_back(path);
        } else {
            fallback.push_back(path);
        }
    }

    for (const QString &path : prioritized) {
        if (testVaapiOpen(path, width, height, fps)) return path;
    }
    for (const QString &path : fallback) {
        if (testVaapiOpen(path, width, height, fps)) return path;
    }
    return {};
}

DeviceHardwareProfile DeviceHardwareInspector::probeDeviceHardware() {
    DeviceHardwareProfile p;
    p.cpuCoreCount = std::max(1u, std::thread::hardware_concurrency());
    const QString cpuName = readCpuModelName();

    // 1. Compute / Optical-Flow Warp Engine probing (CUDA -> OpenGL 4.3+ Compute -> Multi-Core CPU)
    const CudaDeviceInfo cuda = probeCudaDevice();
    if (cuda.available) {
        const int rtMajor = cuda.cudaRuntimeVersion / 1000;
        const int rtMinor = (cuda.cudaRuntimeVersion % 1000) / 10;
        p.cudaVersionLabel = QStringLiteral("CUDA %1.%2 \u00B7 SM %3")
                                 .arg(rtMajor)
                                 .arg(rtMinor)
                                 .arg(cuda.computeCapability);
        p.gpuRenderer = QStringLiteral("%1 (%2)").arg(cuda.deviceName, p.cudaVersionLabel);
        p.gpuVendor = QStringLiteral("NVIDIA Corporation");
        p.gpuAcceleration = AccelerationMode::Hardware;
        p.gpuVramMb = cuda.totalVramMb;
        p.warpEngineShortTag = QStringLiteral("CUDA");
        p.warpHostSummaryLabel = QStringLiteral("%1-Core Host + CUDA").arg(p.cpuCoreCount);
        p.deviceChipLabel = QStringLiteral("%1 \u00B7 %2 MB VRAM \u00B7 %3")
                                .arg(cuda.deviceName)
                                .arg(cuda.totalVramMb)
                                .arg(cpuName);
    } else {
        const GlComputeDeviceInfo glInfo = probeGlComputeDevice();
        if (glInfo.isHardwareGpu) {
            const QString shortRen = shortenGlRendererLabel(glInfo.renderer);
            p.cudaVersionLabel = QStringLiteral("OpenGL %1.%2 Compute")
                                     .arg(glInfo.majorVersion)
                                     .arg(glInfo.minorVersion);
            p.gpuRenderer = QStringLiteral("%1 (%2)").arg(shortRen, p.cudaVersionLabel);
            p.gpuVendor = glInfo.vendor.isEmpty() ? QStringLiteral("OpenGL GPU") : glInfo.vendor;
            p.gpuAcceleration = AccelerationMode::Hardware;
            p.warpEngineShortTag = QStringLiteral("OpenGL GPU");
            p.warpHostSummaryLabel = QStringLiteral("%1-Core Host + OpenGL GPU").arg(p.cpuCoreCount);
            p.deviceChipLabel = QStringLiteral("%1 \u00B7 %2").arg(shortRen, cpuName);
        } else {
            p.cudaVersionLabel = QStringLiteral("Multi-Core CPU DIS");
            p.gpuRenderer = glInfo.available && !glInfo.renderer.isEmpty()
                                ? QStringLiteral("CPU Fallback (%1)").arg(shortenGlRendererLabel(glInfo.renderer))
                                : QStringLiteral("Multi-Core CPU Fallback");
            p.gpuVendor = QStringLiteral("CPU");
            p.gpuAcceleration = AccelerationMode::Software;
            p.warpEngineShortTag = QStringLiteral("CPU");
            p.warpHostSummaryLabel = QStringLiteral("%1-Core Host CPU").arg(p.cpuCoreCount);
            p.deviceChipLabel = cpuName;
        }
    }

    // 2. H.264 Video Encoder probing (NVENC -> VA-API AMD/Intel -> Intel QSV -> Software libx264)
    const bool nvenc720_360 = testNvencOpen(1280, 720, 360);
    const bool nvenc720_240 = nvenc720_360 || testNvencOpen(1280, 720, 240);
    const bool nvencAny = nvenc720_240 || testNvencOpen(1280, 720, 60);

    if (nvencAny) {
        const bool nvenc1080_240 = testNvencOpen(1920, 1080, 240);
        const bool nvenc4k_240 = testNvencOpen(3840, 2160, 240);
        const bool nvenc4k_60 = nvenc4k_240 || testNvencOpen(3840, 2160, 60);

        p.encoderName = QStringLiteral("h264_nvenc");
        p.encoderVendorLabel = QStringLiteral("NVIDIA NVENC");
        p.encoderAcceleration = AccelerationMode::Hardware;
        p.maxSupportedWidth = nvenc4k_60 ? 4096 : 1920;
        p.maxSupportedHeight = nvenc4k_60 ? 4096 : 1080;
        p.overallMaxFps = nvenc720_360 ? 360 : (nvenc720_240 ? 240 : 120);

        p.tier720p = {ResolutionTier::Hd720, QStringLiteral("720p HD"), QStringLiteral("720p"), 1280, 720, true, nvenc720_360 ? 360 : (nvenc720_240 ? 240 : 120)};
        p.tier1080p = {ResolutionTier::Fhd1080, QStringLiteral("1080p Full HD"), QStringLiteral("1080p"), 1920, 1080, true, nvenc1080_240 ? 240 : 120};
        p.tier4k = {ResolutionTier::Uhd4k, QStringLiteral("4K UHD"), QStringLiteral("4K"), 3840, 2160, nvenc4k_60, nvenc4k_240 ? 240 : (nvenc4k_60 ? 60 : 0)};
        return p;
    }

    const QString vaapiNode = findWorkingVaapiRenderDevice(1280, 720, 60);
    if (!vaapiNode.isEmpty()) {
        p.vaapiDevicePath = vaapiNode;
        const QString renderName = vaapiNode.section(QLatin1Char('/'), -1);
        const QString vendorHex = readDrmRenderVendorHex(renderName);

        const bool va720_360 = testVaapiOpen(vaapiNode, 1280, 720, 360);
        const bool va720_240 = va720_360 || testVaapiOpen(vaapiNode, 1280, 720, 240);
        const bool va1080_240 = testVaapiOpen(vaapiNode, 1920, 1080, 240);
        const bool va1080_120 = va1080_240 || testVaapiOpen(vaapiNode, 1920, 1080, 120);
        const bool va4k_240 = testVaapiOpen(vaapiNode, 3840, 2160, 240);
        const bool va4k_60 = va4k_240 || testVaapiOpen(vaapiNode, 3840, 2160, 60);

        p.encoderName = QStringLiteral("h264_vaapi");
        p.encoderVendorLabel = friendlyDrmVendorName(vendorHex);
        p.encoderAcceleration = AccelerationMode::Hardware;
        p.maxSupportedWidth = va4k_60 ? 4096 : 1920;
        p.maxSupportedHeight = va4k_60 ? 4096 : 1080;
        p.overallMaxFps = va720_360 ? 360 : (va720_240 ? 240 : 120);

        p.tier720p = {ResolutionTier::Hd720, QStringLiteral("720p HD"), QStringLiteral("720p"), 1280, 720, true, va720_360 ? 360 : (va720_240 ? 240 : 120)};
        p.tier1080p = {ResolutionTier::Fhd1080, QStringLiteral("1080p Full HD"), QStringLiteral("1080p"), 1920, 1080, true, va1080_240 ? 240 : (va1080_120 ? 120 : 60)};
        p.tier4k = {ResolutionTier::Uhd4k, QStringLiteral("4K UHD"), QStringLiteral("4K"), 3840, 2160, va4k_60, va4k_240 ? 240 : (va4k_60 ? 60 : 0)};
        return p;
    }

    if (testQsvOpen(1280, 720, 60)) {
        const bool qsv720_240 = testQsvOpen(1280, 720, 240);
        const bool qsv1080_240 = testQsvOpen(1920, 1080, 240);
        const bool qsv4k_60 = testQsvOpen(3840, 2160, 60);

        p.encoderName = QStringLiteral("h264_qsv");
        p.encoderVendorLabel = QStringLiteral("Intel Quick Sync");
        p.encoderAcceleration = AccelerationMode::Hardware;
        p.maxSupportedWidth = qsv4k_60 ? 4096 : 1920;
        p.maxSupportedHeight = qsv4k_60 ? 4096 : 1080;
        p.overallMaxFps = qsv720_240 ? 240 : 120;

        p.tier720p = {ResolutionTier::Hd720, QStringLiteral("720p HD"), QStringLiteral("720p"), 1280, 720, true, qsv720_240 ? 240 : 120};
        p.tier1080p = {ResolutionTier::Fhd1080, QStringLiteral("1080p Full HD"), QStringLiteral("1080p"), 1920, 1080, true, qsv1080_240 ? 240 : 120};
        p.tier4k = {ResolutionTier::Uhd4k, QStringLiteral("4K UHD"), QStringLiteral("4K"), 3840, 2160, qsv4k_60, qsv4k_60 ? 60 : 0};
        return p;
    }

    p.encoderName = QStringLiteral("libx264");
    p.encoderVendorLabel = QStringLiteral("CPU Software x264");
    p.encoderAcceleration = AccelerationMode::Software;
    p.maxSupportedWidth = 3840;
    p.maxSupportedHeight = 2160;
    p.overallMaxFps = 120;

    p.tier720p = {ResolutionTier::Hd720, QStringLiteral("720p HD"), QStringLiteral("720p"), 1280, 720, true, 120};
    p.tier1080p = {ResolutionTier::Fhd1080, QStringLiteral("1080p Full HD"), QStringLiteral("1080p"), 1920, 1080, true, 60};
    p.tier4k = {ResolutionTier::Uhd4k, QStringLiteral("4K UHD"), QStringLiteral("4K"), 3840, 2160, false, 0};
    return p;
}

} // namespace purrmo
