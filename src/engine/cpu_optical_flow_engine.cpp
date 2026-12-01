#include "cpu_optical_flow_engine.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace purrmo {

namespace {

inline float clampf(float v, float lo, float hi) {
    return std::min(std::max(v, lo), hi);
}

inline float sampleBilinearFloat(const float *img, int w, int h, float x, float y) {
    const float cx = clampf(x, 0.0f, static_cast<float>(w - 1));
    const float cy = clampf(y, 0.0f, static_cast<float>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float fx = cx - static_cast<float>(x0);
    const float fy = cy - static_cast<float>(y0);

    const float v00 = img[y0 * w + x0];
    const float v10 = img[y0 * w + x1];
    const float v01 = img[y1 * w + x0];
    const float v11 = img[y1 * w + x1];
    const float top = v00 + fx * (v10 - v00);
    const float bot = v01 + fx * (v11 - v01);
    return top + fy * (bot - top);
}

inline float sampleBilinearU8Norm(const uint8_t *plane, int w, int h, float uNorm, float vNorm) {
    const float fxCoord = clampf(uNorm * static_cast<float>(w) - 0.5f, 0.0f, static_cast<float>(w - 1));
    const float fyCoord = clampf(vNorm * static_cast<float>(h) - 0.5f, 0.0f, static_cast<float>(h - 1));
    const int x0 = static_cast<int>(fxCoord);
    const int y0 = static_cast<int>(fyCoord);
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float fx = fxCoord - static_cast<float>(x0);
    const float fy = fyCoord - static_cast<float>(y0);

    const float p00 = static_cast<float>(plane[y0 * w + x0]);
    const float p10 = static_cast<float>(plane[y0 * w + x1]);
    const float p01 = static_cast<float>(plane[y1 * w + x0]);
    const float p11 = static_cast<float>(plane[y1 * w + x1]);
    const float top = p00 + fx * (p10 - p00);
    const float bot = p01 + fx * (p11 - p01);
    return (top + fy * (bot - top)) * (1.0f / 255.0f);
}

struct Rgb3 {
    float r, g, b;
};

inline Rgb3 yuvToRgbBt(float yRaw, float uRaw, float vRaw, bool useBt709) {
    const float y = std::max(0.0f, (yRaw - 0.0627451f) * 1.16438356f);
    const float u = uRaw - 0.5f;
    const float v = vRaw - 0.5f;
    if (useBt709) {
        return {
            clampf(y + 1.792741f * v, 0.0f, 1.0f),
            clampf(y - 0.213249f * u - 0.532909f * v, 0.0f, 1.0f),
            clampf(y + 2.112402f * u, 0.0f, 1.0f)};
    }
    return {
        clampf(y + 1.596027f * v, 0.0f, 1.0f),
        clampf(y - 0.391762f * u - 0.812968f * v, 0.0f, 1.0f),
        clampf(y + 2.017232f * u, 0.0f, 1.0f)};
}

inline uint8_t rgbToLimitedY(const Rgb3 &rgb, bool useBt709) {
    const float luma = useBt709
                           ? (0.2126f * rgb.r + 0.7152f * rgb.g + 0.0722f * rgb.b)
                           : (0.2990f * rgb.r + 0.5870f * rgb.g + 0.1140f * rgb.b);
    const int yInt = static_cast<int>(std::lround(16.0f + 219.0f * luma));
    return static_cast<uint8_t>(std::clamp(yInt, 16, 235));
}

inline void rgbToLimitedUv(const Rgb3 &rgb, bool useBt709, uint8_t &outU, uint8_t &outV) {
    float uF, vF;
    if (useBt709) {
        uF = 128.0f + 224.0f * (-0.114572f * rgb.r - 0.385428f * rgb.g + 0.500000f * rgb.b);
        vF = 128.0f + 224.0f * (0.500000f * rgb.r - 0.454153f * rgb.g - 0.045847f * rgb.b);
    } else {
        uF = 128.0f + 224.0f * (-0.168736f * rgb.r - 0.331264f * rgb.g + 0.500000f * rgb.b);
        vF = 128.0f + 224.0f * (0.500000f * rgb.r - 0.418688f * rgb.g - 0.081312f * rgb.b);
    }
    outU = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(std::lround(uF)), 16, 240));
    outV = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(std::lround(vF)), 16, 240));
}

inline void mapOutputUvToSourceUv(float uOut, float vOut, int rotNorm, float &uSrc, float &vSrc) {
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

class RowParallelTeam {
public:
    explicit RowParallelTeam(int threads)
        : m_threadCount(std::clamp(threads, 1, 16)) {
        for (int i = 1; i < m_threadCount; ++i) {
            m_workers.emplace_back([this, i]() { workerLoop(i); });
        }
    }

    ~RowParallelTeam() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
            m_epoch++;
        }
        m_cvStart.notify_all();
        for (auto &t : m_workers) {
            if (t.joinable()) t.join();
        }
    }

    int threadCount() const { return m_threadCount; }

    template <typename Fn>
    void parallelFor(int totalItems, Fn &&fn) {
        if (totalItems <= 0) return;
        if (m_threadCount <= 1 || totalItems < 8) {
            fn(0, totalItems);
            return;
        }
        std::function<void(int, int)> task = [&](int tid, int nThreads) {
            const int begin = (totalItems * tid) / nThreads;
            const int end = (totalItems * (tid + 1)) / nThreads;
            if (begin < end) fn(begin, end);
        };

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_task = &task;
            m_pendingWorkers = m_threadCount - 1;
            m_epoch++;
        }
        m_cvStart.notify_all();

        task(0, m_threadCount);

        std::unique_lock<std::mutex> lock(m_mutex);
        m_cvDone.wait(lock, [&]() { return m_pendingWorkers == 0; });
        m_task = nullptr;
    }

