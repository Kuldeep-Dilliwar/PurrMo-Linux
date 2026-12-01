#include "cuda_optical_flow.cuh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cuda_runtime.h>

namespace purrmo {

namespace {

#define CUDA_CHECK(call)                                                       \
    do {                                                                       \
        cudaError_t err__ = (call);                                            \
        if (err__ != cudaSuccess) {                                            \
            std::fprintf(stderr, "[PurrMo CUDA] Error at %s:%d: %s\n",         \
                         __FILE__, __LINE__, cudaGetErrorString(err__));       \
            return false;                                                      \
        }                                                                      \
    } while (0)

__device__ __forceinline__ float sampleBilinearFloat(
    const float *__restrict__ img, int w, int h, float x, float y) {
    const float cx = fminf(fmaxf(x, 0.0f), static_cast<float>(w - 1));
    const float cy = fminf(fmaxf(y, 0.0f), static_cast<float>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = min(x0 + 1, w - 1);
    const int y1 = min(y0 + 1, h - 1);
    const float fx = cx - static_cast<float>(x0);
    const float fy = cy - static_cast<float>(y0);

    const float v00 = __ldg(&img[y0 * w + x0]);
    const float v10 = __ldg(&img[y0 * w + x1]);
    const float v01 = __ldg(&img[y1 * w + x0]);
    const float v11 = __ldg(&img[y1 * w + x1]);

    const float top = v00 + fx * (v10 - v00);
    const float bot = v01 + fx * (v11 - v01);
    return top + fy * (bot - top);
}

__device__ __forceinline__ float sampleBilinearU8Normalized(
    const uint8_t *__restrict__ plane, int w, int h, int stride, float uNorm, float vNorm) {
    const float fxCoord = fminf(fmaxf(uNorm * static_cast<float>(w) - 0.5f, 0.0f), static_cast<float>(w - 1));
    const float fyCoord = fminf(fmaxf(vNorm * static_cast<float>(h) - 0.5f, 0.0f), static_cast<float>(h - 1));
    const int x0 = static_cast<int>(fxCoord);
    const int y0 = static_cast<int>(fyCoord);
    const int x1 = min(x0 + 1, w - 1);
    const int y1 = min(y0 + 1, h - 1);
    const float fx = fxCoord - static_cast<float>(x0);
    const float fy = fyCoord - static_cast<float>(y0);

    const float p00 = static_cast<float>(__ldg(&plane[y0 * stride + x0]));
    const float p10 = static_cast<float>(__ldg(&plane[y0 * stride + x1]));
    const float p01 = static_cast<float>(__ldg(&plane[y1 * stride + x0]));
    const float p11 = static_cast<float>(__ldg(&plane[y1 * stride + x1]));

    const float top = p00 + fx * (p10 - p00);
    const float bot = p01 + fx * (p11 - p01);
    return (top + fy * (bot - top)) * (1.0f / 255.0f);
}

__global__ void ingestNv12ToPlanarAndBaseGrayKernel(
    const uint8_t *srcY, int srcYStride,
    const uint8_t *srcUV, int srcUVStride,
    int srcW, int srcH, bool is10BitP010,
    uint8_t *dstY, uint8_t *dstU, uint8_t *dstV,
    int dstW, int dstH) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= dstW || y >= dstH) return;

    const int sy = min((y * srcH) / dstH, srcH - 1);
    const int sx = min((x * srcW) / dstW, srcW - 1);

    uint8_t yVal;
    if (is10BitP010) {
        const uint16_t *row16 = reinterpret_cast<const uint16_t *>(srcY + sy * srcYStride);
        yVal = static_cast<uint8_t>(row16[sx] >> 8);
    } else {
        yVal = srcY[sy * srcYStride + sx];
    }
    dstY[y * dstW + x] = yVal;

    if ((x & 1) == 0 && (y & 1) == 0) {
        const int dstCW = max(1, dstW / 2);
        const int dstCH = max(1, dstH / 2);
        const int cx = x >> 1;
        const int cy = y >> 1;
        if (cx < dstCW && cy < dstCH) {
            const int srcCW = max(1, srcW / 2);
            const int srcCH = max(1, srcH / 2);
            const int scx = min((cx * srcCW) / dstCW, srcCW - 1);
            const int scy = min((cy * srcCH) / dstCH, srcCH - 1);
            if (is10BitP010) {
                const uint16_t *uvRow16 = reinterpret_cast<const uint16_t *>(srcUV + scy * srcUVStride);
                dstU[cy * dstCW + cx] = static_cast<uint8_t>(uvRow16[scx * 2] >> 8);
                dstV[cy * dstCW + cx] = static_cast<uint8_t>(uvRow16[scx * 2 + 1] >> 8);
            } else {
                const uint8_t *uvRow = srcUV + scy * srcUVStride;
                dstU[cy * dstCW + cx] = uvRow[scx * 2];
                dstV[cy * dstCW + cx] = uvRow[scx * 2 + 1];
            }
        }
    }
}

__global__ void resampleYuv420PKernel(
    const uint8_t *srcY, int srcYStride,
    const uint8_t *srcU, int srcUStride,
    const uint8_t *srcV, int srcVStride,
    int srcW, int srcH,
    uint8_t *dstY, uint8_t *dstU, uint8_t *dstV,
    int dstW, int dstH) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= dstW || y >= dstH) return;

    const int sy = min((y * srcH) / dstH, srcH - 1);
    const int sx = min((x * srcW) / dstW, srcW - 1);
    dstY[y * dstW + x] = srcY[sy * srcYStride + sx];

    if ((x & 1) == 0 && (y & 1) == 0) {
        const int dstCW = max(1, dstW / 2);
        const int dstCH = max(1, dstH / 2);
        const int cx = x >> 1;
        const int cy = y >> 1;
        if (cx < dstCW && cy < dstCH) {
            const int srcCW = max(1, srcW / 2);
            const int srcCH = max(1, srcH / 2);
            const int scx = min((cx * srcCW) / dstCW, srcCW - 1);
            const int scy = min((cy * srcCH) / dstCH, srcCH - 1);
            dstU[cy * dstCW + cx] = srcU[scy * srcUStride + scx];
            dstV[cy * dstCW + cx] = srcV[scy * srcVStride + scx];
        }
    }
}

__global__ void extractBaseGrayFromYPlaneKernel(
    const uint8_t *yPlane, int yW, int yH,
    float *baseGray, int baseW, int baseH) {
    const int bx = blockIdx.x * blockDim.x + threadIdx.x;
    const int by = blockIdx.y * blockDim.y + threadIdx.y;
    if (bx >= baseW || by >= baseH) return;

    const float rx = static_cast<float>(yW) / static_cast<float>(baseW);
    const float ry = static_cast<float>(yH) / static_cast<float>(baseH);
    const float sx = fminf(fmaxf((static_cast<float>(bx) + 0.5f) * rx - 0.5f, 0.0f), static_cast<float>(yW - 1));
    const float sy = fminf(fmaxf((static_cast<float>(by) + 0.5f) * ry - 0.5f, 0.0f), static_cast<float>(yH - 1));

    const int x0 = static_cast<int>(sx);
    const int y0 = static_cast<int>(sy);
    const int x1 = min(x0 + 1, yW - 1);
    const int y1 = min(y0 + 1, yH - 1);
    const float fx = sx - static_cast<float>(x0);
    const float fy = sy - static_cast<float>(y0);

    const float v00 = static_cast<float>(yPlane[y0 * yW + x0]);
    const float v10 = static_cast<float>(yPlane[y0 * yW + x1]);
    const float v01 = static_cast<float>(yPlane[y1 * yW + x0]);
    const float v11 = static_cast<float>(yPlane[y1 * yW + x1]);
    const float top = v00 + fx * (v10 - v00);
    const float bot = v01 + fx * (v11 - v01);
    baseGray[by * baseW + bx] = top + fy * (bot - top);
}

__global__ void downsampleBilinearGrayKernel(
    const float *src, int srcW, int srcH,
    float *dst, int dstW, int dstH) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= dstW || y >= dstH) return;

    const float rx = static_cast<float>(srcW) / static_cast<float>(dstW);
    const float ry = static_cast<float>(srcH) / static_cast<float>(dstH);
    const float sx = fminf(fmaxf((static_cast<float>(x) + 0.5f) * rx - 0.5f, 0.0f), static_cast<float>(srcW - 1));
    const float sy = fminf(fmaxf((static_cast<float>(y) + 0.5f) * ry - 0.5f, 0.0f), static_cast<float>(srcH - 1));
    dst[y * dstW + x] = sampleBilinearFloat(src, srcW, srcH, sx, sy);
}

__global__ void downsampleHalfGrayKernel(
    const float *src, int srcW, int srcH,
    float *dst, int dstW, int dstH) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= dstW || y >= dstH) return;

    const int sy0 = min(y * 2, srcH - 1);
    const int sy1 = min(sy0 + 1, srcH - 1);
    const int sx0 = min(x * 2, srcW - 1);
    const int sx1 = min(sx0 + 1, srcW - 1);

    dst[y * dstW + x] = 0.25f * (
        src[sy0 * srcW + sx0] + src[sy0 * srcW + sx1] +
        src[sy1 * srcW + sx0] + src[sy1 * srcW + sx1]);
}

