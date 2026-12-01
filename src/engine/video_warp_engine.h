#pragma once

#include "models/purrmo_types.h"
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace purrmo {

struct FlowField {
    int width = 0;
    int height = 0;
    std::vector<float> data; // interleaved (dx, dy) in full-frame pixel units
};

enum class WarpBackendPreference {
    Auto = 0,
    Cuda = 1,
    OpenGlCompute = 2,
    Cpu = 3
};

std::pair<int, int> computeFlowBaseDimensions(
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset);

/**
 * Common optical-flow + bidirectional frame warping engine interface implemented
 * across all supported compute backends:
 *  - CudaRenderEngine      (NVIDIA CUDA zero-copy NVDEC/NVENC + host fallback)
 *  - GlComputeRenderEngine (Universal OpenGL 4.3 Compute Shader for AMD/Intel/NVIDIA)
 *  - CpuRenderEngine       (Multi-core C++17 DIS fallback for headless/older systems)
 */
class IVideoWarpEngine {
public:
    virtual ~IVideoWarpEngine() = default;

    virtual bool isInitialized() const = 0;
    virtual QString backendDisplayName() const = 0;
    virtual QString backendShortTag() const = 0;
    virtual bool supportsZeroCopyCudaFrames() const { return false; }

    virtual int baseFlowWidth() const = 0;
    virtual int baseFlowHeight() const = 0;
    virtual QString lastError() const = 0;

    virtual bool waitForExternalCudaStream(void *) { return true; }

    virtual bool uploadFirstFrameFromCudaNv12(
        const uint8_t *, int,
        const uint8_t *, int,
        int, int, bool) {
        return false;
    }

    virtual bool advanceAndUploadFromCudaNv12(
        const uint8_t *, int,
        const uint8_t *, int,
        int, int, bool,
        bool) {
        return false;
    }

    virtual bool uploadFirstFrameFromHostYuv420P(
        const uint8_t *yPtr, int yStride,
        const uint8_t *uPtr, int uStride,
        const uint8_t *vPtr, int vStride,
        int srcW, int srcH) = 0;

    virtual bool advanceAndUploadFromHostYuv420P(
        const uint8_t *yPtr, int yStride,
        const uint8_t *uPtr, int uStride,
        const uint8_t *vPtr, int vStride,
        int srcW, int srcH,
        bool computeFlow) = 0;

    virtual bool uploadFirstFrameFromHostNv12(
        const uint8_t *yPtr, int yStride,
        const uint8_t *uvPtr, int uvStride,
        int srcW, int srcH) = 0;

    virtual bool advanceAndUploadFromHostNv12(
        const uint8_t *yPtr, int yStride,
        const uint8_t *uvPtr, int uvStride,
        int srcW, int srcH,
        bool computeFlow) = 0;

    virtual bool warpFrameToCudaNv12(
        float,
        uint8_t *, int,
        uint8_t *, int) {
        return false;
    }

    virtual bool warpFrameToHostNv12(
        float t,
        uint8_t *dstY, int dstYStride,
        uint8_t *dstUV, int dstUVStride) = 0;

    virtual bool warpFrameToHostYuv420P(
        float t,
        uint8_t *dstY, int dstYStride,
        uint8_t *dstU, int dstUStride,
        uint8_t *dstV, int dstVStride) = 0;
};

WarpBackendPreference resolveRequestedWarpBackend();

std::unique_ptr<IVideoWarpEngine> createBestVideoWarpEngine(
    int workWidth,
    int workHeight,
    int targetWidth,
    int targetHeight,
    int rotationDegrees,
    bool useBt709,
    SmoothnessPreset preset,
    WarpBackendPreference preference = WarpBackendPreference::Auto);

} // namespace purrmo