private:
    void workerLoop(int tid) {
        uint64_t seenEpoch = 0;
        for (;;) {
            const std::function<void(int, int)> *fn = nullptr;
            int nThreads = m_threadCount;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cvStart.wait(lock, [&]() { return m_stop || m_epoch != seenEpoch; });
                if (m_stop) return;
                seenEpoch = m_epoch;
                fn = m_task;
            }
            if (fn) (*fn)(tid, nThreads);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (--m_pendingWorkers == 0) {
                    m_cvDone.notify_one();
                }
            }
        }
    }

    int m_threadCount = 1;
    std::vector<std::thread> m_workers;
    std::mutex m_mutex;
    std::condition_variable m_cvStart;
    std::condition_variable m_cvDone;
    const std::function<void(int, int)> *m_task = nullptr;
    uint64_t m_epoch = 0;
    int m_pendingWorkers = 0;
    bool m_stop = false;
};

struct CpuLevelBuffers {
    int width = 0;
    int height = 0;
    int patchGridW = 0;
    int patchGridH = 0;
    std::vector<float> prev;
    std::vector<float> curr;
    std::vector<float> ix;
    std::vector<float> iy;
    std::vector<float> flowU;
    std::vector<float> flowV;
    std::vector<float> smoothTmp;
    std::vector<float> patchU;
    std::vector<float> patchV;
};

std::vector<CpuLevelBuffers> allocateCpuLevels(int baseW, int baseH, SmoothnessPreset preset) {
    const auto info = smoothnessInfo(preset);
    const int patchRadius = info.patchRadius;
    const int stride = std::max(2, patchRadius);

    std::vector<CpuLevelBuffers> levels;
    int w = baseW;
    int h = baseH;
    for (int lvl = 0; lvl < info.pyramidLevels; ++lvl) {
        if (lvl > 0) {
            w /= 2;
            h /= 2;
            if (w < 20 || h < 20) break;
        }
        CpuLevelBuffers b;
        b.width = w;
        b.height = h;
        int gx = 0;
        for (int px = patchRadius; px < w - patchRadius; px += stride) gx++;
        int gy = 0;
        for (int py = patchRadius; py < h - patchRadius; py += stride) gy++;
        b.patchGridW = gx;
        b.patchGridH = gy;

        const size_t imgSize = static_cast<size_t>(w) * h;
        const size_t patchSize = static_cast<size_t>(std::max(1, gx * gy));
        b.prev.resize(imgSize, 0.0f);
        b.curr.resize(imgSize, 0.0f);
        b.ix.resize(imgSize, 0.0f);
        b.iy.resize(imgSize, 0.0f);
        b.flowU.resize(imgSize, 0.0f);
        b.flowV.resize(imgSize, 0.0f);
        b.smoothTmp.resize(imgSize, 0.0f);
        b.patchU.resize(patchSize, 0.0f);
        b.patchV.resize(patchSize, 0.0f);
        levels.push_back(std::move(b));
    }
    return levels;
}