__global__ void upsampleFlowKernel(
    const float *srcU, const float *srcV, int srcW, int srcH,
    float *dstU, float *dstV, int dstW, int dstH) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= dstW || y >= dstH) return;

    const float sxScale = static_cast<float>(srcW) / static_cast<float>(dstW);
    const float syScale = static_cast<float>(srcH) / static_cast<float>(dstH);
    const float multX = static_cast<float>(dstW) / static_cast<float>(srcW);
    const float multY = static_cast<float>(dstH) / static_cast<float>(srcH);

    const float sx = fminf(fmaxf((static_cast<float>(x) + 0.5f) * sxScale - 0.5f, 0.0f), static_cast<float>(srcW - 1));
    const float sy = fminf(fmaxf((static_cast<float>(y) + 0.5f) * syScale - 0.5f, 0.0f), static_cast<float>(srcH - 1));

    dstU[y * dstW + x] = sampleBilinearFloat(srcU, srcW, srcH, sx, sy) * multX;
    dstV[y * dstW + x] = sampleBilinearFloat(srcV, srcW, srcH, sx, sy) * multY;
}

__global__ void computeGradientsKernel(
    const float *prev, int w, int h,
    float *ix, float *iy) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;

    const int idx = y * w + x;
    if (x == 0 || y == 0 || x == w - 1 || y == h - 1) {
        ix[idx] = 0.0f;
        iy[idx] = 0.0f;
        return;
    }
    ix[idx] = 0.5f * (prev[idx + 1] - prev[idx - 1]);
    iy[idx] = 0.5f * (prev[idx + w] - prev[idx - w]);
}

__global__ void solvePatchesDisKernel(
    int w, int h, int patchRadius, int stride, int iterations,
    int gridW, int gridH,
    const float *prev, const float *curr,
    const float *ix, const float *iy,
    const float *flowU, const float *flowV,
    float *patchOutU, float *patchOutV,
    float maxLocalDelta, float regLambda) {
    const int gx = blockIdx.x * blockDim.x + threadIdx.x;
    const int gy = blockIdx.y * blockDim.y + threadIdx.y;
    if (gx >= gridW || gy >= gridH) return;

    const int px = patchRadius + gx * stride;
    const int py = patchRadius + gy * stride;
    const int centerIdx = py * w + px;

    float u = flowU[centerIdx];
    float v = flowV[centerIdx];

    float sxx = regLambda;
    float sxy = 0.0f;
    float syy = regLambda;

    for (int dy = -patchRadius; dy <= patchRadius; ++dy) {
        const int row = (py + dy) * w;
        for (int dx = -patchRadius; dx <= patchRadius; ++dx) {
            const int idx = row + (px + dx);
            const float gxVal = ix[idx];
            const float gyVal = iy[idx];
            sxx += gxVal * gxVal;
            sxy += gxVal * gyVal;
            syy += gyVal * gyVal;
        }
    }

    const float det = sxx * syy - sxy * sxy;
    if (det > 1e-3f) {
        const float invDet = 1.0f / det;
        const float h00 = syy * invDet;
        const float h01 = -sxy * invDet;
        const float h11 = sxx * invDet;
        const float maxSampleX = static_cast<float>(w - 1);
        const float maxSampleY = static_cast<float>(h - 1);

        for (int iter = 0; iter < iterations; ++iter) {
            float bx = 0.0f;
            float by = 0.0f;
            for (int dy = -patchRadius; dy <= patchRadius; ++dy) {
                const int sy = py + dy;
                const int row = sy * w;
                const float wy = fminf(fmaxf(static_cast<float>(sy) + v, 0.0f), maxSampleY);
                const int wy0 = static_cast<int>(wy);
                const int wy1 = min(wy0 + 1, h - 1);
                const float fy = wy - static_cast<float>(wy0);
                const int r0 = wy0 * w;
                const int r1 = wy1 * w;

                for (int dx = -patchRadius; dx <= patchRadius; ++dx) {
                    const int sx = px + dx;
                    const int idx = row + sx;
                    const float wx = fminf(fmaxf(static_cast<float>(sx) + u, 0.0f), maxSampleX);
                    const int wx0 = static_cast<int>(wx);
                    const int wx1 = min(wx0 + 1, w - 1);
                    const float fx = wx - static_cast<float>(wx0);

                    const float top = curr[r0 + wx0] + fx * (curr[r0 + wx1] - curr[r0 + wx0]);
                    const float bot = curr[r1 + wx0] + fx * (curr[r1 + wx1] - curr[r1 + wx0]);
                    const float cVal = top + fy * (bot - top);

                    const float diff = prev[idx] - cVal;
                    bx += ix[idx] * diff;
                    by += iy[idx] * diff;
                }
            }
            const float du = fminf(fmaxf(h00 * bx + h01 * by, -4.0f), 4.0f);
            const float dv = fminf(fmaxf(h01 * bx + h11 * by, -4.0f), 4.0f);
            u = fminf(fmaxf(u + du, -maxLocalDelta), maxLocalDelta);
            v = fminf(fmaxf(v + dv, -maxLocalDelta), maxLocalDelta);
            if (fabsf(du) < 0.05f && fabsf(dv) < 0.05f) break;
        }
    }

    const int pIdx = gy * gridW + gx;
    patchOutU[pIdx] = u;
    patchOutV[pIdx] = v;
}

__global__ void densifyGatherKernel(
    int w, int h, int patchRadius, int stride, int gridW, int gridH,
    const float *prev, const float *curr,
    const float *patchOutU, const float *patchOutV,
    float *flowU, float *flowV) {
    const int sx = blockIdx.x * blockDim.x + threadIdx.x;
    const int sy = blockIdx.y * blockDim.y + threadIdx.y;
    if (sx >= w || sy >= h) return;

    // Patches whose center py satisfies |py - sy| <= patchRadius:
    // patchRadius + gy * stride in [sy - patchRadius, sy + patchRadius]
    const int minGy = max(0, (sy - 2 * patchRadius + stride - 1) / stride);
    const int maxGy = min(gridH - 1, sy / stride);
    const int minGx = max(0, (sx - 2 * patchRadius + stride - 1) / stride);
    const int maxGx = min(gridW - 1, sx / stride);

    const float prevVal = prev[sy * w + sx];
    const float maxSampleX = static_cast<float>(w - 1);
    const float maxSampleY = static_cast<float>(h - 1);

    float sumU = 0.0f;
    float sumV = 0.0f;
    float sumW = 0.0f;

    for (int gy = minGy; gy <= maxGy; ++gy) {
        const int py = patchRadius + gy * stride;
        if (abs(py - sy) > patchRadius) continue;
        for (int gx = minGx; gx <= maxGx; ++gx) {
            const int px = patchRadius + gx * stride;
            if (abs(px - sx) > patchRadius) continue;

            const int pIdx = gy * gridW + gx;
            const float u = patchOutU[pIdx];
            const float v = patchOutV[pIdx];

            const float wx = fminf(fmaxf(static_cast<float>(sx) + u, 0.0f), maxSampleX);
            const float wy = fminf(fmaxf(static_cast<float>(sy) + v, 0.0f), maxSampleY);
            const float cVal = sampleBilinearFloat(curr, w, h, wx, wy);

            const float err = fabsf(prevVal - cVal);
            const float weight = 1.0f / (1.0f + err * 0.15f);
            sumU += u * weight;
            sumV += v * weight;
            sumW += weight;
        }
    }

    if (sumW > 1e-4f) {
        const int idx = sy * w + sx;
        flowU[idx] = sumU / sumW;
        flowV[idx] = sumV / sumW;
    }
}

__global__ void boxSmoothHorizontalKernel(const float *src, float *dst, int w, int h) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;
    const int row = y * w;
    if (x == 0 || x == w - 1) {
        dst[row + x] = src[row + x];
    } else {
        dst[row + x] = 0.25f * src[row + x - 1] + 0.5f * src[row + x] + 0.25f * src[row + x + 1];
    }
}

__global__ void boxSmoothVerticalKernel(const float *src, float *dst, int w, int h) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;
    if (y == 0 || y == h - 1) {
        dst[y * w + x] = src[y * w + x];
    } else {
        dst[y * w + x] = 0.25f * src[(y - 1) * w + x] + 0.5f * src[y * w + x] + 0.25f * src[(y + 1) * w + x];
    }
}

__global__ void packScaledFlowKernel(
    const float *finestU, const float *finestV,
    float2 *packedFlow, int baseSize,
    float scaleX, float scaleY, float maxShiftX, float maxShiftY) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= baseSize) return;
    const float dx = fminf(fmaxf(finestU[i] * scaleX, -maxShiftX), maxShiftX);
    const float dy = fminf(fmaxf(finestV[i] * scaleY, -maxShiftY), maxShiftY);
    packedFlow[i] = make_float2(dx, dy);
}

