#pragma once

#include "engine/video_warp_engine.h"
#include "models/purrmo_types.h"
#include <memory>

namespace purrmo {

struct GlComputeDeviceInfo {
    bool available = false;
    bool computeSupported = false;
    bool isHardwareGpu = false;
    QString renderer;
    QString vendor;
    QString versionString;
    int majorVersion = 0;
    int minorVersion = 0;
};

GlComputeDeviceInfo probeGlComputeDevice();

FlowField computeOpticalFlowGl(
    const float *prevGray,
    const float *currGray,
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset);

/**
 * Universal OpenGL 4.3 Compute Shader optical-flow & bidirectional warping engine.
 * Works natively across AMD Radeon (Mesa radeonsi/RADV), Intel Arc/Iris/UHD,
 * NVIDIA OpenGL drivers (even when built without CUDA Toolkit), and other GL 4.3+ GPUs.
 */
class GlComputeRenderEngine final : public IVideoWarpEngine {
public:
    GlComputeRenderEngine(
        int workWidth,
        int workHeight,
        int targetWidth,
        int targetHeight,
        int rotationDegrees,
        bool useBt709,
        SmoothnessPreset preset,
        bool allowSoftwareGl = false);
    ~GlComputeRenderEngine() override;

    GlComputeRenderEngine(const GlComputeRenderEngine &) = delete;
    GlComputeRenderEngine &operator=(const GlComputeRenderEngine &) = delete;

    bool isInitialized() const override;
    QString backendDisplayName() const override;
    QString backendShortTag() const override { return QStringLiteral("OpenGL GPU"); }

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