void runDisPyramidCpu(
    RowParallelTeam &team,
    std::vector<CpuLevelBuffers> &levels,
    std::vector<float> &packedFlowXY,
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset) {
    if (levels.empty()) return;
    const auto info = smoothnessInfo(preset);
    const int patchRadius = info.patchRadius;
    const int stride = std::max(2, patchRadius);
    const int numLevels = static_cast<int>(levels.size());

    for (int lvl = 1; lvl < numLevels; ++lvl) {
        const auto &finer = levels[lvl - 1];
        auto &coarser = levels[lvl];
        team.parallelFor(coarser.height, [&](int y0, int y1) {
            for (int y = y0; y < y1; ++y) {
                const int sy0 = std::min(y * 2, finer.height - 1);
                const int sy1 = std::min(sy0 + 1, finer.height - 1);
                for (int x = 0; x < coarser.width; ++x) {
                    const int sx0 = std::min(x * 2, finer.width - 1);
                    const int sx1 = std::min(sx0 + 1, finer.width - 1);
                    const int outIdx = y * coarser.width + x;
                    coarser.prev[outIdx] = 0.25f * (
                        finer.prev[sy0 * finer.width + sx0] + finer.prev[sy0 * finer.width + sx1] +
                        finer.prev[sy1 * finer.width + sx0] + finer.prev[sy1 * finer.width + sx1]);
                    coarser.curr[outIdx] = 0.25f * (
                        finer.curr[sy0 * finer.width + sx0] + finer.curr[sy0 * finer.width + sx1] +
                        finer.curr[sy1 * finer.width + sx0] + finer.curr[sy1 * finer.width + sx1]);
                }
            }
        });
    }

    std::fill(levels.back().flowU.begin(), levels.back().flowU.end(), 0.0f);
    std::fill(levels.back().flowV.begin(), levels.back().flowV.end(), 0.0f);

    for (int lvl = numLevels - 1; lvl >= 0; --lvl) {
        auto &buf = levels[lvl];
        const int w = buf.width;
        const int h = buf.height;

        if (lvl < numLevels - 1) {
            const auto &prevCoarse = levels[lvl + 1];
            const float sxScale = static_cast<float>(prevCoarse.width) / static_cast<float>(w);
            const float syScale = static_cast<float>(prevCoarse.height) / static_cast<float>(h);
            const float multX = static_cast<float>(w) / static_cast<float>(prevCoarse.width);
            const float multY = static_cast<float>(h) / static_cast<float>(prevCoarse.height);
            team.parallelFor(h, [&](int y0, int y1) {
                for (int y = y0; y < y1; ++y) {
                    const float sy = clampf((static_cast<float>(y) + 0.5f) * syScale - 0.5f,
                                            0.0f, static_cast<float>(prevCoarse.height - 1));
                    for (int x = 0; x < w; ++x) {
                        const float sx = clampf((static_cast<float>(x) + 0.5f) * sxScale - 0.5f,
                                                0.0f, static_cast<float>(prevCoarse.width - 1));
                        buf.flowU[y * w + x] = sampleBilinearFloat(prevCoarse.flowU.data(), prevCoarse.width, prevCoarse.height, sx, sy) * multX;
                        buf.flowV[y * w + x] = sampleBilinearFloat(prevCoarse.flowV.data(), prevCoarse.width, prevCoarse.height, sx, sy) * multY;
                    }
                }
            });
        }

        team.parallelFor(h, [&](int y0, int y1) {
            for (int y = y0; y < y1; ++y) {
                for (int x = 0; x < w; ++x) {
                    const int idx = y * w + x;
                    if (x == 0 || y == 0 || x == w - 1 || y == h - 1) {
                        buf.ix[idx] = 0.0f;
                        buf.iy[idx] = 0.0f;
                    } else {
                        buf.ix[idx] = 0.5f * (buf.prev[idx + 1] - buf.prev[idx - 1]);
                        buf.iy[idx] = 0.5f * (buf.prev[idx + w] - buf.prev[idx - w]);
                    }
                }
            }
        });

        if (buf.patchGridW > 0 && buf.patchGridH > 0) {
            const float maxLocalDelta = std::max(6.0f, static_cast<float>(std::min(w, h)) * 0.18f);
            const float regLambda = 40.0f;
            const float maxSampleX = static_cast<float>(w - 1);
            const float maxSampleY = static_cast<float>(h - 1);

            team.parallelFor(buf.patchGridH, [&](int gy0, int gy1) {
                for (int gy = gy0; gy < gy1; ++gy) {
                    const int py = patchRadius + gy * stride;
                    for (int gx = 0; gx < buf.patchGridW; ++gx) {
                        const int px = patchRadius + gx * stride;
                        const int centerIdx = py * w + px;
                        float u = buf.flowU[centerIdx];
                        float v = buf.flowV[centerIdx];

                        float sxx = regLambda;
                        float sxy = 0.0f;
                        float syy = regLambda;
                        for (int dy = -patchRadius; dy <= patchRadius; ++dy) {
                            const int row = (py + dy) * w;
                            for (int dx = -patchRadius; dx <= patchRadius; ++dx) {
                                const int idx = row + (px + dx);
                                const float gxVal = buf.ix[idx];
                                const float gyVal = buf.iy[idx];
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
                            for (int iter = 0; iter < info.iterationsPerLevel; ++iter) {
                                float bx = 0.0f;
                                float by = 0.0f;
                                for (int dy = -patchRadius; dy <= patchRadius; ++dy) {
                                    const int sy = py + dy;
                                    const int row = sy * w;
                                    const float wy = clampf(static_cast<float>(sy) + v, 0.0f, maxSampleY);
                                    const int wy0 = static_cast<int>(wy);
                                    const int wy1 = std::min(wy0 + 1, h - 1);
                                    const float fy = wy - static_cast<float>(wy0);
                                    const int r0 = wy0 * w;
                                    const int r1 = wy1 * w;

                                    for (int dx = -patchRadius; dx <= patchRadius; ++dx) {
                                        const int sx = px + dx;
                                        const int idx = row + sx;
                                        const float wx = clampf(static_cast<float>(sx) + u, 0.0f, maxSampleX);
                                        const int wx0 = static_cast<int>(wx);
                                        const int wx1 = std::min(wx0 + 1, w - 1);
                                        const float fx = wx - static_cast<float>(wx0);
                                        const float top = buf.curr[r0 + wx0] + fx * (buf.curr[r0 + wx1] - buf.curr[r0 + wx0]);
                                        const float bot = buf.curr[r1 + wx0] + fx * (buf.curr[r1 + wx1] - buf.curr[r1 + wx0]);
                                        const float cVal = top + fy * (bot - top);
                                        const float diff = buf.prev[idx] - cVal;
                                        bx += buf.ix[idx] * diff;
                                        by += buf.iy[idx] * diff;
                                    }
                                }
                                const float du = clampf(h00 * bx + h01 * by, -4.0f, 4.0f);
                                const float dv = clampf(h01 * bx + h11 * by, -4.0f, 4.0f);
                                u = clampf(u + du, -maxLocalDelta, maxLocalDelta);
                                v = clampf(v + dv, -maxLocalDelta, maxLocalDelta);
                                if (std::fabs(du) < 0.05f && std::fabs(dv) < 0.05f) break;
                            }
                        }

                        const int pIdx = gy * buf.patchGridW + gx;
                        buf.patchU[pIdx] = u;
                        buf.patchV[pIdx] = v;
                    }
                }
            });

            team.parallelFor(h, [&](int sy0, int sy1) {
                for (int sy = sy0; sy < sy1; ++sy) {
                    const int minGy = std::max(0, (sy - 2 * patchRadius + stride - 1) / stride);
                    const int maxGy = std::min(buf.patchGridH - 1, sy / stride);
                    for (int sx = 0; sx < w; ++sx) {
                        const int minGx = std::max(0, (sx - 2 * patchRadius + stride - 1) / stride);
                        const int maxGx = std::min(buf.patchGridW - 1, sx / stride);
                        const float prevVal = buf.prev[sy * w + sx];
                        float sumU = 0.0f;
                        float sumV = 0.0f;
                        float sumW = 0.0f;
                        for (int gy = minGy; gy <= maxGy; ++gy) {
                            const int py = patchRadius + gy * stride;
                            if (std::abs(py - sy) > patchRadius) continue;
                            for (int gx = minGx; gx <= maxGx; ++gx) {
                                const int px = patchRadius + gx * stride;
                                if (std::abs(px - sx) > patchRadius) continue;
                                const int pIdx = gy * buf.patchGridW + gx;
                                const float u = buf.patchU[pIdx];
                                const float v = buf.patchV[pIdx];
                                const float cVal = sampleBilinearFloat(
                                    buf.curr.data(), w, h,
                                    static_cast<float>(sx) + u,
                                    static_cast<float>(sy) + v);
                                const float weight = 1.0f / (1.0f + std::fabs(prevVal - cVal) * 0.15f);
                                sumU += u * weight;
                                sumV += v * weight;
                                sumW += weight;
                            }
                        }
                        if (sumW > 1e-4f) {
                            buf.flowU[sy * w + sx] = sumU / sumW;
                            buf.flowV[sy * w + sx] = sumV / sumW;
                        }
                    }
                }
            });
        }

        auto smoothChannel = [&](std::vector<float> &chan) {
            for (int s = 0; s < info.smoothingPasses; ++s) {
                team.parallelFor(h, [&](int y0, int y1) {
                    for (int y = y0; y < y1; ++y) {
                        const int row = y * w;
                        buf.smoothTmp[row] = chan[row];
                        for (int x = 1; x < w - 1; ++x) {
                            buf.smoothTmp[row + x] = 0.25f * chan[row + x - 1] + 0.5f * chan[row + x] + 0.25f * chan[row + x + 1];
                        }
                        if (w > 1) buf.smoothTmp[row + w - 1] = chan[row + w - 1];
                    }
                });
                team.parallelFor(h, [&](int y0, int y1) {
                    for (int y = y0; y < y1; ++y) {
                        const int row = y * w;
                        if (y == 0 || y == h - 1) {
                            std::memcpy(&chan[row], &buf.smoothTmp[row], static_cast<size_t>(w) * sizeof(float));
                        } else {
                            for (int x = 0; x < w; ++x) {
                                chan[row + x] = 0.25f * buf.smoothTmp[row - w + x] +
                                                0.50f * buf.smoothTmp[row + x] +
                                                0.25f * buf.smoothTmp[row + w + x];
                            }
                        }
                    }
                });
            }
        };

        smoothChannel(buf.flowU);
        smoothChannel(buf.flowV);
    }

    const auto &finest = levels[0];
    const int baseSize = finest.width * finest.height;
    const float scaleX = static_cast<float>(frameWidth) / static_cast<float>(finest.width);
    const float scaleY = static_cast<float>(frameHeight) / static_cast<float>(finest.height);
    const float maxShiftX = static_cast<float>(frameWidth) * 0.22f;
    const float maxShiftY = static_cast<float>(frameHeight) * 0.22f;

    packedFlowXY.resize(static_cast<size_t>(baseSize) * 2);
    for (int i = 0; i < baseSize; ++i) {
        packedFlowXY[i * 2] = clampf(finest.flowU[i] * scaleX, -maxShiftX, maxShiftX);
        packedFlowXY[i * 2 + 1] = clampf(finest.flowV[i] * scaleY, -maxShiftY, maxShiftY);
    }
}

} // namespace

