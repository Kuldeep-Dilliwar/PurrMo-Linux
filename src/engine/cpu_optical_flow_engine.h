#pragma once

#include "engine/video_warp_engine.h"
#include "models/purrmo_types.h"
#include <memory>

namespace purrmo {

FlowField computeOpticalFlowCpu(
    const float *prevGray,
    const float *currGray,
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset);

/**
 * Portable multi-core C++17 pyramidal DIS optical-flow & bidirectional warper.
 * Works on any Linux CPU architecture or headless environment when neither CUDA
 * nor hardware OpenGL 4.3 Compute is available.
 */
class CpuRenderEngine final : public IVideoWarpEngine {
public:
    CpuRenderEngine(
        int workWidth,
        int workHeight,
        int targetWidth,
        int targetHeight,
        int rotationDegrees,
        bool useBt709,
        SmoothnessPreset preset);
    ~CpuRenderEngine() override;

    CpuRenderEngine(const CpuRenderEngine &) = delete;
    CpuRenderEngine &operator=(const CpuRenderEngine &) = delete;

    bool isInitialized() const override;
    QString backendDisplayName() const override;
    QString backendShortTag() const override { return QStringLiteral("CPU"); }

    int baseFlowWidth() const override;
    int baseFlowHeight() const override;
    QString lastError() const override;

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
