#pragma once

#include "models/purrmo_types.h"

namespace purrmo {

struct DeviceHardwareProfile {
    QString encoderName;
    QString encoderVendorLabel;
    AccelerationMode encoderAcceleration = AccelerationMode::Software;
    int maxSupportedWidth = 1920;
    int maxSupportedHeight = 1080;
    int overallMaxFps = 60;

    QString gpuRenderer;
    QString gpuVendor;
    AccelerationMode gpuAcceleration = AccelerationMode::Software;
    int cpuCoreCount = 1;
    QString deviceChipLabel;
    int gpuVramMb = 0;
    QString cudaVersionLabel;     // Kept for QML/API stability; carries active compute badge ("CUDA 13.0 · SM 7.5" / "OpenGL 4.6 Compute" / "Multi-Core CPU")
    QString warpEngineShortTag;   // "CUDA" | "OpenGL GPU" | "CPU"
    QString warpHostSummaryLabel; // e.g. "12-Core Host + CUDA" / "12-Core Host + OpenGL Compute"
    QString vaapiDevicePath;      // e.g. "/dev/dri/renderD129" when VA-API is active

    ResolutionFpsCapability tier720p;
    ResolutionFpsCapability tier1080p;
    ResolutionFpsCapability tier4k;

    std::vector<ResolutionFpsCapability> allTiers() const {
        return {tier720p, tier1080p, tier4k};
    }

    bool isFullyHardwareAccelerated() const {
        return encoderAcceleration == AccelerationMode::Hardware &&
               gpuAcceleration == AccelerationMode::Hardware;
    }

    ResolutionTier matchingTierForDimensions(int width, int height) const;
    int maxFpsForDimensions(int width, int height) const;
    QString cuteSummaryForCurrentVideo(int outputWidth, int outputHeight, int currentMaxFps = -1) const;
};

class DeviceHardwareInspector {
public:
    static DeviceHardwareProfile inspect();

    static QString findWorkingVaapiRenderDevice(int width = 1280, int height = 720, int fps = 60);
    static bool testVaapiOpen(const QString &devicePath, int width, int height, int fps);
    static bool testNvencOpen(int width, int height, int fps);
    static bool testQsvOpen(int width, int height, int fps);

    static AccelerationMode classifyCodecAcceleration(const QString &codecName, bool isNvencOrHw);
    static AccelerationMode classifyGpuAcceleration(const QString &gpuRenderer, const QString &gpuVendor);
    static QString friendlyEncoderVendor(const QString &codecName, AccelerationMode acceleration);

    static ResolutionTier resolveTierFromDimensions(int width, int height);
    static QString formatResolutionShortLabel(int width, int height);

    // Returns capped FPS (> 0) if desired exceeds maxHardwareFps, else 0 (not capped)
    static int cappedFpsForPreset(
        TargetFpsPreset preset,
        int sourceFps,
        int maxHardwareFps,
        int customFps = 144);

private:
    static DeviceHardwareProfile probeDeviceHardware();
};

} // namespace purrmo