FlowField computeOpticalFlowCpu(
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
    if (!prevGray || !currGray || frameWidth <= 0 || frameHeight <= 0) return result;

    RowParallelTeam team(std::max(1u, std::thread::hardware_concurrency()));
    auto levels = allocateCpuLevels(baseW, baseH, preset);
    if (levels.empty()) return result;

    const float rx = static_cast<float>(frameWidth) / static_cast<float>(baseW);
    const float ry = static_cast<float>(frameHeight) / static_cast<float>(baseH);
    team.parallelFor(baseH, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float sy = clampf((static_cast<float>(y) + 0.5f) * ry - 0.5f, 0.0f, static_cast<float>(frameHeight - 1));
            for (int x = 0; x < baseW; ++x) {
                const float sx = clampf((static_cast<float>(x) + 0.5f) * rx - 0.5f, 0.0f, static_cast<float>(frameWidth - 1));
                levels[0].prev[y * baseW + x] = sampleBilinearFloat(prevGray, frameWidth, frameHeight, sx, sy);
                levels[0].curr[y * baseW + x] = sampleBilinearFloat(currGray, frameWidth, frameHeight, sx, sy);
            }
        }
    });

    runDisPyramidCpu(team, levels, result.data, frameWidth, frameHeight, preset);
    return result;
}