__device__ __forceinline__ float3 yuvToRgbBt(float yRaw, float uRaw, float vRaw, bool useBt709) {
    const float y = fmaxf(0.0f, (yRaw - 0.0627451f) * 1.16438356f);
    const float u = uRaw - 0.5f;
    const float v = vRaw - 0.5f;
    if (useBt709) {
        return make_float3(
            fminf(fmaxf(y + 1.792741f * v, 0.0f), 1.0f),
            fminf(fmaxf(y - 0.213249f * u - 0.532909f * v, 0.0f), 1.0f),
            fminf(fmaxf(y + 2.112402f * u, 0.0f), 1.0f));
    }
    return make_float3(
        fminf(fmaxf(y + 1.596027f * v, 0.0f), 1.0f),
        fminf(fmaxf(y - 0.391762f * u - 0.812968f * v, 0.0f), 1.0f),
        fminf(fmaxf(y + 2.017232f * u, 0.0f), 1.0f));
}

__device__ __forceinline__ void mapOutputUvToSourceUv(
    float uOut, float vOut, int rotNorm, float &uSrc, float &vSrc) {
    switch (rotNorm) {
    case 90:
        uSrc = vOut;
        vSrc = 1.0f - uOut;
        break;
    case 180:
        uSrc = 1.0f - uOut;
        vSrc = 1.0f - vOut;
        break;
    case 270:
        uSrc = 1.0f - vOut;
        vSrc = uOut;
        break;
    default:
        uSrc = uOut;
        vSrc = vOut;
        break;
    }
}

__device__ __forceinline__ float3 sampleWarpedRgbAtOutputUv(
    float uOut, float vOut, int rotNorm,
    const uint8_t *prevY, const uint8_t *prevU, const uint8_t *prevV,
    const uint8_t *currY, const uint8_t *currU, const uint8_t *currV,
    int workW, int workH, int chromaW, int chromaH,
    const float2 *flowField, int flowW, int flowH,
    float uT, bool useBt709) {
    float uSrc, vSrc;
    mapOutputUvToSourceUv(uOut, vOut, rotNorm, uSrc, vSrc);

    const float fxCoord = fminf(fmaxf(uSrc * static_cast<float>(flowW) - 0.5f, 0.0f), static_cast<float>(flowW - 1));
    const float fyCoord = fminf(fmaxf(vSrc * static_cast<float>(flowH) - 0.5f, 0.0f), static_cast<float>(flowH - 1));
    const int fx0 = static_cast<int>(fxCoord);
    const int fy0 = static_cast<int>(fyCoord);
    const int fx1 = min(fx0 + 1, flowW - 1);
    const int fy1 = min(fy0 + 1, flowH - 1);
    const float wx = fxCoord - static_cast<float>(fx0);
    const float wy = fyCoord - static_cast<float>(fy0);

    const float2 f00 = __ldg(&flowField[fy0 * flowW + fx0]);
    const float2 f10 = __ldg(&flowField[fy0 * flowW + fx1]);
    const float2 f01 = __ldg(&flowField[fy1 * flowW + fx0]);
    const float2 f11 = __ldg(&flowField[fy1 * flowW + fx1]);
    const float flowDx = (f00.x + wx * (f10.x - f00.x)) + wy * ((f01.x + wx * (f11.x - f01.x)) - (f00.x + wx * (f10.x - f00.x)));
    const float flowDy = (f00.y + wx * (f10.y - f00.y)) + wy * ((f01.y + wx * (f11.y - f01.y)) - (f00.y + wx * (f10.y - f00.y)));

    const float invW = 1.0f / static_cast<float>(workW);
    const float invH = 1.0f / static_cast<float>(workH);

    const float prevUCoord = fminf(fmaxf(uSrc - flowDx * uT * invW, 0.0f), 1.0f);
    const float prevVCoord = fminf(fmaxf(vSrc - flowDy * uT * invH, 0.0f), 1.0f);
    const float currUCoord = fminf(fmaxf(uSrc + flowDx * (1.0f - uT) * invW, 0.0f), 1.0f);
    const float currVCoord = fminf(fmaxf(vSrc + flowDy * (1.0f - uT) * invH, 0.0f), 1.0f);

    const float py = sampleBilinearU8Normalized(prevY, workW, workH, workW, prevUCoord, prevVCoord);
    const float pu = sampleBilinearU8Normalized(prevU, chromaW, chromaH, chromaW, prevUCoord, prevVCoord);
    const float pv = sampleBilinearU8Normalized(prevV, chromaW, chromaH, chromaW, prevUCoord, prevVCoord);

    const float cy = sampleBilinearU8Normalized(currY, workW, workH, workW, currUCoord, currVCoord);
    const float cu = sampleBilinearU8Normalized(currU, chromaW, chromaH, chromaW, currUCoord, currVCoord);
    const float cv = sampleBilinearU8Normalized(currV, chromaW, chromaH, chromaW, currUCoord, currVCoord);

    const float3 rgbPrev = yuvToRgbBt(py, pu, pv, useBt709);
    const float3 rgbCurr = yuvToRgbBt(cy, cu, cv, useBt709);

    return make_float3(
        rgbPrev.x + (rgbCurr.x - rgbPrev.x) * uT,
        rgbPrev.y + (rgbCurr.y - rgbPrev.y) * uT,
        rgbPrev.z + (rgbCurr.z - rgbPrev.z) * uT);
}

__global__ void warpToNv12YKernel(
    const uint8_t *prevY, const uint8_t *prevU, const uint8_t *prevV,
    const uint8_t *currY, const uint8_t *currU, const uint8_t *currV,
    int workW, int workH, int chromaW, int chromaH,
    const float2 *flowField, int flowW, int flowH,
    int targetW, int targetH, int rotNorm,
    float uT, bool useBt709,
    uint8_t *dstY, int dstYStride) {
    const int ox = blockIdx.x * blockDim.x + threadIdx.x;
    const int oy = blockIdx.y * blockDim.y + threadIdx.y;
    if (ox >= targetW || oy >= targetH) return;

    const float uOut = (static_cast<float>(ox) + 0.5f) / static_cast<float>(targetW);
    const float vOut = (static_cast<float>(oy) + 0.5f) / static_cast<float>(targetH);

    const float3 rgb = sampleWarpedRgbAtOutputUv(
        uOut, vOut, rotNorm,
        prevY, prevU, prevV, currY, currU, currV,
        workW, workH, chromaW, chromaH,
        flowField, flowW, flowH, uT, useBt709);

    const float luma = useBt709
                           ? (0.2126f * rgb.x + 0.7152f * rgb.y + 0.0722f * rgb.z)
                           : (0.2990f * rgb.x + 0.5870f * rgb.y + 0.1140f * rgb.z);
    const int yInt = __float2int_rn(16.0f + 219.0f * luma);
    dstY[oy * dstYStride + ox] = static_cast<uint8_t>(min(max(yInt, 16), 235));
}

__global__ void warpToNv12UVKernel(
    const uint8_t *prevY, const uint8_t *prevU, const uint8_t *prevV,
    const uint8_t *currY, const uint8_t *currU, const uint8_t *currV,
    int workW, int workH, int chromaW, int chromaH,
    const float2 *flowField, int flowW, int flowH,
    int targetW, int targetH, int rotNorm,
    float uT, bool useBt709,
    uint8_t *dstUV, int dstUVStride) {
    const int targetCW = max(1, targetW / 2);
    const int targetCH = max(1, targetH / 2);
    const int cx = blockIdx.x * blockDim.x + threadIdx.x;
    const int cy = blockIdx.y * blockDim.y + threadIdx.y;
    if (cx >= targetCW || cy >= targetCH) return;

    const float uOut = (static_cast<float>(cx * 2) + 1.0f) / static_cast<float>(targetW);
    const float vOut = (static_cast<float>(cy * 2) + 1.0f) / static_cast<float>(targetH);

    const float3 rgb = sampleWarpedRgbAtOutputUv(
        uOut, vOut, rotNorm,
        prevY, prevU, prevV, currY, currU, currV,
        workW, workH, chromaW, chromaH,
        flowField, flowW, flowH, uT, useBt709);

    float uF, vF;
    if (useBt709) {
        uF = 128.0f + 224.0f * (-0.114572f * rgb.x - 0.385428f * rgb.y + 0.500000f * rgb.z);
        vF = 128.0f + 224.0f * (0.500000f * rgb.x - 0.454153f * rgb.y - 0.045847f * rgb.z);
    } else {
        uF = 128.0f + 224.0f * (-0.168736f * rgb.x - 0.331264f * rgb.y + 0.500000f * rgb.z);
        vF = 128.0f + 224.0f * (0.500000f * rgb.x - 0.418688f * rgb.y - 0.081312f * rgb.z);
    }
    const int uInt = __float2int_rn(uF);
    const int vInt = __float2int_rn(vF);
    uint8_t *row = dstUV + cy * dstUVStride;
    row[cx * 2] = static_cast<uint8_t>(min(max(uInt, 16), 240));
    row[cx * 2 + 1] = static_cast<uint8_t>(min(max(vInt, 16), 240));
}

