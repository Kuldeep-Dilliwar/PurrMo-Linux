#pragma once

#include "engine/video_warp_engine.h"
#include "models/purrmo_types.h"
#include <cstdint>
#include <memory>

namespace purrmo {

struct CudaDeviceInfo {
    bool available = false;
    int deviceCount = 0;
    QString deviceName;
    QString computeCapability;
    int multiProcessorCount = 0;
    int totalVramMb = 0;
    int cudaRuntimeVersion = 0;
    int cudaDriverVersion = 0;
};

CudaDeviceInfo probeCudaDevice();

/**
 * Direct host-facing test/utility entry point that runs the full NVIDIA CUDA pyramidal
 * DIS optical flow kernel on a pair of grayscale frames and returns (dx, dy) in full-frame pixels.
 */
FlowField computeOpticalFlowCuda(
    const float *prevGray,
    const float *currGray,
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset);

/**
 * Persistent zero-churn GPU workspace living on the NVIDIA GPU for the duration of a render job.
 */
class CudaRenderEngine final : public IVideoWarpEngine {
public:
    CudaRenderEngine(
        int workWidth,
        int workHeight,
        int targetWidth,
        int targetHeight,
        int rotationDegrees,
        bool useBt709,
        SmoothnessPreset preset);
    ~CudaRenderEngine() override;

    CudaRenderEngine(const CudaRenderEngine &) = delete;
    CudaRenderEngine &operator=(const CudaRenderEngine &) = delete;

    bool isInitialized() const override;
    QString backendDisplayName() const override { return QStringLiteral("NVIDIA CUDA"); }
    QString backendShortTag() const override { return QStringLiteral("CUDA"); }
    bool supportsZeroCopyCudaFrames() const override { return true; }

    int baseFlowWidth() const override;
    int baseFlowHeight() const override;
    QString lastError() const override;
    bool waitForExternalCudaStream(void *cuStreamOpaque) override;

    bool uploadFirstFrameFromCudaNv12(
        const uint8_t *d_srcY, int srcYStride,
        const uint8_t *d_srcUV, int srcUVStride,
        int srcW, int srcH, bool is10BitP010) override;

    bool advanceAndUploadFromCudaNv12(
        const uint8_t *d_srcY, int srcYStride,
        const uint8_t *d_srcUV, int srcUVStride,
        int srcW, int srcH, bool is10BitP010,
        bool computeFlow) override;

    bool uploadFirstFrameFromHostYuv420P(
        const uint8_t *yPtr, int yStride,
        const uint8_t *uPtr, int uStride,
        const uint8_t *vPtr, int vStride,
        int srcW, int srcH) override;

    bool advanceAndUploadFromHostYuv420P(
        const uint8_t *yPtr, int yStride,
        const uint8_t *uPtr, int uStride,
        const uint8_t *vPtr, int vStride,
        int srcW, int srcH,
        bool computeFlow) override;

    bool uploadFirstFrameFromHostNv12(
        const uint8_t *yPtr, int yStride,
        const uint8_t *uvPtr, int uvStride,
        int srcW, int srcH) override;

    bool advanceAndUploadFromHostNv12(
        const uint8_t *yPtr, int yStride,
        const uint8_t *uvPtr, int uvStride,
        int srcW, int srcH,
        bool computeFlow) override;

    bool warpFrameToCudaNv12(
        float t,
        uint8_t *d_dstY, int dstYStride,
        uint8_t *d_dstUV, int dstUVStride) override;

    bool warpFrameToHostNv12(
        float t,
        uint8_t *dstY, int dstYStride,
        uint8_t *dstUV, int dstUVStride) override;

    bool warpFrameToHostYuv420P(
        float t,
        uint8_t *dstY, int dstYStride,
        uint8_t *dstU, int dstUStride,
        uint8_t *dstV, int dstVStride) override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace purrmo