struct CpuRenderEngine::Impl {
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
    QString lastError;

    RowParallelTeam team;
    std::vector<uint8_t> y[2];
    std::vector<uint8_t> u[2];
    std::vector<uint8_t> v[2];
    int prevSlot = 0;
    int currSlot = 0;

    int baseW = 0;
    int baseH = 0;
    std::vector<CpuLevelBuffers> levels;
    std::vector<float> flowXY;

    explicit Impl(int threads) : team(threads) {}

    void extractCurrBaseGrayAndOptionalFlow(int cs, bool computeFlow) {
        const float rx = static_cast<float>(workW) / static_cast<float>(baseW);
        const float ry = static_cast<float>(workH) / static_cast<float>(baseH);
        team.parallelFor(baseH, [&](int by0, int by1) {
            for (int by = by0; by < by1; ++by) {
                const float sy = clampf((static_cast<float>(by) + 0.5f) * ry - 0.5f, 0.0f, static_cast<float>(workH - 1));
                const int iy0 = static_cast<int>(sy);
                const int iy1 = std::min(iy0 + 1, workH - 1);
                const float fy = sy - static_cast<float>(iy0);
                for (int bx = 0; bx < baseW; ++bx) {
                    const float sx = clampf((static_cast<float>(bx) + 0.5f) * rx - 0.5f, 0.0f, static_cast<float>(workW - 1));
                    const int ix0 = static_cast<int>(sx);
                    const int ix1 = std::min(ix0 + 1, workW - 1);
                    const float fx = sx - static_cast<float>(ix0);
                    const float p00 = static_cast<float>(y[cs][iy0 * workW + ix0]);
                    const float p10 = static_cast<float>(y[cs][iy0 * workW + ix1]);
                    const float p01 = static_cast<float>(y[cs][iy1 * workW + ix0]);
                    const float p11 = static_cast<float>(y[cs][iy1 * workW + ix1]);
                    const float top = p00 + fx * (p10 - p00);
                    const float bot = p01 + fx * (p11 - p01);
                    levels[0].curr[by * baseW + bx] = top + fy * (bot - top);
                }
            }
        });

        if (computeFlow) {
            runDisPyramidCpu(team, levels, flowXY, workW, workH, preset);
        } else {
            std::fill(flowXY.begin(), flowXY.end(), 0.0f);
        }
    }

    inline Rgb3 sampleWarpedRgbAtOutputUv(float uOut, float vOut, float uT) const {
        float uSrc, vSrc;
        mapOutputUvToSourceUv(uOut, vOut, rotNorm, uSrc, vSrc);

        const float fxCoord = clampf(uSrc * static_cast<float>(baseW) - 0.5f, 0.0f, static_cast<float>(baseW - 1));
        const float fyCoord = clampf(vSrc * static_cast<float>(baseH) - 0.5f, 0.0f, static_cast<float>(baseH - 1));
        const int fx0 = static_cast<int>(fxCoord);
        const int fy0 = static_cast<int>(fyCoord);
        const int fx1 = std::min(fx0 + 1, baseW - 1);
        const int fy1 = std::min(fy0 + 1, baseH - 1);
        const float wx = fxCoord - static_cast<float>(fx0);
        const float wy = fyCoord - static_cast<float>(fy0);

        const size_t i00 = static_cast<size_t>(fy0 * baseW + fx0) * 2;
        const size_t i10 = static_cast<size_t>(fy0 * baseW + fx1) * 2;
        const size_t i01 = static_cast<size_t>(fy1 * baseW + fx0) * 2;
        const size_t i11 = static_cast<size_t>(fy1 * baseW + fx1) * 2;

        const float fdxTop = flowXY[i00] + wx * (flowXY[i10] - flowXY[i00]);
        const float fdxBot = flowXY[i01] + wx * (flowXY[i11] - flowXY[i01]);
        const float flowDx = fdxTop + wy * (fdxBot - fdxTop);

        const float fdyTop = flowXY[i00 + 1] + wx * (flowXY[i10 + 1] - flowXY[i00 + 1]);
        const float fdyBot = flowXY[i01 + 1] + wx * (flowXY[i11 + 1] - flowXY[i01 + 1]);
        const float flowDy = fdyTop + wy * (fdyBot - fdyTop);

        const float invW = 1.0f / static_cast<float>(workW);
        const float invH = 1.0f / static_cast<float>(workH);
        const float prevUCoord = clampf(uSrc - flowDx * uT * invW, 0.0f, 1.0f);
        const float prevVCoord = clampf(vSrc - flowDy * uT * invH, 0.0f, 1.0f);
        const float currUCoord = clampf(uSrc + flowDx * (1.0f - uT) * invW, 0.0f, 1.0f);
        const float currVCoord = clampf(vSrc + flowDy * (1.0f - uT) * invH, 0.0f, 1.0f);

        const int ps = prevSlot;
        const int cs = currSlot;
        const float py = sampleBilinearU8Norm(y[ps].data(), workW, workH, prevUCoord, prevVCoord);
        const float pu = sampleBilinearU8Norm(u[ps].data(), chromaW, chromaH, prevUCoord, prevVCoord);
        const float pv = sampleBilinearU8Norm(v[ps].data(), chromaW, chromaH, prevUCoord, prevVCoord);

        const float cy = sampleBilinearU8Norm(y[cs].data(), workW, workH, currUCoord, currVCoord);
        const float cu = sampleBilinearU8Norm(u[cs].data(), chromaW, chromaH, currUCoord, currVCoord);
        const float cv = sampleBilinearU8Norm(v[cs].data(), chromaW, chromaH, currUCoord, currVCoord);

        const Rgb3 rgbPrev = yuvToRgbBt(py, pu, pv, useBt709);
        const Rgb3 rgbCurr = yuvToRgbBt(cy, cu, cv, useBt709);
        return {
            rgbPrev.r + (rgbCurr.r - rgbPrev.r) * uT,
            rgbPrev.g + (rgbCurr.g - rgbPrev.g) * uT,
            rgbPrev.b + (rgbCurr.b - rgbPrev.b) * uT};
    }