__device__ __forceinline__ uint8_t rgbToLimitedY(const float3 &rgb, bool useBt709) {
    const float luma = useBt709
                           ? (0.2126f * rgb.x + 0.7152f * rgb.y + 0.0722f * rgb.z)
                           : (0.2990f * rgb.x + 0.5870f * rgb.y + 0.1140f * rgb.z);
    const int yInt = __float2int_rn(16.0f + 219.0f * luma);
    return static_cast<uint8_t>(min(max(yInt, 16), 235));
}

__global__ void warpToNv12FusedKernel(
    const uint8_t *__restrict__ prevY, const uint8_t *__restrict__ prevU, const uint8_t *__restrict__ prevV,
    const uint8_t *__restrict__ currY, const uint8_t *__restrict__ currU, const uint8_t *__restrict__ currV,
    int workW, int workH, int chromaW, int chromaH,
    const float2 *__restrict__ flowField, int flowW, int flowH,
    int targetW, int targetH, int rotNorm,
    float uT, bool useBt709,
    uint8_t *dstY, int dstYStride,
    uint8_t *dstUV, int dstUVStride) {
    const int targetCW = targetW >> 1;
    const int targetCH = targetH >> 1;
    const int cx = blockIdx.x * blockDim.x + threadIdx.x;
    const int cy = blockIdx.y * blockDim.y + threadIdx.y;
    if (cx >= targetCW || cy >= targetCH) return;

    const int ox = cx << 1;
    const int oy = cy << 1;
    const float invTW = 1.0f / static_cast<float>(targetW);
    const float invTH = 1.0f / static_cast<float>(targetH);

    const float u0 = (static_cast<float>(ox) + 0.5f) * invTW;
    const float u1 = (static_cast<float>(ox + 1) + 0.5f) * invTW;
    const float v0 = (static_cast<float>(oy) + 0.5f) * invTH;
    const float v1 = (static_cast<float>(oy + 1) + 0.5f) * invTH;

    const float3 rgb00 = sampleWarpedRgbAtOutputUv(
        u0, v0, rotNorm, prevY, prevU, prevV, currY, currU, currV,
        workW, workH, chromaW, chromaH, flowField, flowW, flowH, uT, useBt709);
    const float3 rgb10 = sampleWarpedRgbAtOutputUv(
        u1, v0, rotNorm, prevY, prevU, prevV, currY, currU, currV,
        workW, workH, chromaW, chromaH, flowField, flowW, flowH, uT, useBt709);
    const float3 rgb01 = sampleWarpedRgbAtOutputUv(
        u0, v1, rotNorm, prevY, prevU, prevV, currY, currU, currV,
        workW, workH, chromaW, chromaH, flowField, flowW, flowH, uT, useBt709);
    const float3 rgb11 = sampleWarpedRgbAtOutputUv(
        u1, v1, rotNorm, prevY, prevU, prevV, currY, currU, currV,
        workW, workH, chromaW, chromaH, flowField, flowW, flowH, uT, useBt709);

    const uchar2 yTop = make_uchar2(rgbToLimitedY(rgb00, useBt709), rgbToLimitedY(rgb10, useBt709));
    const uchar2 yBot = make_uchar2(rgbToLimitedY(rgb01, useBt709), rgbToLimitedY(rgb11, useBt709));
    reinterpret_cast<uchar2 *>(dstY + oy * dstYStride)[cx] = yTop;
    reinterpret_cast<uchar2 *>(dstY + (oy + 1) * dstYStride)[cx] = yBot;

    // Average quad RGB cleanly for crisp 4:2:0 subsampled chroma with zero extra texture pass
    const float rC = 0.25f * (rgb00.x + rgb10.x + rgb01.x + rgb11.x);
    const float gC = 0.25f * (rgb00.y + rgb10.y + rgb01.y + rgb11.y);
    const float bC = 0.25f * (rgb00.z + rgb10.z + rgb01.z + rgb11.z);

    float uF, vF;
    if (useBt709) {
        uF = 128.0f + 224.0f * (-0.114572f * rC - 0.385428f * gC + 0.500000f * bC);
        vF = 128.0f + 224.0f * (0.500000f * rC - 0.454153f * gC - 0.045847f * bC);
    } else {
        uF = 128.0f + 224.0f * (-0.168736f * rC - 0.331264f * gC + 0.500000f * bC);
        vF = 128.0f + 224.0f * (0.500000f * rC - 0.418688f * gC - 0.081312f * bC);
    }
    const uchar2 uvPair = make_uchar2(
        static_cast<uint8_t>(min(max(__float2int_rn(uF), 16), 240)),
        static_cast<uint8_t>(min(max(__float2int_rn(vF), 16), 240)));
    reinterpret_cast<uchar2 *>(dstUV + cy * dstUVStride)[cx] = uvPair;
}

__global__ void nv12ToYuv420PKernel(
    const uint8_t *srcY, int srcYStride,
    const uint8_t *srcUV, int srcUVStride,
    int w, int h,
    uint8_t *dstY, int dstYStride,
    uint8_t *dstU, int dstUStride,
    uint8_t *dstV, int dstVStride) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;

    dstY[y * dstYStride + x] = srcY[y * srcYStride + x];
    if ((x & 1) == 0 && (y & 1) == 0) {
        const int cx = x >> 1;
        const int cy = y >> 1;
        if (cx < w / 2 && cy < h / 2) {
            const uint8_t *uvRow = srcUV + cy * srcUVStride;
            dstU[cy * dstUStride + cx] = uvRow[cx * 2];
            dstV[cy * dstVStride + cx] = uvRow[cx * 2 + 1];
        }
    }
}

struct LevelGpuBuffers {
    int width = 0;
    int height = 0;
    int patchGridW = 0;
    int patchGridH = 0;
    float *d_prev = nullptr;
    float *d_curr = nullptr;
    float *d_ix = nullptr;
    float *d_iy = nullptr;
    float *d_flowU = nullptr;
    float *d_flowV = nullptr;
    float *d_smoothTmp = nullptr;
    float *d_patchFlowU = nullptr;
    float *d_patchFlowV = nullptr;
};

static void freeLevelBuffers(std::vector<LevelGpuBuffers> &levels) {
    for (auto &lvl : levels) {
        cudaFree(lvl.d_prev);
        cudaFree(lvl.d_curr);
        cudaFree(lvl.d_ix);
        cudaFree(lvl.d_iy);
        cudaFree(lvl.d_flowU);
        cudaFree(lvl.d_flowV);
        cudaFree(lvl.d_smoothTmp);
        cudaFree(lvl.d_patchFlowU);
        cudaFree(lvl.d_patchFlowV);
    }
    levels.clear();
}

static bool allocateLevelBuffers(
    int baseW, int baseH, SmoothnessPreset preset,
    std::vector<LevelGpuBuffers> &outLevels) {
    const auto info = smoothnessInfo(preset);
    const int patchRadius = info.patchRadius;
    const int stride = std::max(2, patchRadius);

    int w = baseW;
    int h = baseH;
    for (int lvl = 0; lvl < info.pyramidLevels; ++lvl) {
        if (lvl > 0) {
            w /= 2;
            h /= 2;
            if (w < 20 || h < 20) break;
        }
        LevelGpuBuffers buf{};
        buf.width = w;
        buf.height = h;

        int gxCount = 0;
        for (int px = patchRadius; px < w - patchRadius; px += stride) gxCount++;
        int gyCount = 0;
        for (int py = patchRadius; py < h - patchRadius; py += stride) gyCount++;
        buf.patchGridW = gxCount;
        buf.patchGridH = gyCount;

        const size_t imgBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * sizeof(float);
        const size_t patchBytes = static_cast<size_t>(std::max(1, gxCount * gyCount)) * sizeof(float);

        if (cudaMalloc(&buf.d_prev, imgBytes) != cudaSuccess ||
            cudaMalloc(&buf.d_curr, imgBytes) != cudaSuccess ||
            cudaMalloc(&buf.d_ix, imgBytes) != cudaSuccess ||
            cudaMalloc(&buf.d_iy, imgBytes) != cudaSuccess ||
            cudaMalloc(&buf.d_flowU, imgBytes) != cudaSuccess ||
            cudaMalloc(&buf.d_flowV, imgBytes) != cudaSuccess ||
            cudaMalloc(&buf.d_smoothTmp, imgBytes) != cudaSuccess ||
            cudaMalloc(&buf.d_patchFlowU, patchBytes) != cudaSuccess ||
            cudaMalloc(&buf.d_patchFlowV, patchBytes) != cudaSuccess) {
            outLevels.push_back(buf);
            freeLevelBuffers(outLevels);
            return false;
        }
        outLevels.push_back(buf);
    }
    return !outLevels.empty();
}

inline dim3 coalescedBlock2D() {
    return dim3(32, 8);
}

inline dim3 gridFor2D(int w, int h) {
    return dim3((w + 31) / 32, (h + 7) / 8);
}

