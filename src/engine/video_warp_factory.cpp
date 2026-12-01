#include "video_warp_engine.h"
#include "cpu_optical_flow_engine.h"
#include "cuda_optical_flow.cuh"
#include "gl_compute_warp_engine.h"

#include <QByteArray>
#include <algorithm>
#include <cmath>

#ifndef PURRMO_HAS_CUDA
#define PURRMO_HAS_CUDA 0
#endif

namespace purrmo {

std::pair<int, int> computeFlowBaseDimensions(
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset) {
    const int maxDim = std::max(frameWidth, frameHeight);
    const int targetMax = smoothnessInfo(preset).maxFlowDimension;
    const float scale = (maxDim > targetMax)
                            ? static_cast<float>(targetMax) / static_cast<float>(maxDim)
                            : 1.0f;
    const int baseW = std::max(24, static_cast<int>(std::lround(frameWidth * scale)) & ~1);
    const int baseH = std::max(24, static_cast<int>(std::lround(frameHeight * scale)) & ~1);
    return {baseW, baseH};
}

#if !PURRMO_HAS_CUDA
CudaDeviceInfo probeCudaDevice() {
    return CudaDeviceInfo{};
}

FlowField computeOpticalFlowCuda(
    const float *,
    const float *,
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset) {
    FlowField f;
    auto [bw, bh] = computeFlowBaseDimensions(frameWidth, frameHeight, preset);
    f.width = bw;
    f.height = bh;
    return f;
}

struct CudaRenderEngine::Impl {};
CudaRenderEngine::CudaRenderEngine(int, int, int, int, int, bool, SmoothnessPreset) {}
CudaRenderEngine::~CudaRenderEngine() = default;
bool CudaRenderEngine::isInitialized() const { return false; }
int CudaRenderEngine::baseFlowWidth() const { return 0; }
int CudaRenderEngine::baseFlowHeight() const { return 0; }
QString CudaRenderEngine::lastError() const { return QStringLiteral("CUDA support disabled in this build."); }
bool CudaRenderEngine::waitForExternalCudaStream(void *) { return false; }
bool CudaRenderEngine::uploadFirstFrameFromCudaNv12(const uint8_t *, int, const uint8_t *, int, int, int, bool) { return false; }
bool CudaRenderEngine::advanceAndUploadFromCudaNv12(const uint8_t *, int, const uint8_t *, int, int, int, bool, bool) { return false; }
bool CudaRenderEngine::uploadFirstFrameFromHostYuv420P(const uint8_t *, int, const uint8_t *, int, const uint8_t *, int, int, int) { return false; }
bool CudaRenderEngine::advanceAndUploadFromHostYuv420P(const uint8_t *, int, const uint8_t *, int, const uint8_t *, int, int, int, bool) { return false; }
bool CudaRenderEngine::uploadFirstFrameFromHostNv12(const uint8_t *, int, const uint8_t *, int, int, int) { return false; }
bool CudaRenderEngine::advanceAndUploadFromHostNv12(const uint8_t *, int, const uint8_t *, int, int, int, bool) { return false; }
bool CudaRenderEngine::warpFrameToCudaNv12(float, uint8_t *, int, uint8_t *, int) { return false; }
bool CudaRenderEngine::warpFrameToHostNv12(float, uint8_t *, int, uint8_t *, int) { return false; }
bool CudaRenderEngine::warpFrameToHostYuv420P(float, uint8_t *, int, uint8_t *, int, uint8_t *, int) { return false; }
#endif

WarpBackendPreference resolveRequestedWarpBackend() {
    const QString env = qEnvironmentVariable("PURRMO_FORCE_BACKEND").trimmed().toLower();
    if (env == QStringLiteral("cuda")) return WarpBackendPreference::Cuda;
    if (env == QStringLiteral("gl") || env == QStringLiteral("opengl")) return WarpBackendPreference::OpenGlCompute;
    if (env == QStringLiteral("cpu")) return WarpBackendPreference::Cpu;
    return WarpBackendPreference::Auto;
}

std::unique_ptr<IVideoWarpEngine> createBestVideoWarpEngine(
    int workWidth,
    int workHeight,
    int targetWidth,
    int targetHeight,
    int rotationDegrees,
    bool useBt709,
    SmoothnessPreset preset,
    WarpBackendPreference preference) {
    if (preference == WarpBackendPreference::Cpu) {
        return std::make_unique<CpuRenderEngine>(
            workWidth, workHeight, targetWidth, targetHeight, rotationDegrees, useBt709, preset);
    }

    if (preference == WarpBackendPreference::Cuda || preference == WarpBackendPreference::Auto) {
#if PURRMO_HAS_CUDA
        if (probeCudaDevice().available) {
            auto cuda = std::make_unique<CudaRenderEngine>(
                workWidth, workHeight, targetWidth, targetHeight, rotationDegrees, useBt709, preset);
            if (cuda->isInitialized()) {
                return cuda;
            }
        }
#endif
        if (preference == WarpBackendPreference::Cuda) {
            return {};
        }
    }

    if (preference == WarpBackendPreference::OpenGlCompute || preference == WarpBackendPreference::Auto) {
        const bool allowSw = (preference == WarpBackendPreference::OpenGlCompute);
        auto gl = std::make_unique<GlComputeRenderEngine>(
            workWidth, workHeight, targetWidth, targetHeight, rotationDegrees, useBt709, preset, allowSw);
        if (gl->isInitialized()) {
            return gl;
        }
        if (preference == WarpBackendPreference::OpenGlCompute) {
            return {};
        }
    }

    return std::make_unique<CpuRenderEngine>(
        workWidth, workHeight, targetWidth, targetHeight, rotationDegrees, useBt709, preset);
}

} // namespace purrmo