    void ingestYuv420PIntoSlot(
        int slot,
        const uint8_t *yPtr, int yStride,
        const uint8_t *uPtr, int uStride,
        const uint8_t *vPtr, int vStride,
        int srcW, int srcH) {
        const int srcCW = std::max(1, srcW / 2);
        const int srcCH = std::max(1, srcH / 2);
        if (srcW == workW && srcH == workH) {
            team.parallelFor(workH, [&](int y0, int y1) {
                for (int row = y0; row < y1; ++row) {
                    std::memcpy(&y[slot][row * workW], yPtr + static_cast<size_t>(row) * yStride, workW);
                    if ((row & 1) == 0 && (row >> 1) < chromaH) {
                        const int crow = row >> 1;
                        std::memcpy(&u[slot][crow * chromaW], uPtr + static_cast<size_t>(crow) * uStride, chromaW);
                        std::memcpy(&v[slot][crow * chromaW], vPtr + static_cast<size_t>(crow) * vStride, chromaW);
                    }
                }
            });
        } else {
            team.parallelFor(workH, [&](int y0, int y1) {
                for (int row = y0; row < y1; ++row) {
                    const int sy = std::min((row * srcH) / workH, srcH - 1);
                    const uint8_t *sYRow = yPtr + static_cast<size_t>(sy) * yStride;
                    uint8_t *dYRow = &y[slot][row * workW];
                    for (int x = 0; x < workW; ++x) {
                        const int sx = std::min((x * srcW) / workW, srcW - 1);
                        dYRow[x] = sYRow[sx];
                    }
                    if ((row & 1) == 0 && (row >> 1) < chromaH) {
                        const int crow = row >> 1;
                        const int scy = std::min((crow * srcCH) / chromaH, srcCH - 1);
                        const uint8_t *sURow = uPtr + static_cast<size_t>(scy) * uStride;
                        const uint8_t *sVRow = vPtr + static_cast<size_t>(scy) * vStride;
                        uint8_t *dURow = &u[slot][crow * chromaW];
                        uint8_t *dVRow = &v[slot][crow * chromaW];
                        for (int cx = 0; cx < chromaW; ++cx) {
                            const int scx = std::min((cx * srcCW) / chromaW, srcCW - 1);
                            dURow[cx] = sURow[scx];
                            dVRow[cx] = sVRow[scx];
                        }
                    }
                }
            });
        }
    }

    void ingestNv12IntoSlot(
        int slot,
        const uint8_t *yPtr, int yStride,
        const uint8_t *uvPtr, int uvStride,
        int srcW, int srcH) {
        const int srcCW = std::max(1, srcW / 2);
        const int srcCH = std::max(1, srcH / 2);
        team.parallelFor(workH, [&](int y0, int y1) {
            for (int row = y0; row < y1; ++row) {
                const int sy = std::min((row * srcH) / workH, srcH - 1);
                const uint8_t *sYRow = yPtr + static_cast<size_t>(sy) * yStride;
                uint8_t *dYRow = &y[slot][row * workW];
                if (srcW == workW) {
                    std::memcpy(dYRow, sYRow, workW);
                } else {
                    for (int x = 0; x < workW; ++x) {
                        const int sx = std::min((x * srcW) / workW, srcW - 1);
                        dYRow[x] = sYRow[sx];
                    }
                }
                if ((row & 1) == 0 && (row >> 1) < chromaH) {
                    const int crow = row >> 1;
                    const int scy = std::min((crow * srcCH) / chromaH, srcCH - 1);
                    const uint8_t *sUvRow = uvPtr + static_cast<size_t>(scy) * uvStride;
                    uint8_t *dURow = &u[slot][crow * chromaW];
                    uint8_t *dVRow = &v[slot][crow * chromaW];
                    for (int cx = 0; cx < chromaW; ++cx) {
                        const int scx = (srcCW == chromaW) ? cx : std::min((cx * srcCW) / chromaW, srcCW - 1);
                        dURow[cx] = sUvRow[scx * 2];
                        dVRow[cx] = sUvRow[scx * 2 + 1];
                    }
                }
            }
        });
    }
};