static bool runDisPyramidGpu(
    std::vector<LevelGpuBuffers> &levels,
    float2 *d_flowXY,
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset,
    cudaStream_t stream) {
    if (levels.empty()) return false;
    const auto info = smoothnessInfo(preset);
    const int patchRadius = info.patchRadius;
    const int stride = std::max(2, patchRadius);
    const int numLevels = static_cast<int>(levels.size());
    const dim3 block2D = coalescedBlock2D();

    for (int lvl = 1; lvl < numLevels; ++lvl) {
        const auto &finer = levels[lvl - 1];
        const auto &coarser = levels[lvl];
        const dim3 grid = gridFor2D(coarser.width, coarser.height);
        downsampleHalfGrayKernel<<<grid, block2D, 0, stream>>>(
            finer.d_prev, finer.width, finer.height,
            coarser.d_prev, coarser.width, coarser.height);
        downsampleHalfGrayKernel<<<grid, block2D, 0, stream>>>(
            finer.d_curr, finer.width, finer.height,
            coarser.d_curr, coarser.width, coarser.height);
    }

    auto &coarsest = levels.back();
    const size_t coarsestBytes = static_cast<size_t>(coarsest.width) * static_cast<size_t>(coarsest.height) * sizeof(float);
    CUDA_CHECK(cudaMemsetAsync(coarsest.d_flowU, 0, coarsestBytes, stream));
    CUDA_CHECK(cudaMemsetAsync(coarsest.d_flowV, 0, coarsestBytes, stream));

    for (int lvl = numLevels - 1; lvl >= 0; --lvl) {
        auto &buf = levels[lvl];
        const dim3 imgGrid = gridFor2D(buf.width, buf.height);

        if (lvl < numLevels - 1) {
            const auto &prevCoarse = levels[lvl + 1];
            upsampleFlowKernel<<<imgGrid, block2D, 0, stream>>>(
                prevCoarse.d_flowU, prevCoarse.d_flowV, prevCoarse.width, prevCoarse.height,
                buf.d_flowU, buf.d_flowV, buf.width, buf.height);
        }

        computeGradientsKernel<<<imgGrid, block2D, 0, stream>>>(
            buf.d_prev, buf.width, buf.height, buf.d_ix, buf.d_iy);

        if (buf.patchGridW > 0 && buf.patchGridH > 0) {
            const float maxLocalDelta = std::max(6.0f, static_cast<float>(std::min(buf.width, buf.height)) * 0.18f);
            const dim3 patchGrid = gridFor2D(buf.patchGridW, buf.patchGridH);
            solvePatchesDisKernel<<<patchGrid, block2D, 0, stream>>>(
                buf.width, buf.height, patchRadius, stride, info.iterationsPerLevel,
                buf.patchGridW, buf.patchGridH,
                buf.d_prev, buf.d_curr, buf.d_ix, buf.d_iy,
                buf.d_flowU, buf.d_flowV,
                buf.d_patchFlowU, buf.d_patchFlowV,
                maxLocalDelta, 40.0f);

            densifyGatherKernel<<<imgGrid, block2D, 0, stream>>>(
                buf.width, buf.height, patchRadius, stride, buf.patchGridW, buf.patchGridH,
                buf.d_prev, buf.d_curr,
                buf.d_patchFlowU, buf.d_patchFlowV,
                buf.d_flowU, buf.d_flowV);
        }

        for (int s = 0; s < info.smoothingPasses; ++s) {
            boxSmoothHorizontalKernel<<<imgGrid, block2D, 0, stream>>>(buf.d_flowU, buf.d_smoothTmp, buf.width, buf.height);
            boxSmoothVerticalKernel<<<imgGrid, block2D, 0, stream>>>(buf.d_smoothTmp, buf.d_flowU, buf.width, buf.height);
            boxSmoothHorizontalKernel<<<imgGrid, block2D, 0, stream>>>(buf.d_flowV, buf.d_smoothTmp, buf.width, buf.height);
            boxSmoothVerticalKernel<<<imgGrid, block2D, 0, stream>>>(buf.d_smoothTmp, buf.d_flowV, buf.width, buf.height);
        }
    }

    const auto &finest = levels[0];
    const int baseSize = finest.width * finest.height;
    const float scaleX = static_cast<float>(frameWidth) / static_cast<float>(finest.width);
    const float scaleY = static_cast<float>(frameHeight) / static_cast<float>(finest.height);
    const float maxShiftX = static_cast<float>(frameWidth) * 0.22f;
    const float maxShiftY = static_cast<float>(frameHeight) * 0.22f;

    const int threads1D = 256;
    const int blocks1D = (baseSize + threads1D - 1) / threads1D;
    packScaledFlowKernel<<<blocks1D, threads1D, 0, stream>>>(
        finest.d_flowU, finest.d_flowV, d_flowXY, baseSize,
        scaleX, scaleY, maxShiftX, maxShiftY);

    return cudaGetLastError() == cudaSuccess;
}

} // namespace

CudaDeviceInfo probeCudaDevice() {
    CudaDeviceInfo out;
    int count = 0;
    if (cudaGetDeviceCount(&count) != cudaSuccess || count <= 0) {
        return out;
    }
    cudaDeviceProp prop{};
    if (cudaGetDeviceProperties(&prop, 0) != cudaSuccess) {
        return out;
    }
    int rtVer = 0;
    int drvVer = 0;
    cudaRuntimeGetVersion(&rtVer);
    cudaDriverGetVersion(&drvVer);

    out.available = true;
    out.deviceCount = count;
    out.deviceName = QString::fromUtf8(prop.name).trimmed();
    out.computeCapability = QStringLiteral("%1.%2").arg(prop.major).arg(prop.minor);
    out.multiProcessorCount = prop.multiProcessorCount;
    out.totalVramMb = static_cast<int>(prop.totalGlobalMem / (1024ULL * 1024ULL));
    out.cudaRuntimeVersion = rtVer;
    out.cudaDriverVersion = drvVer;
    return out;
}

FlowField computeOpticalFlowCuda(
    const float *prevGray,
    const float *currGray,
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset) {
    FlowField result;
    auto [baseW, baseH] = computeFlowBaseDimensions(frameWidth, frameHeight, preset);
    result.width = baseW;
    result.height = baseH;
    result.data.resize(static_cast<size_t>(baseW) * static_cast<size_t>(baseH) * 2, 0.0f);

    if (cudaSetDevice(0) != cudaSuccess) return result;

    std::vector<LevelGpuBuffers> levels;
    if (!allocateLevelBuffers(baseW, baseH, preset, levels)) return result;

    float *d_inPrev = nullptr;
    float *d_inCurr = nullptr;
    float2 *d_flowXY = nullptr;
    const size_t fullBytes = static_cast<size_t>(frameWidth) * static_cast<size_t>(frameHeight) * sizeof(float);
    const size_t flowBytes = static_cast<size_t>(baseW) * static_cast<size_t>(baseH) * sizeof(float2);

    cudaStream_t stream = nullptr;
    cudaStreamCreate(&stream);

    if (cudaMalloc(&d_inPrev, fullBytes) == cudaSuccess &&
        cudaMalloc(&d_inCurr, fullBytes) == cudaSuccess &&
        cudaMalloc(&d_flowXY, flowBytes) == cudaSuccess) {
        cudaMemcpyAsync(d_inPrev, prevGray, fullBytes, cudaMemcpyHostToDevice, stream);
        cudaMemcpyAsync(d_inCurr, currGray, fullBytes, cudaMemcpyHostToDevice, stream);

        const dim3 block = coalescedBlock2D();
        const dim3 grid = gridFor2D(baseW, baseH);
        if (frameWidth == baseW && frameHeight == baseH) {
            cudaMemcpyAsync(levels[0].d_prev, d_inPrev, flowBytes / 2, cudaMemcpyDeviceToDevice, stream);
            cudaMemcpyAsync(levels[0].d_curr, d_inCurr, flowBytes / 2, cudaMemcpyDeviceToDevice, stream);
        } else {
            downsampleBilinearGrayKernel<<<grid, block, 0, stream>>>(
                d_inPrev, frameWidth, frameHeight, levels[0].d_prev, baseW, baseH);
            downsampleBilinearGrayKernel<<<grid, block, 0, stream>>>(
                d_inCurr, frameWidth, frameHeight, levels[0].d_curr, baseW, baseH);
        }

        if (runDisPyramidGpu(levels, d_flowXY, frameWidth, frameHeight, preset, stream)) {
            cudaMemcpyAsync(result.data.data(), d_flowXY, flowBytes, cudaMemcpyDeviceToHost, stream);
            cudaStreamSynchronize(stream);
        }
    }

    cudaFree(d_inPrev);
    cudaFree(d_inCurr);
    cudaFree(d_flowXY);
    freeLevelBuffers(levels);
    cudaStreamDestroy(stream);
    return result;
}