CpuRenderEngine::CpuRenderEngine(
    int workWidth,
    int workHeight,
    int targetWidth,
    int targetHeight,
    int rotationDegrees,
    bool useBt709,
    SmoothnessPreset preset)
    : m_impl(std::make_unique<Impl>(std::max(1u, std::thread::hardware_concurrency()))) {
    m_impl->workW = workWidth;
    m_impl->workH = workHeight;
    m_impl->chromaW = std::max(1, workWidth / 2);
    m_impl->chromaH = std::max(1, workHeight / 2);
    m_impl->targetW = targetWidth;
    m_impl->targetH = targetHeight;
    m_impl->rotNorm = ((rotationDegrees % 360) + 360) % 360;
    m_impl->useBt709 = useBt709;
    m_impl->preset = preset;

    auto [bw, bh] = computeFlowBaseDimensions(workWidth, workHeight, preset);
    m_impl->baseW = bw;
    m_impl->baseH = bh;
    m_impl->levels = allocateCpuLevels(bw, bh, preset);
    if (m_impl->levels.empty()) {
        m_impl->lastError = QStringLiteral("Failed to allocate CPU optical-flow buffers.");
        return;
    }

    const size_t ySize = static_cast<size_t>(workWidth) * workHeight;
    const size_t uvSize = static_cast<size_t>(m_impl->chromaW) * m_impl->chromaH;
    for (int s = 0; s < 2; ++s) {
        m_impl->y[s].resize(ySize, 16);
        m_impl->u[s].resize(uvSize, 128);
        m_impl->v[s].resize(uvSize, 128);
    }
    m_impl->flowXY.resize(static_cast<size_t>(bw) * bh * 2, 0.0f);
    m_impl->initialized = true;
}

CpuRenderEngine::~CpuRenderEngine() = default;

bool CpuRenderEngine::isInitialized() const {
    return m_impl && m_impl->initialized;
}

QString CpuRenderEngine::backendDisplayName() const {
    return QStringLiteral("%1-Core CPU").arg(m_impl ? m_impl->team.threadCount() : 1);
}

int CpuRenderEngine::baseFlowWidth() const {
    return m_impl ? m_impl->baseW : 0;
}

int CpuRenderEngine::baseFlowHeight() const {
    return m_impl ? m_impl->baseH : 0;
}

QString CpuRenderEngine::lastError() const {
    return m_impl ? m_impl->lastError : QString();
}

bool CpuRenderEngine::uploadFirstFrameFromHostYuv420P(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uPtr, int uStride,
    const uint8_t *vPtr, int vStride,
    int srcW, int srcH) {
    if (!isInitialized()) return false;
    m_impl->prevSlot = 0;
    m_impl->currSlot = 0;
    m_impl->ingestYuv420PIntoSlot(0, yPtr, yStride, uPtr, uStride, vPtr, vStride, srcW, srcH);
    m_impl->extractCurrBaseGrayAndOptionalFlow(0, false);
    return true;
}

bool CpuRenderEngine::advanceAndUploadFromHostYuv420P(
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
    std::swap(m_impl->levels[0].prev, m_impl->levels[0].curr);

    const int cs = m_impl->currSlot;
    m_impl->ingestYuv420PIntoSlot(cs, yPtr, yStride, uPtr, uStride, vPtr, vStride, srcW, srcH);
    m_impl->extractCurrBaseGrayAndOptionalFlow(cs, computeFlow);
    return true;
}

bool CpuRenderEngine::uploadFirstFrameFromHostNv12(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uvPtr, int uvStride,
    int srcW, int srcH) {
    if (!isInitialized()) return false;
    m_impl->prevSlot = 0;
    m_impl->currSlot = 0;
    m_impl->ingestNv12IntoSlot(0, yPtr, yStride, uvPtr, uvStride, srcW, srcH);
    m_impl->extractCurrBaseGrayAndOptionalFlow(0, false);
    return true;
}

bool CpuRenderEngine::advanceAndUploadFromHostNv12(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uvPtr, int uvStride,
    int srcW, int srcH,
    bool computeFlow) {
    if (!isInitialized()) return false;
    if (m_impl->prevSlot == m_impl->currSlot) {
        m_impl->prevSlot = 0;
        m_impl->currSlot = 1;
    } else {
        std::swap(m_impl->prevSlot, m_impl->currSlot);
    }
    std::swap(m_impl->levels[0].prev, m_impl->levels[0].curr);

    const int cs = m_impl->currSlot;
    m_impl->ingestNv12IntoSlot(cs, yPtr, yStride, uvPtr, uvStride, srcW, srcH);
    m_impl->extractCurrBaseGrayAndOptionalFlow(cs, computeFlow);
    return true;
}