struct CudaRenderEngine::Impl {
    int workW = 0;
    int workH = 0;
    int chromaW = 0;
    int chromaH = 0;
    int targetW = 0;
    int targetH = 0;
    int rotNorm = 0;
    bool useBt709 = true;
    SmoothnessPreset preset = SmoothnessPreset::Balanced;

    bool initialized = false;
    cudaStream_t stream = nullptr;
    cudaEvent_t syncEvt = nullptr;
    QString lastError;

    bool checkCuda(cudaError_t err, const char *ctx) {
        if (err == cudaSuccess) return true;
        lastError = QStringLiteral("%1: %2").arg(QString::fromUtf8(ctx), QString::fromUtf8(cudaGetErrorString(err)));
        return false;
    }

    // Two ping-pong YUV420 slots in VRAM
    uint8_t *d_y[2] = {nullptr, nullptr};
    uint8_t *d_u[2] = {nullptr, nullptr};
    uint8_t *d_v[2] = {nullptr, nullptr};
    int prevSlot = 0;
    int currSlot = 0;

    // Reusable host-upload staging buffers in VRAM (grown dynamically if input > work)
    uint8_t *d_stageY = nullptr;
    uint8_t *d_stageU = nullptr;
    uint8_t *d_stageV = nullptr;
    size_t stageYBytes = 0;
    size_t stageUVBytes = 0;

    // Reusable NV12 output & SW fallback planar YUV420P device buffer
    uint8_t *d_outNv12Y = nullptr;
    uint8_t *d_outNv12UV = nullptr;
    uint8_t *d_outYuvY = nullptr;
    uint8_t *d_outYuvU = nullptr;
    uint8_t *d_outYuvV = nullptr;

    // Optical flow pyramid + packed RG32F device flow field
    int baseW = 0;
    int baseH = 0;
    std::vector<LevelGpuBuffers> levels;
    float2 *d_flowXY = nullptr;

    bool ensureHostUploadStaging(int srcW, int srcH, bool semiPlanarNv12) {
        const size_t needY = static_cast<size_t>(srcW) * static_cast<size_t>(srcH);
        const int srcCW = std::max(1, srcW / 2);
        const int srcCH = std::max(1, srcH / 2);
        const size_t needUV = semiPlanarNv12
                                  ? static_cast<size_t>(srcCW * 2) * static_cast<size_t>(srcCH)
                                  : static_cast<size_t>(srcCW) * static_cast<size_t>(srcCH);
        if (needY > stageYBytes) {
            cudaFree(d_stageY);
            d_stageY = nullptr;
            CUDA_CHECK(cudaMalloc(&d_stageY, needY));
            stageYBytes = needY;
        }
        if (needUV > stageUVBytes) {
            cudaFree(d_stageU);
            cudaFree(d_stageV);
            d_stageU = nullptr;
            d_stageV = nullptr;
            CUDA_CHECK(cudaMalloc(&d_stageU, needUV));
            CUDA_CHECK(cudaMalloc(&d_stageV, needUV));
            stageUVBytes = needUV;
        }
        return true;
    }
};

CudaRenderEngine::CudaRenderEngine(
    int workWidth,
    int workHeight,
    int targetWidth,
    int targetHeight,
    int rotationDegrees,
    bool useBt709,
    SmoothnessPreset preset)
    : m_impl(std::make_unique<Impl>()) {
    m_impl->workW = workWidth;
    m_impl->workH = workHeight;
    m_impl->chromaW = std::max(1, workWidth / 2);
    m_impl->chromaH = std::max(1, workHeight / 2);
    m_impl->targetW = targetWidth;
    m_impl->targetH = targetHeight;
    m_impl->rotNorm = ((rotationDegrees % 360) + 360) % 360;
    m_impl->useBt709 = useBt709;
    m_impl->preset = preset;

    if (cudaSetDevice(0) != cudaSuccess) return;
    if (cudaStreamCreate(&m_impl->stream) != cudaSuccess) return;
    cudaEventCreateWithFlags(&m_impl->syncEvt, cudaEventDisableTiming);

    auto [bw, bh] = computeFlowBaseDimensions(workWidth, workHeight, preset);
    m_impl->baseW = bw;
    m_impl->baseH = bh;

    if (!allocateLevelBuffers(bw, bh, preset, m_impl->levels)) return;

    const size_t yBytes = static_cast<size_t>(workWidth) * static_cast<size_t>(workHeight);
    const size_t uvBytes = static_cast<size_t>(m_impl->chromaW) * static_cast<size_t>(m_impl->chromaH);
    const size_t flowBytes = static_cast<size_t>(bw) * static_cast<size_t>(bh) * sizeof(float2);

    for (int s = 0; s < 2; ++s) {
        if (cudaMalloc(&m_impl->d_y[s], yBytes) != cudaSuccess ||
            cudaMalloc(&m_impl->d_u[s], uvBytes) != cudaSuccess ||
            cudaMalloc(&m_impl->d_v[s], uvBytes) != cudaSuccess) {
            return;
        }
    }

    if (cudaMalloc(&m_impl->d_flowXY, flowBytes) != cudaSuccess) return;
    cudaMemsetAsync(m_impl->d_flowXY, 0, flowBytes, m_impl->stream);

    m_impl->initialized = true;
}

CudaRenderEngine::~CudaRenderEngine() {
    if (!m_impl) return;
    if (m_impl->stream) cudaStreamSynchronize(m_impl->stream);
    for (int s = 0; s < 2; ++s) {
        cudaFree(m_impl->d_y[s]);
        cudaFree(m_impl->d_u[s]);
        cudaFree(m_impl->d_v[s]);
    }
    cudaFree(m_impl->d_stageY);
    cudaFree(m_impl->d_stageU);
    cudaFree(m_impl->d_stageV);
    cudaFree(m_impl->d_outNv12Y);
    cudaFree(m_impl->d_outNv12UV);
    cudaFree(m_impl->d_outYuvY);
    cudaFree(m_impl->d_outYuvU);
    cudaFree(m_impl->d_outYuvV);
    cudaFree(m_impl->d_flowXY);
    freeLevelBuffers(m_impl->levels);
    if (m_impl->syncEvt) cudaEventDestroy(m_impl->syncEvt);
    if (m_impl->stream) cudaStreamDestroy(m_impl->stream);
}

bool CudaRenderEngine::isInitialized() const {
    return m_impl && m_impl->initialized;
}

int CudaRenderEngine::baseFlowWidth() const {
    return m_impl ? m_impl->baseW : 0;
}

int CudaRenderEngine::baseFlowHeight() const {
    return m_impl ? m_impl->baseH : 0;
}

QString CudaRenderEngine::lastError() const {
    return m_impl ? m_impl->lastError : QString();
}

bool CudaRenderEngine::waitForExternalCudaStream(void *cuStreamOpaque) {
    if (!isInitialized() || !cuStreamOpaque || !m_impl->syncEvt) return true;
    auto extStream = reinterpret_cast<cudaStream_t>(cuStreamOpaque);
    if (extStream == m_impl->stream) return true;
    if (!m_impl->checkCuda(cudaEventRecord(m_impl->syncEvt, extStream), "cudaEventRecord(ext)")) {
        return false;
    }
    return m_impl->checkCuda(cudaStreamWaitEvent(m_impl->stream, m_impl->syncEvt, 0), "cudaStreamWaitEvent(ext)");
}

bool CudaRenderEngine::uploadFirstFrameFromCudaNv12(
    const uint8_t *d_srcY, int srcYStride,
    const uint8_t *d_srcUV, int srcUVStride,
    int srcW, int srcH, bool is10BitP010) {
    if (!isInitialized()) return false;
    if (!d_srcY || !d_srcUV || srcW <= 0 || srcH <= 0 || srcYStride <= 0 || srcUVStride <= 0) {
        m_impl->lastError = QStringLiteral("Invalid CUDA NV12 frame geometry (%1x%2)").arg(srcW).arg(srcH);
        return false;
    }
    m_impl->prevSlot = 0;
    m_impl->currSlot = 0;

    const dim3 block = coalescedBlock2D();
    const dim3 workGrid = gridFor2D(m_impl->workW, m_impl->workH);
    ingestNv12ToPlanarAndBaseGrayKernel<<<workGrid, block, 0, m_impl->stream>>>(
        d_srcY, srcYStride, d_srcUV, srcUVStride, srcW, srcH, is10BitP010,
        m_impl->d_y[0], m_impl->d_u[0], m_impl->d_v[0],
        m_impl->workW, m_impl->workH);

    const dim3 baseGrid = gridFor2D(m_impl->baseW, m_impl->baseH);
    extractBaseGrayFromYPlaneKernel<<<baseGrid, block, 0, m_impl->stream>>>(
        m_impl->d_y[0], m_impl->workW, m_impl->workH,
        m_impl->levels[0].d_curr, m_impl->baseW, m_impl->baseH);

    const size_t flowBytes = static_cast<size_t>(m_impl->baseW) * static_cast<size_t>(m_impl->baseH) * sizeof(float2);
    if (!m_impl->checkCuda(cudaMemsetAsync(m_impl->d_flowXY, 0, flowBytes, m_impl->stream), "cudaMemsetAsync(flow0)")) {
        return false;
    }
    return m_impl->checkCuda(cudaGetLastError(), "uploadFirstFrameFromCudaNv12");
}

bool CudaRenderEngine::advanceAndUploadFromCudaNv12(
    const uint8_t *d_srcY, int srcYStride,
    const uint8_t *d_srcUV, int srcUVStride,
    int srcW, int srcH, bool is10BitP010,
    bool computeFlow) {
    if (!isInitialized()) return false;
    if (!d_srcY || !d_srcUV || srcW <= 0 || srcH <= 0 || srcYStride <= 0 || srcUVStride <= 0) {
        m_impl->lastError = QStringLiteral("Invalid CUDA NV12 frame geometry (%1x%2)").arg(srcW).arg(srcH);
        return false;
    }

    if (m_impl->prevSlot == m_impl->currSlot) {
        m_impl->prevSlot = 0;
        m_impl->currSlot = 1;
    } else {
        std::swap(m_impl->prevSlot, m_impl->currSlot);
    }
    // Ping-pong swap base-grid luma pointers in O(1)
    std::swap(m_impl->levels[0].d_prev, m_impl->levels[0].d_curr);

    const int cs = m_impl->currSlot;
    const dim3 block = coalescedBlock2D();
    const dim3 workGrid = gridFor2D(m_impl->workW, m_impl->workH);
    ingestNv12ToPlanarAndBaseGrayKernel<<<workGrid, block, 0, m_impl->stream>>>(
        d_srcY, srcYStride, d_srcUV, srcUVStride, srcW, srcH, is10BitP010,
        m_impl->d_y[cs], m_impl->d_u[cs], m_impl->d_v[cs],
        m_impl->workW, m_impl->workH);

    const dim3 baseGrid = gridFor2D(m_impl->baseW, m_impl->baseH);
    extractBaseGrayFromYPlaneKernel<<<baseGrid, block, 0, m_impl->stream>>>(
        m_impl->d_y[cs], m_impl->workW, m_impl->workH,
        m_impl->levels[0].d_curr, m_impl->baseW, m_impl->baseH);

    if (computeFlow) {
        if (!runDisPyramidGpu(
                m_impl->levels, m_impl->d_flowXY,
                m_impl->workW, m_impl->workH, m_impl->preset, m_impl->stream)) {
            if (m_impl->lastError.isEmpty()) {
                m_impl->lastError = QStringLiteral("CUDA optical flow pyramid kernel error");
            }
            return false;
        }
        return m_impl->checkCuda(cudaGetLastError(), "advanceAndUploadFromCudaNv12(flow)");
    }
    const size_t flowBytes = static_cast<size_t>(m_impl->baseW) * static_cast<size_t>(m_impl->baseH) * sizeof(float2);
    if (!m_impl->checkCuda(cudaMemsetAsync(m_impl->d_flowXY, 0, flowBytes, m_impl->stream), "cudaMemsetAsync(flow)")) {
        return false;
    }
    return m_impl->checkCuda(cudaGetLastError(), "advanceAndUploadFromCudaNv12");
}

bool CudaRenderEngine::uploadFirstFrameFromHostYuv420P(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uPtr, int uStride,
    const uint8_t *vPtr, int vStride,
    int srcW, int srcH) {
    if (!isInitialized()) return false;
    m_impl->prevSlot = 0;
    m_impl->currSlot = 0;

    const int srcCW = std::max(1, srcW / 2);
    const int srcCH = std::max(1, srcH / 2);

    if (srcW == m_impl->workW && srcH == m_impl->workH) {
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_y[0], m_impl->workW, yPtr, yStride, srcW, srcH, cudaMemcpyHostToDevice, m_impl->stream));
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_u[0], m_impl->chromaW, uPtr, uStride, srcCW, srcCH, cudaMemcpyHostToDevice, m_impl->stream));
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_v[0], m_impl->chromaW, vPtr, vStride, srcCW, srcCH, cudaMemcpyHostToDevice, m_impl->stream));
    } else {
        if (!m_impl->ensureHostUploadStaging(srcW, srcH, false)) return false;
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageY, srcW, yPtr, yStride, srcW, srcH, cudaMemcpyHostToDevice, m_impl->stream));
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageU, srcCW, uPtr, uStride, srcCW, srcCH, cudaMemcpyHostToDevice, m_impl->stream));
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageV, srcCW, vPtr, vStride, srcCW, srcCH, cudaMemcpyHostToDevice, m_impl->stream));

        const dim3 block = coalescedBlock2D();
        const dim3 workGrid = gridFor2D(m_impl->workW, m_impl->workH);
        resampleYuv420PKernel<<<workGrid, block, 0, m_impl->stream>>>(
            m_impl->d_stageY, srcW, m_impl->d_stageU, srcCW, m_impl->d_stageV, srcCW,
            srcW, srcH,
            m_impl->d_y[0], m_impl->d_u[0], m_impl->d_v[0],
            m_impl->workW, m_impl->workH);
    }

    const dim3 block = coalescedBlock2D();
    const dim3 baseGrid = gridFor2D(m_impl->baseW, m_impl->baseH);
    extractBaseGrayFromYPlaneKernel<<<baseGrid, block, 0, m_impl->stream>>>(
        m_impl->d_y[0], m_impl->workW, m_impl->workH,
        m_impl->levels[0].d_curr, m_impl->baseW, m_impl->baseH);

    const size_t flowBytes = static_cast<size_t>(m_impl->baseW) * static_cast<size_t>(m_impl->baseH) * sizeof(float2);
    CUDA_CHECK(cudaMemsetAsync(m_impl->d_flowXY, 0, flowBytes, m_impl->stream));
    return cudaGetLastError() == cudaSuccess;
}

bool CudaRenderEngine::advanceAndUploadFromHostYuv420P(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uPtr, int uStride,
    const uint8_t *vPtr, int vStride,
    int srcW, int srcH,
    bool computeFlow) {
    if (!isInitialized()) return false;

    if (m_impl->prevSlot == m_impl->currSlot) {
        m_impl->prevSlot = 0;
        m_impl->currSlot = 1;
    } else {
        std::swap(m_impl->prevSlot, m_impl->currSlot);
    }
    std::swap(m_impl->levels[0].d_prev, m_impl->levels[0].d_curr);

    const int cs = m_impl->currSlot;
    const int srcCW = std::max(1, srcW / 2);
    const int srcCH = std::max(1, srcH / 2);

    if (srcW == m_impl->workW && srcH == m_impl->workH) {
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_y[cs], m_impl->workW, yPtr, yStride, srcW, srcH, cudaMemcpyHostToDevice, m_impl->stream));
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_u[cs], m_impl->chromaW, uPtr, uStride, srcCW, srcCH, cudaMemcpyHostToDevice, m_impl->stream));
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_v[cs], m_impl->chromaW, vPtr, vStride, srcCW, srcCH, cudaMemcpyHostToDevice, m_impl->stream));
    } else {
        if (!m_impl->ensureHostUploadStaging(srcW, srcH, false)) return false;
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageY, srcW, yPtr, yStride, srcW, srcH, cudaMemcpyHostToDevice, m_impl->stream));
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageU, srcCW, uPtr, uStride, srcCW, srcCH, cudaMemcpyHostToDevice, m_impl->stream));
        CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageV, srcCW, vPtr, vStride, srcCW, srcCH, cudaMemcpyHostToDevice, m_impl->stream));

        const dim3 block = coalescedBlock2D();
        const dim3 workGrid = gridFor2D(m_impl->workW, m_impl->workH);
        resampleYuv420PKernel<<<workGrid, block, 0, m_impl->stream>>>(
            m_impl->d_stageY, srcW, m_impl->d_stageU, srcCW, m_impl->d_stageV, srcCW,
            srcW, srcH,
            m_impl->d_y[cs], m_impl->d_u[cs], m_impl->d_v[cs],
            m_impl->workW, m_impl->workH);
    }

    const dim3 block = coalescedBlock2D();
    const dim3 baseGrid = gridFor2D(m_impl->baseW, m_impl->baseH);
    extractBaseGrayFromYPlaneKernel<<<baseGrid, block, 0, m_impl->stream>>>(
        m_impl->d_y[cs], m_impl->workW, m_impl->workH,
        m_impl->levels[0].d_curr, m_impl->baseW, m_impl->baseH);

    if (computeFlow) {
        return runDisPyramidGpu(
            m_impl->levels, m_impl->d_flowXY,
            m_impl->workW, m_impl->workH, m_impl->preset, m_impl->stream);
    }
    const size_t flowBytes = static_cast<size_t>(m_impl->baseW) * static_cast<size_t>(m_impl->baseH) * sizeof(float2);
    CUDA_CHECK(cudaMemsetAsync(m_impl->d_flowXY, 0, flowBytes, m_impl->stream));
    return cudaGetLastError() == cudaSuccess;
}