bool CpuRenderEngine::warpFrameToHostNv12(
    float t,
    uint8_t *dstY, int dstYStride,
    uint8_t *dstUV, int dstUVStride) {
    if (!isInitialized()) return false;
    const int tw = m_impl->targetW;
    const int th = m_impl->targetH;
    const int tcw = std::max(1, tw / 2);
    const int tch = std::max(1, th / 2);
    const float invTW = 1.0f / static_cast<float>(tw);
    const float invTH = 1.0f / static_cast<float>(th);

    m_impl->team.parallelFor(tch, [&](int cy0, int cy1) {
        for (int cy = cy0; cy < cy1; ++cy) {
            const int oy0 = cy * 2;
            const int oy1 = std::min(oy0 + 1, th - 1);
            const float v0 = (static_cast<float>(oy0) + 0.5f) * invTH;
            const float v1 = (static_cast<float>(oy1) + 0.5f) * invTH;

            uint8_t *yRow0 = dstY + static_cast<size_t>(oy0) * dstYStride;
            uint8_t *yRow1 = dstY + static_cast<size_t>(oy1) * dstYStride;
            uint8_t *uvRow = dstUV + static_cast<size_t>(cy) * dstUVStride;

            for (int cx = 0; cx < tcw; ++cx) {
                const int ox0 = cx * 2;
                const int ox1 = std::min(ox0 + 1, tw - 1);
                const float u0 = (static_cast<float>(ox0) + 0.5f) * invTW;
                const float u1 = (static_cast<float>(ox1) + 0.5f) * invTW;

                const Rgb3 rgb00 = m_impl->sampleWarpedRgbAtOutputUv(u0, v0, t);
                const Rgb3 rgb10 = m_impl->sampleWarpedRgbAtOutputUv(u1, v0, t);
                const Rgb3 rgb01 = m_impl->sampleWarpedRgbAtOutputUv(u0, v1, t);
                const Rgb3 rgb11 = m_impl->sampleWarpedRgbAtOutputUv(u1, v1, t);

                yRow0[ox0] = rgbToLimitedY(rgb00, m_impl->useBt709);
                yRow0[ox1] = rgbToLimitedY(rgb10, m_impl->useBt709);
                yRow1[ox0] = rgbToLimitedY(rgb01, m_impl->useBt709);
                yRow1[ox1] = rgbToLimitedY(rgb11, m_impl->useBt709);

                const Rgb3 avg{
                    0.25f * (rgb00.r + rgb10.r + rgb01.r + rgb11.r),
                    0.25f * (rgb00.g + rgb10.g + rgb01.g + rgb11.g),
                    0.25f * (rgb00.b + rgb10.b + rgb01.b + rgb11.b)};
                uint8_t uVal = 128, vVal = 128;
                rgbToLimitedUv(avg, m_impl->useBt709, uVal, vVal);
                uvRow[cx * 2] = uVal;
                uvRow[cx * 2 + 1] = vVal;
            }
        }
    });
    return true;
}

bool CpuRenderEngine::warpFrameToHostYuv420P(
    float t,
    uint8_t *dstY, int dstYStride,
    uint8_t *dstU, int dstUStride,
    uint8_t *dstV, int dstVStride) {
    if (!isInitialized()) return false;
    const int tw = m_impl->targetW;
    const int th = m_impl->targetH;
    const int tcw = std::max(1, tw / 2);
    const int tch = std::max(1, th / 2);
    const float invTW = 1.0f / static_cast<float>(tw);
    const float invTH = 1.0f / static_cast<float>(th);

    m_impl->team.parallelFor(tch, [&](int cy0, int cy1) {
        for (int cy = cy0; cy < cy1; ++cy) {
            const int oy0 = cy * 2;
            const int oy1 = std::min(oy0 + 1, th - 1);
            const float v0 = (static_cast<float>(oy0) + 0.5f) * invTH;
            const float v1 = (static_cast<float>(oy1) + 0.5f) * invTH;

            uint8_t *yRow0 = dstY + static_cast<size_t>(oy0) * dstYStride;
            uint8_t *yRow1 = dstY + static_cast<size_t>(oy1) * dstYStride;
            uint8_t *uRow = dstU + static_cast<size_t>(cy) * dstUStride;
            uint8_t *vRow = dstV + static_cast<size_t>(cy) * dstVStride;

            for (int cx = 0; cx < tcw; ++cx) {
                const int ox0 = cx * 2;
                const int ox1 = std::min(ox0 + 1, tw - 1);
                const float u0 = (static_cast<float>(ox0) + 0.5f) * invTW;
                const float u1 = (static_cast<float>(ox1) + 0.5f) * invTW;

                const Rgb3 rgb00 = m_impl->sampleWarpedRgbAtOutputUv(u0, v0, t);
                const Rgb3 rgb10 = m_impl->sampleWarpedRgbAtOutputUv(u1, v0, t);
                const Rgb3 rgb01 = m_impl->sampleWarpedRgbAtOutputUv(u0, v1, t);
                const Rgb3 rgb11 = m_impl->sampleWarpedRgbAtOutputUv(u1, v1, t);

                yRow0[ox0] = rgbToLimitedY(rgb00, m_impl->useBt709);
                yRow0[ox1] = rgbToLimitedY(rgb10, m_impl->useBt709);
                yRow1[ox0] = rgbToLimitedY(rgb01, m_impl->useBt709);
                yRow1[ox1] = rgbToLimitedY(rgb11, m_impl->useBt709);

                const Rgb3 avg{
                    0.25f * (rgb00.r + rgb10.r + rgb01.r + rgb11.r),
                    0.25f * (rgb00.g + rgb10.g + rgb01.g + rgb11.g),
                    0.25f * (rgb00.b + rgb10.b + rgb01.b + rgb11.b)};
                uint8_t uVal = 128, vVal = 128;
                rgbToLimitedUv(avg, m_impl->useBt709, uVal, vVal);
                uRow[cx] = uVal;
                vRow[cx] = vVal;
            }
        }
    });
    return true;
}

} // namespace purrmo