bool CudaRenderEngine::uploadFirstFrameFromHostNv12(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uvPtr, int uvStride,
    int srcW, int srcH) {
    if (!isInitialized()) return false;
    if (!m_impl->ensureHostUploadStaging(srcW, srcH, true)) return false;
    const int srcCW = std::max(1, srcW / 2);
    const int srcCH = std::max(1, srcH / 2);
    CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageY, srcW, yPtr, yStride, srcW, srcH, cudaMemcpyHostToDevice, m_impl->stream));
    CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageU, srcCW * 2, uvPtr, uvStride, srcCW * 2, srcCH, cudaMemcpyHostToDevice, m_impl->stream));
    return uploadFirstFrameFromCudaNv12(
        m_impl->d_stageY, srcW, m_impl->d_stageU, srcCW * 2, srcW, srcH, false);
}

bool CudaRenderEngine::advanceAndUploadFromHostNv12(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uvPtr, int uvStride,
    int srcW, int srcH,
    bool computeFlow) {
    if (!isInitialized()) return false;
    if (!m_impl->ensureHostUploadStaging(srcW, srcH, true)) return false;
    const int srcCW = std::max(1, srcW / 2);
    const int srcCH = std::max(1, srcH / 2);
    CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageY, srcW, yPtr, yStride, srcW, srcH, cudaMemcpyHostToDevice, m_impl->stream));
    CUDA_CHECK(cudaMemcpy2DAsync(m_impl->d_stageU, srcCW * 2, uvPtr, uvStride, srcCW * 2, srcCH, cudaMemcpyHostToDevice, m_impl->stream));
    return advanceAndUploadFromCudaNv12(
        m_impl->d_stageY, srcW, m_impl->d_stageU, srcCW * 2, srcW, srcH, false, computeFlow);
}

bool CudaRenderEngine::warpFrameToCudaNv12(
    float t,
    uint8_t *d_dstY, int dstYStride,
    uint8_t *d_dstUV, int dstUVStride) {
    if (!isInitialized()) return false;
    const int ps = m_impl->prevSlot;
    const int cs = m_impl->currSlot;
    const dim3 block = coalescedBlock2D();

    const bool canUseFused =
        ((m_impl->targetW & 1) == 0) &&
        ((m_impl->targetH & 1) == 0) &&
        ((reinterpret_cast<uintptr_t>(d_dstY) & 1) == 0) &&
        ((dstYStride & 1) == 0) &&
        ((reinterpret_cast<uintptr_t>(d_dstUV) & 1) == 0) &&
        ((dstUVStride & 1) == 0);

    if (canUseFused) {
        const int tcW = m_impl->targetW >> 1;
        const int tcH = m_impl->targetH >> 1;
        const dim3 quadGrid = gridFor2D(tcW, tcH);
        warpToNv12FusedKernel<<<quadGrid, block, 0, m_impl->stream>>>(
            m_impl->d_y[ps], m_impl->d_u[ps], m_impl->d_v[ps],
            m_impl->d_y[cs], m_impl->d_u[cs], m_impl->d_v[cs],
            m_impl->workW, m_impl->workH, m_impl->chromaW, m_impl->chromaH,
            m_impl->d_flowXY, m_impl->baseW, m_impl->baseH,
            m_impl->targetW, m_impl->targetH, m_impl->rotNorm,
            t, m_impl->useBt709,
            d_dstY, dstYStride,
            d_dstUV, dstUVStride);
    } else {
        const dim3 yGrid = gridFor2D(m_impl->targetW, m_impl->targetH);
        warpToNv12YKernel<<<yGrid, block, 0, m_impl->stream>>>(
            m_impl->d_y[ps], m_impl->d_u[ps], m_impl->d_v[ps],
            m_impl->d_y[cs], m_impl->d_u[cs], m_impl->d_v[cs],
            m_impl->workW, m_impl->workH, m_impl->chromaW, m_impl->chromaH,
            m_impl->d_flowXY, m_impl->baseW, m_impl->baseH,
            m_impl->targetW, m_impl->targetH, m_impl->rotNorm,
            t, m_impl->useBt709,
            d_dstY, dstYStride);

        const int tcW = std::max(1, m_impl->targetW / 2);
        const int tcH = std::max(1, m_impl->targetH / 2);
        const dim3 uvGrid = gridFor2D(tcW, tcH);
        warpToNv12UVKernel<<<uvGrid, block, 0, m_impl->stream>>>(
            m_impl->d_y[ps], m_impl->d_u[ps], m_impl->d_v[ps],
            m_impl->d_y[cs], m_impl->d_u[cs], m_impl->d_v[cs],
            m_impl->workW, m_impl->workH, m_impl->chromaW, m_impl->chromaH,
            m_impl->d_flowXY, m_impl->baseW, m_impl->baseH,
            m_impl->targetW, m_impl->targetH, m_impl->rotNorm,
            t, m_impl->useBt709,
            d_dstUV, dstUVStride);
    }

    if (!m_impl->checkCuda(cudaStreamSynchronize(m_impl->stream), "warpFrameToCudaNv12")) {
        return false;
    }
    return m_impl->checkCuda(cudaGetLastError(), "warpFrameToCudaNv12Kernel");
}

bool CudaRenderEngine::warpFrameToHostNv12(
    float t,
    uint8_t *dstY, int dstYStride,
    uint8_t *dstUV, int dstUVStride) {
    if (!isInitialized()) return false;
    const int tw = m_impl->targetW;
    const int th = m_impl->targetH;
    const int tcw = std::max(1, tw / 2);
    const int tch = std::max(1, th / 2);

    if (!m_impl->d_outNv12Y) {
        CUDA_CHECK(cudaMalloc(&m_impl->d_outNv12Y, static_cast<size_t>(tw) * th));
        CUDA_CHECK(cudaMalloc(&m_impl->d_outNv12UV, static_cast<size_t>(tcw * 2) * tch));
    }

    if (!warpFrameToCudaNv12(t, m_impl->d_outNv12Y, tw, m_impl->d_outNv12UV, tcw * 2)) {
        return false;
    }

    CUDA_CHECK(cudaMemcpy2DAsync(dstY, dstYStride, m_impl->d_outNv12Y, tw, tw, th, cudaMemcpyDeviceToHost, m_impl->stream));
    CUDA_CHECK(cudaMemcpy2DAsync(dstUV, dstUVStride, m_impl->d_outNv12UV, tcw * 2, tcw * 2, tch, cudaMemcpyDeviceToHost, m_impl->stream));
    return m_impl->checkCuda(cudaStreamSynchronize(m_impl->stream), "warpFrameToHostNv12");
}

bool CudaRenderEngine::warpFrameToHostYuv420P(
    float t,
    uint8_t *dstY, int dstYStride,
    uint8_t *dstU, int dstUStride,
    uint8_t *dstV, int dstVStride) {
    if (!isInitialized()) return false;
    const int tw = m_impl->targetW;
    const int th = m_impl->targetH;
    const int tcw = std::max(1, tw / 2);
    const int tch = std::max(1, th / 2);

    if (!m_impl->d_outNv12Y) {
        CUDA_CHECK(cudaMalloc(&m_impl->d_outNv12Y, static_cast<size_t>(tw) * th));
        CUDA_CHECK(cudaMalloc(&m_impl->d_outNv12UV, static_cast<size_t>(tcw * 2) * tch));
        CUDA_CHECK(cudaMalloc(&m_impl->d_outYuvY, static_cast<size_t>(tw) * th));
        CUDA_CHECK(cudaMalloc(&m_impl->d_outYuvU, static_cast<size_t>(tcw) * tch));
        CUDA_CHECK(cudaMalloc(&m_impl->d_outYuvV, static_cast<size_t>(tcw) * tch));
    }

    if (!warpFrameToCudaNv12(t, m_impl->d_outNv12Y, tw, m_impl->d_outNv12UV, tcw * 2)) {
        return false;
    }

    const dim3 block(16, 16);
    const dim3 grid((tw + 15) / 16, (th + 15) / 16);
    nv12ToYuv420PKernel<<<grid, block, 0, m_impl->stream>>>(
        m_impl->d_outNv12Y, tw, m_impl->d_outNv12UV, tcw * 2,
        tw, th,
        m_impl->d_outYuvY, tw, m_impl->d_outYuvU, tcw, m_impl->d_outYuvV, tcw);

    CUDA_CHECK(cudaMemcpy2DAsync(dstY, dstYStride, m_impl->d_outYuvY, tw, tw, th, cudaMemcpyDeviceToHost, m_impl->stream));
    CUDA_CHECK(cudaMemcpy2DAsync(dstU, dstUStride, m_impl->d_outYuvU, tcw, tcw, tch, cudaMemcpyDeviceToHost, m_impl->stream));
    CUDA_CHECK(cudaMemcpy2DAsync(dstV, dstVStride, m_impl->d_outYuvV, tcw, tcw, tch, cudaMemcpyDeviceToHost, m_impl->stream));
    CUDA_CHECK(cudaStreamSynchronize(m_impl->stream));
    return true;
}

} // namespace purrmo
