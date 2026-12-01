#include "gl_compute_warp_engine.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QMetaObject>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLShaderProgram>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#ifndef GL_SHADER_STORAGE_BUFFER
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#endif
#ifndef GL_SHADER_STORAGE_BARRIER_BIT
#define GL_SHADER_STORAGE_BARRIER_BIT 0x00002000
#endif
#ifndef GL_BUFFER_UPDATE_BARRIER_BIT
#define GL_BUFFER_UPDATE_BARRIER_BIT 0x00000200
#endif
#ifndef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT 0x00000020
#endif
#ifndef GL_TEXTURE_FETCH_BARRIER_BIT
#define GL_TEXTURE_FETCH_BARRIER_BIT 0x00000008
#endif
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_RG32F
#define GL_RG32F 0x8230
#endif
#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_RG8
#define GL_RG8 0x822B
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifndef GL_RG
#define GL_RG 0x8227
#endif
#ifndef GL_READ_ONLY
#define GL_READ_ONLY 0x88B8
#endif
#ifndef GL_WRITE_ONLY
#define GL_WRITE_ONLY 0x88B9
#endif
#ifndef GL_READ_WRITE
#define GL_READ_WRITE 0x88BA
#endif
#ifndef GL_MAP_READ_BIT
#define GL_MAP_READ_BIT 0x0001
#endif
#ifndef GL_DYNAMIC_READ
#define GL_DYNAMIC_READ 0x88E9
#endif
#ifndef GL_UNPACK_ROW_LENGTH
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#endif
#ifndef GL_MAJOR_VERSION
#define GL_MAJOR_VERSION 0x821B
#endif
#ifndef GL_MINOR_VERSION
#define GL_MINOR_VERSION 0x821C
#endif

namespace purrmo {

namespace {

bool isSoftwareGlRenderer(const QString &renderer, const QString &vendor) {
    const QString c = (renderer + QLatin1Char(' ') + vendor).toLower();
    return c.trimmed().isEmpty() ||
           c.contains(QStringLiteral("llvmpipe")) ||
           c.contains(QStringLiteral("softpipe")) ||
           c.contains(QStringLiteral("swiftshader")) ||
           c.contains(QStringLiteral("software"));
}

struct GlContextLease {
    std::unique_ptr<QOffscreenSurface> surf;
    std::unique_ptr<QOpenGLContext> ctx;
    QOpenGLExtraFunctions *gl = nullptr;
    GlComputeDeviceInfo info;
    QString error;

    bool acquire() {
        auto *guiApp = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
        if (!guiApp) {
            error = QStringLiteral("No QGuiApplication active for OpenGL Compute context.");
            return false;
        }

        QSurfaceFormat fmt;
        fmt.setRenderableType(QSurfaceFormat::OpenGL);
        fmt.setVersion(4, 3);
        fmt.setProfile(QSurfaceFormat::CoreProfile);

        QThread *callerThread = QThread::currentThread();
        auto createOnGui = [&]() {
            surf = std::make_unique<QOffscreenSurface>();
            surf->setFormat(fmt);
            surf->create();
            if (!surf->isValid()) {
                surf.reset();
                return;
            }
            ctx = std::make_unique<QOpenGLContext>();
            ctx->setFormat(surf->format());
            if (!ctx->create() || ctx->isOpenGLES()) {
                ctx.reset();
                surf.reset();
                return;
            }
            if (callerThread != guiApp->thread() && ctx->thread() != callerThread) {
                ctx->moveToThread(callerThread);
            }
        };

        if (callerThread == guiApp->thread()) {
            createOnGui();
        } else {
            QMetaObject::invokeMethod(guiApp, createOnGui, Qt::BlockingQueuedConnection);
        }

        if (!surf || !ctx) {
            error = QStringLiteral("OpenGL 4.3 Core context not available on this display/GPU.");
            release();
            return false;
        }
        if (!ctx->makeCurrent(surf.get())) {
            error = QStringLiteral("Failed to make OpenGL Compute context current.");
            release();
            return false;
        }

        gl = ctx->extraFunctions();
        if (!gl) {
            error = QStringLiteral("OpenGL extra compute functions unavailable.");
            release();
            return false;
        }

        const char *ren = reinterpret_cast<const char *>(gl->glGetString(GL_RENDERER));
        const char *ven = reinterpret_cast<const char *>(gl->glGetString(GL_VENDOR));
        const char *ver = reinterpret_cast<const char *>(gl->glGetString(GL_VERSION));
        GLint maj = 0, min = 0;
        gl->glGetIntegerv(GL_MAJOR_VERSION, &maj);
        gl->glGetIntegerv(GL_MINOR_VERSION, &min);

        info.available = true;
        info.renderer = ren ? QString::fromUtf8(ren).trimmed() : QStringLiteral("OpenGL GPU");
        info.vendor = ven ? QString::fromUtf8(ven).trimmed() : QString();
        info.versionString = ver ? QString::fromUtf8(ver).trimmed() : QString();
        info.majorVersion = maj;
        info.minorVersion = min;
        info.computeSupported = (maj > 4 || (maj == 4 && min >= 3));
        info.isHardwareGpu = info.computeSupported && !isSoftwareGlRenderer(info.renderer, info.vendor);

        if (!info.computeSupported) {
            error = QStringLiteral("OpenGL %1.%2 lacks Compute Shader support (4.3+ required).").arg(maj).arg(min);
            release();
            return false;
        }
        return true;
    }

    void release() {
        if (ctx) {
            ctx->doneCurrent();
            ctx.reset();
        }
        if (surf) {
            if (surf->thread() != QThread::currentThread()) {
                surf.release()->deleteLater();
            } else {
                surf.reset();
            }
        }
        gl = nullptr;
    }

    ~GlContextLease() {
        release();
    }
};

GLuint createImmutableTex2D(QOpenGLExtraFunctions *gl, GLenum internalFmt, int w, int h, GLint filter) {
    GLuint tex = 0;
    gl->glGenTextures(1, &tex);
    gl->glBindTexture(GL_TEXTURE_2D, tex);
    gl->glTexStorage2D(GL_TEXTURE_2D, 1, internalFmt, std::max(1, w), std::max(1, h));
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl->glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

bool compileComputeProgram(
    std::unique_ptr<QOpenGLShaderProgram> &prog,
    const char *src,
    const char *name,
    QString &outError) {
    prog = std::make_unique<QOpenGLShaderProgram>();
    if (!prog->addShaderFromSourceCode(QOpenGLShader::Compute, src) || !prog->link()) {
        outError = QStringLiteral("GLSL compute shader '%1' failed: %2").arg(QString::fromUtf8(name), prog->log());
        prog.reset();
        return false;
    }
    return true;
}

constexpr const char *kResampleYuv420Shader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uSrcY;
layout(binding = 1) uniform sampler2D uSrcU;
layout(binding = 2) uniform sampler2D uSrcV;
layout(r8, binding = 0) writeonly uniform image2D uDstY;
layout(r8, binding = 1) writeonly uniform image2D uDstU;
layout(r8, binding = 2) writeonly uniform image2D uDstV;
uniform ivec2 uDstSize;
uniform ivec2 uDstChromaSize;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uDstSize.x || y >= uDstSize.y) return;

    vec2 uv = (vec2(x, y) + 0.5) / vec2(uDstSize);
    imageStore(uDstY, ivec2(x, y), vec4(texture(uSrcY, uv).r, 0.0, 0.0, 1.0));

    if ((x & 1) == 0 && (y & 1) == 0) {
        int cx = x >> 1;
        int cy = y >> 1;
        if (cx < uDstChromaSize.x && cy < uDstChromaSize.y) {
            vec2 cuv = (vec2(cx, cy) + 0.5) / vec2(uDstChromaSize);
            imageStore(uDstU, ivec2(cx, cy), vec4(texture(uSrcU, cuv).r, 0.0, 0.0, 1.0));
            imageStore(uDstV, ivec2(cx, cy), vec4(texture(uSrcV, cuv).r, 0.0, 0.0, 1.0));
        }
    }
}
)glsl";

constexpr const char *kResampleNv12Shader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uSrcY;
layout(binding = 1) uniform sampler2D uSrcUV;
layout(r8, binding = 0) writeonly uniform image2D uDstY;
layout(r8, binding = 1) writeonly uniform image2D uDstU;
layout(r8, binding = 2) writeonly uniform image2D uDstV;
uniform ivec2 uDstSize;
uniform ivec2 uDstChromaSize;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uDstSize.x || y >= uDstSize.y) return;

    vec2 uv = (vec2(x, y) + 0.5) / vec2(uDstSize);
    imageStore(uDstY, ivec2(x, y), vec4(texture(uSrcY, uv).r, 0.0, 0.0, 1.0));

    if ((x & 1) == 0 && (y & 1) == 0) {
        int cx = x >> 1;
        int cy = y >> 1;
        if (cx < uDstChromaSize.x && cy < uDstChromaSize.y) {
            vec2 cuv = (vec2(cx, cy) + 0.5) / vec2(uDstChromaSize);
            vec2 uvVal = texture(uSrcUV, cuv).rg;
            imageStore(uDstU, ivec2(cx, cy), vec4(uvVal.r, 0.0, 0.0, 1.0));
            imageStore(uDstV, ivec2(cx, cy), vec4(uvVal.g, 0.0, 0.0, 1.0));
        }
    }
}
)glsl";

constexpr const char *kExtractBaseGrayShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uSrcY;
layout(r32f, binding = 0) writeonly uniform image2D uDstGray;
uniform ivec2 uDstSize;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uDstSize.x || y >= uDstSize.y) return;
    vec2 uv = (vec2(x, y) + 0.5) / vec2(uDstSize);
    float val = texture(uSrcY, uv).r * 255.0;
    imageStore(uDstGray, ivec2(x, y), vec4(val, 0.0, 0.0, 1.0));
}
)glsl";

constexpr const char *kDownsampleHalfGrayShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uFiner;
layout(r32f, binding = 0) writeonly uniform image2D uCoarser;
uniform ivec2 uFinerSize;
uniform ivec2 uCoarserSize;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uCoarserSize.x || y >= uCoarserSize.y) return;
    int sx0 = min(x * 2, uFinerSize.x - 1);
    int sx1 = min(sx0 + 1, uFinerSize.x - 1);
    int sy0 = min(y * 2, uFinerSize.y - 1);
    int sy1 = min(sy0 + 1, uFinerSize.y - 1);
    float sum = texelFetch(uFiner, ivec2(sx0, sy0), 0).r +
                texelFetch(uFiner, ivec2(sx1, sy0), 0).r +
                texelFetch(uFiner, ivec2(sx0, sy1), 0).r +
                texelFetch(uFiner, ivec2(sx1, sy1), 0).r;
    imageStore(uCoarser, ivec2(x, y), vec4(0.25 * sum, 0.0, 0.0, 1.0));
}
)glsl";

constexpr const char *kZeroFlowShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(rg32f, binding = 0) writeonly uniform image2D uFlowXY;
uniform ivec2 uSize;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uSize.x || y >= uSize.y) return;
    imageStore(uFlowXY, ivec2(x, y), vec4(0.0));
}
)glsl";

constexpr const char *kUpsampleFlowShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uCoarseFlow;
layout(rg32f, binding = 0) writeonly uniform image2D uFineFlow;
uniform ivec2 uFineSize;
uniform vec2 uScaleMult;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uFineSize.x || y >= uFineSize.y) return;
    vec2 uv = (vec2(x, y) + 0.5) / vec2(uFineSize);
    vec2 flow = texture(uCoarseFlow, uv).rg * uScaleMult;
    imageStore(uFineFlow, ivec2(x, y), vec4(flow, 0.0, 0.0));
}
)glsl";

constexpr const char *kComputeGradientsShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uPrev;
layout(rg32f, binding = 0) writeonly uniform image2D uGradXY;
uniform ivec2 uSize;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uSize.x || y >= uSize.y) return;
    if (x == 0 || y == 0 || x == uSize.x - 1 || y == uSize.y - 1) {
        imageStore(uGradXY, ivec2(x, y), vec4(0.0));
        return;
    }
    float left = texelFetch(uPrev, ivec2(x - 1, y), 0).r;
    float right = texelFetch(uPrev, ivec2(x + 1, y), 0).r;
    float up = texelFetch(uPrev, ivec2(x, y - 1), 0).r;
    float down = texelFetch(uPrev, ivec2(x, y + 1), 0).r;
    imageStore(uGradXY, ivec2(x, y), vec4(0.5 * (right - left), 0.5 * (down - up), 0.0, 0.0));
}
)glsl";

constexpr const char *kSolvePatchesDisShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uPrev;
layout(binding = 1) uniform sampler2D uCurr;
layout(binding = 2) uniform sampler2D uGradXY;
layout(binding = 3) uniform sampler2D uFlowXY;
layout(rg32f, binding = 0) writeonly uniform image2D uPatchFlowXY;

uniform ivec2 uImgSize;
uniform ivec2 uGridSize;
uniform int uPatchRadius;
uniform int uStride;
uniform int uIterations;
uniform float uMaxLocalDelta;
uniform float uRegLambda;

void main() {
    int gx = int(gl_GlobalInvocationID.x);
    int gy = int(gl_GlobalInvocationID.y);
    if (gx >= uGridSize.x || gy >= uGridSize.y) return;

    int px = uPatchRadius + gx * uStride;
    int py = uPatchRadius + gy * uStride;
    vec2 flow = texelFetch(uFlowXY, ivec2(px, py), 0).rg;

    float sxx = uRegLambda;
    float sxy = 0.0;
    float syy = uRegLambda;
    for (int dy = -uPatchRadius; dy <= uPatchRadius; ++dy) {
        for (int dx = -uPatchRadius; dx <= uPatchRadius; ++dx) {
            vec2 g = texelFetch(uGradXY, ivec2(px + dx, py + dy), 0).rg;
            sxx += g.x * g.x;
            sxy += g.x * g.y;
            syy += g.y * g.y;
        }
    }

    float det = sxx * syy - sxy * sxy;
    if (det > 1e-3) {
        float invDet = 1.0 / det;
        float h00 = syy * invDet;
        float h01 = -sxy * invDet;
        float h11 = sxx * invDet;
        vec2 invImg = 1.0 / vec2(uImgSize);

        for (int iter = 0; iter < uIterations; ++iter) {
            float bx = 0.0;
            float by = 0.0;
            for (int dy = -uPatchRadius; dy <= uPatchRadius; ++dy) {
                int sy = py + dy;
                for (int dx = -uPatchRadius; dx <= uPatchRadius; ++dx) {
                    int sx = px + dx;
                    vec2 currUv = (vec2(sx, sy) + flow + 0.5) * invImg;
                    float cVal = texture(uCurr, currUv).r;
                    float pVal = texelFetch(uPrev, ivec2(sx, sy), 0).r;
                    vec2 g = texelFetch(uGradXY, ivec2(sx, sy), 0).rg;
                    float diff = pVal - cVal;
                    bx += g.x * diff;
                    by += g.y * diff;
                }
            }
            float du = clamp(h00 * bx + h01 * by, -4.0, 4.0);
            float dv = clamp(h01 * bx + h11 * by, -4.0, 4.0);
            flow = clamp(flow + vec2(du, dv), vec2(-uMaxLocalDelta), vec2(uMaxLocalDelta));
            if (abs(du) < 0.05 && abs(dv) < 0.05) break;
        }
    }

    imageStore(uPatchFlowXY, ivec2(gx, gy), vec4(flow, 0.0, 0.0));
}
)glsl";

constexpr const char *kDensifyGatherShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uPrev;
layout(binding = 1) uniform sampler2D uCurr;
layout(binding = 2) uniform sampler2D uPatchFlowXY;
layout(rg32f, binding = 0) uniform image2D uFlowXY;

uniform ivec2 uImgSize;
uniform ivec2 uGridSize;
uniform int uPatchRadius;
uniform int uStride;

void main() {
    int sx = int(gl_GlobalInvocationID.x);
    int sy = int(gl_GlobalInvocationID.y);
    if (sx >= uImgSize.x || sy >= uImgSize.y) return;

    int minGy = max(0, (sy - 2 * uPatchRadius + uStride - 1) / uStride);
    int maxGy = min(uGridSize.y - 1, sy / uStride);
    int minGx = max(0, (sx - 2 * uPatchRadius + uStride - 1) / uStride);
    int maxGx = min(uGridSize.x - 1, sx / uStride);

    float prevVal = texelFetch(uPrev, ivec2(sx, sy), 0).r;
    vec2 invImg = 1.0 / vec2(uImgSize);
    vec2 sumFlow = vec2(0.0);
    float sumW = 0.0;

    for (int gy = minGy; gy <= maxGy; ++gy) {
        int py = uPatchRadius + gy * uStride;
        if (abs(py - sy) > uPatchRadius) continue;
        for (int gx = minGx; gx <= maxGx; ++gx) {
            int px = uPatchRadius + gx * uStride;
            if (abs(px - sx) > uPatchRadius) continue;

            vec2 flow = texelFetch(uPatchFlowXY, ivec2(gx, gy), 0).rg;
            vec2 currUv = (vec2(sx, sy) + flow + 0.5) * invImg;
            float cVal = texture(uCurr, currUv).r;
            float err = abs(prevVal - cVal);
            float w = 1.0 / (1.0 + err * 0.15);
            sumFlow += flow * w;
            sumW += w;
        }
    }

    if (sumW > 1e-4) {
        imageStore(uFlowXY, ivec2(sx, sy), vec4(sumFlow / sumW, 0.0, 0.0));
    }
}
)glsl";

constexpr const char *kBoxSmoothSeparableShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uSrcFlow;
layout(rg32f, binding = 0) writeonly uniform image2D uDstFlow;
uniform ivec2 uSize;
uniform ivec2 uDir;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uSize.x || y >= uSize.y) return;

    ivec2 p = ivec2(x, y);
    vec2 val;
    if ((uDir.x != 0 && (x == 0 || x == uSize.x - 1)) ||
        (uDir.y != 0 && (y == 0 || y == uSize.y - 1))) {
        val = texelFetch(uSrcFlow, p, 0).rg;
    } else {
        val = 0.25 * texelFetch(uSrcFlow, p - uDir, 0).rg +
              0.50 * texelFetch(uSrcFlow, p, 0).rg +
              0.25 * texelFetch(uSrcFlow, p + uDir, 0).rg;
    }
    imageStore(uDstFlow, p, vec4(val, 0.0, 0.0));
}
)glsl";

constexpr const char *kPackScaledFlowShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uFinestFlow;
layout(rg32f, binding = 0) writeonly uniform image2D uPackedFlow;
uniform ivec2 uSize;
uniform vec2 uScale;
uniform vec2 uMaxShift;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uSize.x || y >= uSize.y) return;
    vec2 f = texelFetch(uFinestFlow, ivec2(x, y), 0).rg * uScale;
    f = clamp(f, -uMaxShift, uMaxShift);
    imageStore(uPackedFlow, ivec2(x, y), vec4(f, 0.0, 0.0));
}
)glsl";

// Writes aligned 32-bit uint words for 4x2 pixel tiles into NV12 SSBO:
//   [outYWords]: uStrideWords * targetH uints
//   [outUvWords]: uStrideWords * (targetH / 2) uints stored immediately after at uUvWordOffset
constexpr const char *kWarpToNv12FusedShader = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;

layout(binding = 0) uniform sampler2D uPrevY;
layout(binding = 1) uniform sampler2D uPrevU;
layout(binding = 2) uniform sampler2D uPrevV;
layout(binding = 3) uniform sampler2D uCurrY;
layout(binding = 4) uniform sampler2D uCurrU;
layout(binding = 5) uniform sampler2D uCurrV;
layout(binding = 6) uniform sampler2D uFlowXY;

layout(std430, binding = 0) writeonly buffer OutNv12Buf {
    uint outWords[];
};

uniform ivec2 uWorkSize;
uniform ivec2 uTargetSize;
uniform int uStrideWords;
uniform int uUvWordOffset;
uniform int uRotNorm;
uniform int uUseBt709;
uniform float uT;

vec2 mapOutputUvToSourceUv(vec2 uvOut) {
    if (uRotNorm == 90) return vec2(uvOut.y, 1.0 - uvOut.x);
    if (uRotNorm == 180) return vec2(1.0 - uvOut.x, 1.0 - uvOut.y);
    if (uRotNorm == 270) return vec2(1.0 - uvOut.y, uvOut.x);
    return uvOut;
}

vec3 yuvToRgbBt(float yRaw, float uRaw, float vRaw) {
    float y = max(0.0, (yRaw - 0.0627451) * 1.16438356);
    float u = uRaw - 0.5;
    float v = vRaw - 0.5;
    if (uUseBt709 != 0) {
        return clamp(vec3(
            y + 1.792741 * v,
            y - 0.213249 * u - 0.532909 * v,
            y + 2.112402 * u), 0.0, 1.0);
    }
    return clamp(vec3(
        y + 1.596027 * v,
        y - 0.391762 * u - 0.812968 * v,
        y + 2.017232 * u), 0.0, 1.0);
}

vec3 sampleWarpedRgb(vec2 uvOut, vec2 invWork) {
    vec2 uvSrc = mapOutputUvToSourceUv(uvOut);
    vec2 flow = texture(uFlowXY, uvSrc).rg;
    vec2 prevUv = clamp(uvSrc - flow * uT * invWork, vec2(0.0), vec2(1.0));
    vec2 currUv = clamp(uvSrc + flow * (1.0 - uT) * invWork, vec2(0.0), vec2(1.0));

    float py = texture(uPrevY, prevUv).r;
    float pu = texture(uPrevU, prevUv).r;
    float pv = texture(uPrevV, prevUv).r;

    float cy = texture(uCurrY, currUv).r;
    float cu = texture(uCurrU, currUv).r;
    float cv = texture(uCurrV, currUv).r;

    vec3 rgbPrev = yuvToRgbBt(py, pu, pv);
    vec3 rgbCurr = yuvToRgbBt(cy, cu, cv);
    return mix(rgbPrev, rgbCurr, uT);
}

uint rgbToLimitedYByte(vec3 rgb) {
    float luma = (uUseBt709 != 0)
                     ? (0.2126 * rgb.r + 0.7152 * rgb.g + 0.0722 * rgb.b)
                     : (0.2990 * rgb.r + 0.5870 * rgb.g + 0.1140 * rgb.b);
    int yInt = int(round(16.0 + 219.0 * luma));
    return uint(clamp(yInt, 16, 235));
}

void rgbToLimitedUvBytes(vec3 rgb, out uint uByte, out uint vByte) {
    float uF, vF;
    if (uUseBt709 != 0) {
        uF = 128.0 + 224.0 * (-0.114572 * rgb.r - 0.385428 * rgb.g + 0.500000 * rgb.b);
        vF = 128.0 + 224.0 * (0.500000 * rgb.r - 0.454153 * rgb.g - 0.045847 * rgb.b);
    } else {
        uF = 128.0 + 224.0 * (-0.168736 * rgb.r - 0.331264 * rgb.g + 0.500000 * rgb.b);
        vF = 128.0 + 224.0 * (0.500000 * rgb.r - 0.418688 * rgb.g - 0.081312 * rgb.b);
    }
    uByte = uint(clamp(int(round(uF)), 16, 240));
    vByte = uint(clamp(int(round(vF)), 16, 240));
}

void main() {
    int qx = int(gl_GlobalInvocationID.x);
    int cy = int(gl_GlobalInvocationID.y);
    int targetChromaH = max(1, uTargetSize.y >> 1);
    if (qx >= uStrideWords || cy >= targetChromaH) return;

    int oy0 = cy << 1;
    int oy1 = min(oy0 + 1, uTargetSize.y - 1);
    int ox0 = min(qx * 4 + 0, uTargetSize.x - 1);
    int ox1 = min(qx * 4 + 1, uTargetSize.x - 1);
    int ox2 = min(qx * 4 + 2, uTargetSize.x - 1);
    int ox3 = min(qx * 4 + 3, uTargetSize.x - 1);

    vec2 invTarget = 1.0 / vec2(uTargetSize);
    vec2 invWork = 1.0 / vec2(uWorkSize);

    float vTop = (float(oy0) + 0.5) * invTarget.y;
    float vBot = (float(oy1) + 0.5) * invTarget.y;

    float u0 = (float(ox0) + 0.5) * invTarget.x;
    float u1 = (float(ox1) + 0.5) * invTarget.x;
    float u2 = (float(ox2) + 0.5) * invTarget.x;
    float u3 = (float(ox3) + 0.5) * invTarget.x;

    vec3 rgbT0 = sampleWarpedRgb(vec2(u0, vTop), invWork);
    vec3 rgbT1 = sampleWarpedRgb(vec2(u1, vTop), invWork);
    vec3 rgbT2 = sampleWarpedRgb(vec2(u2, vTop), invWork);
    vec3 rgbT3 = sampleWarpedRgb(vec2(u3, vTop), invWork);

    vec3 rgbB0 = sampleWarpedRgb(vec2(u0, vBot), invWork);
    vec3 rgbB1 = sampleWarpedRgb(vec2(u1, vBot), invWork);
    vec3 rgbB2 = sampleWarpedRgb(vec2(u2, vBot), invWork);
    vec3 rgbB3 = sampleWarpedRgb(vec2(u3, vBot), invWork);

    uint yWordTop = rgbToLimitedYByte(rgbT0) |
                    (rgbToLimitedYByte(rgbT1) << 8) |
                    (rgbToLimitedYByte(rgbT2) << 16) |
                    (rgbToLimitedYByte(rgbT3) << 24);
    uint yWordBot = rgbToLimitedYByte(rgbB0) |
                    (rgbToLimitedYByte(rgbB1) << 8) |
                    (rgbToLimitedYByte(rgbB2) << 16) |
                    (rgbToLimitedYByte(rgbB3) << 24);

    outWords[oy0 * uStrideWords + qx] = yWordTop;
    outWords[oy1 * uStrideWords + qx] = yWordBot;

    vec3 quad0 = 0.25 * (rgbT0 + rgbT1 + rgbB0 + rgbB1);
    vec3 quad1 = 0.25 * (rgbT2 + rgbT3 + rgbB2 + rgbB3);
    uint uc0, vc0, uc1, vc1;
    rgbToLimitedUvBytes(quad0, uc0, vc0);
    rgbToLimitedUvBytes(quad1, uc1, vc1);
    uint uvWord = uc0 | (vc0 << 8) | (uc1 << 16) | (vc1 << 24);
    outWords[uUvWordOffset + cy * uStrideWords + qx] = uvWord;
}
)glsl";

struct GlLevelTextures {
    int width = 0;
    int height = 0;
    int patchGridW = 0;
    int patchGridH = 0;
    GLuint prev = 0;
    GLuint curr = 0;
    GLuint gradXY = 0;
    GLuint flowXY = 0;
    GLuint smoothTmp = 0;
    GLuint patchFlowXY = 0;
};

struct GlDisPrograms {
    std::unique_ptr<QOpenGLShaderProgram> downsampleHalfGray;
    std::unique_ptr<QOpenGLShaderProgram> zeroFlow;
    std::unique_ptr<QOpenGLShaderProgram> upsampleFlow;
    std::unique_ptr<QOpenGLShaderProgram> computeGradients;
    std::unique_ptr<QOpenGLShaderProgram> solvePatchesDis;
    std::unique_ptr<QOpenGLShaderProgram> densifyGather;
    std::unique_ptr<QOpenGLShaderProgram> boxSmooth;
    std::unique_ptr<QOpenGLShaderProgram> packScaledFlow;

    bool init(QString &err) {
        return compileComputeProgram(downsampleHalfGray, kDownsampleHalfGrayShader, "downsampleHalfGray", err) &&
               compileComputeProgram(zeroFlow, kZeroFlowShader, "zeroFlow", err) &&
               compileComputeProgram(upsampleFlow, kUpsampleFlowShader, "upsampleFlow", err) &&
               compileComputeProgram(computeGradients, kComputeGradientsShader, "computeGradients", err) &&
               compileComputeProgram(solvePatchesDis, kSolvePatchesDisShader, "solvePatchesDis", err) &&
               compileComputeProgram(densifyGather, kDensifyGatherShader, "densifyGather", err) &&
               compileComputeProgram(boxSmooth, kBoxSmoothSeparableShader, "boxSmooth", err) &&
               compileComputeProgram(packScaledFlow, kPackScaledFlowShader, "packScaledFlow", err);
    }

    void reset() {
        downsampleHalfGray.reset();
        zeroFlow.reset();
        upsampleFlow.reset();
        computeGradients.reset();
        solvePatchesDis.reset();
        densifyGather.reset();
        boxSmooth.reset();
        packScaledFlow.reset();
    }
};

void freeGlLevels(QOpenGLExtraFunctions *gl, std::vector<GlLevelTextures> &levels) {
    if (!gl) {
        levels.clear();
        return;
    }
    for (auto &lvl : levels) {
        GLuint tids[] = {lvl.prev, lvl.curr, lvl.gradXY, lvl.flowXY, lvl.smoothTmp, lvl.patchFlowXY};
        gl->glDeleteTextures(6, tids);
    }
    levels.clear();
}

bool allocateGlLevels(
    QOpenGLExtraFunctions *gl,
    int baseW, int baseH,
    SmoothnessPreset preset,
    std::vector<GlLevelTextures> &outLevels) {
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
        GlLevelTextures b;
        b.width = w;
        b.height = h;
        int gx = 0;
        for (int px = patchRadius; px < w - patchRadius; px += stride) gx++;
        int gy = 0;
        for (int py = patchRadius; py < h - patchRadius; py += stride) gy++;
        b.patchGridW = gx;
        b.patchGridH = gy;

        b.prev = createImmutableTex2D(gl, GL_R32F, w, h, GL_LINEAR);
        b.curr = createImmutableTex2D(gl, GL_R32F, w, h, GL_LINEAR);
        b.gradXY = createImmutableTex2D(gl, GL_RG32F, w, h, GL_NEAREST);
        b.flowXY = createImmutableTex2D(gl, GL_RG32F, w, h, GL_LINEAR);
        b.smoothTmp = createImmutableTex2D(gl, GL_RG32F, w, h, GL_NEAREST);
        b.patchFlowXY = createImmutableTex2D(gl, GL_RG32F, std::max(1, gx), std::max(1, gy), GL_NEAREST);

        if (!b.prev || !b.curr || !b.gradXY || !b.flowXY || !b.smoothTmp || !b.patchFlowXY) {
            outLevels.push_back(b);
            freeGlLevels(gl, outLevels);
            return false;
        }
        outLevels.push_back(b);
    }
    return !outLevels.empty();
}

inline void dispatch2D(QOpenGLExtraFunctions *gl, int w, int h) {
    gl->glDispatchCompute(static_cast<GLuint>((w + 15) / 16), static_cast<GLuint>((h + 7) / 8), 1);
}

inline void imageBarrier(QOpenGLExtraFunctions *gl) {
    gl->glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
}

void bindTexture2DUnit(QOpenGLExtraFunctions *gl, int unit, GLuint tex) {
    gl->glActiveTexture(GL_TEXTURE0 + unit);
    gl->glBindTexture(GL_TEXTURE_2D, tex);
}

inline void setUniformI2(QOpenGLExtraFunctions *gl, QOpenGLShaderProgram &prog, const char *name, int x, int y) {
    const int loc = prog.uniformLocation(name);
    if (loc >= 0) gl->glUniform2i(loc, x, y);
}

void runDisPyramidGl(
    QOpenGLExtraFunctions *gl,
    GlDisPrograms &progs,
    std::vector<GlLevelTextures> &levels,
    GLuint packedFlowTex,
    int frameWidth,
    int frameHeight,
    SmoothnessPreset preset) {
    const auto info = smoothnessInfo(preset);
    const int patchRadius = info.patchRadius;
    const int stride = std::max(2, patchRadius);
    const int numLevels = static_cast<int>(levels.size());

    // 1. Build Gaussian/Box downsample pyramid for prev & curr
    progs.downsampleHalfGray->bind();
    for (int lvl = 1; lvl < numLevels; ++lvl) {
        const auto &finer = levels[lvl - 1];
        const auto &coarser = levels[lvl];
        setUniformI2(gl, *progs.downsampleHalfGray, "uFinerSize", finer.width, finer.height);
        setUniformI2(gl, *progs.downsampleHalfGray, "uCoarserSize", coarser.width, coarser.height);
        progs.downsampleHalfGray->setUniformValue("uFiner", 0);

        bindTexture2DUnit(gl, 0, finer.prev);
        gl->glBindImageTexture(0, coarser.prev, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
        dispatch2D(gl, coarser.width, coarser.height);

        bindTexture2DUnit(gl, 0, finer.curr);
        gl->glBindImageTexture(0, coarser.curr, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
        dispatch2D(gl, coarser.width, coarser.height);

        imageBarrier(gl);
    }

    // 2. Zero coarsest flow
    auto &coarsest = levels.back();
    progs.zeroFlow->bind();
    setUniformI2(gl, *progs.zeroFlow, "uSize", coarsest.width, coarsest.height);
    gl->glBindImageTexture(0, coarsest.flowXY, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
    dispatch2D(gl, coarsest.width, coarsest.height);
    imageBarrier(gl);

    // 3. Coarse-to-fine DIS refinement
    for (int lvl = numLevels - 1; lvl >= 0; --lvl) {
        auto &buf = levels[lvl];

        if (lvl < numLevels - 1) {
            const auto &prevCoarse = levels[lvl + 1];
            progs.upsampleFlow->bind();
            progs.upsampleFlow->setUniformValue("uCoarseFlow", 0);
            setUniformI2(gl, *progs.upsampleFlow, "uFineSize", buf.width, buf.height);
            progs.upsampleFlow->setUniformValue(
                "uScaleMult",
                static_cast<float>(buf.width) / static_cast<float>(prevCoarse.width),
                static_cast<float>(buf.height) / static_cast<float>(prevCoarse.height));
            bindTexture2DUnit(gl, 0, prevCoarse.flowXY);
            gl->glBindImageTexture(0, buf.flowXY, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
            dispatch2D(gl, buf.width, buf.height);
            imageBarrier(gl);
        }

        // Spatial gradients on prev
        progs.computeGradients->bind();
        progs.computeGradients->setUniformValue("uPrev", 0);
        setUniformI2(gl, *progs.computeGradients, "uSize", buf.width, buf.height);
        bindTexture2DUnit(gl, 0, buf.prev);
        gl->glBindImageTexture(0, buf.gradXY, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
        dispatch2D(gl, buf.width, buf.height);
        imageBarrier(gl);

        if (buf.patchGridW > 0 && buf.patchGridH > 0) {
            const float maxLocalDelta = std::max(6.0f, static_cast<float>(std::min(buf.width, buf.height)) * 0.18f);

            progs.solvePatchesDis->bind();
            progs.solvePatchesDis->setUniformValue("uPrev", 0);
            progs.solvePatchesDis->setUniformValue("uCurr", 1);
            progs.solvePatchesDis->setUniformValue("uGradXY", 2);
            progs.solvePatchesDis->setUniformValue("uFlowXY", 3);
            setUniformI2(gl, *progs.solvePatchesDis, "uImgSize", buf.width, buf.height);
            setUniformI2(gl, *progs.solvePatchesDis, "uGridSize", buf.patchGridW, buf.patchGridH);
            progs.solvePatchesDis->setUniformValue("uPatchRadius", patchRadius);
            progs.solvePatchesDis->setUniformValue("uStride", stride);
            progs.solvePatchesDis->setUniformValue("uIterations", info.iterationsPerLevel);
            progs.solvePatchesDis->setUniformValue("uMaxLocalDelta", maxLocalDelta);
            progs.solvePatchesDis->setUniformValue("uRegLambda", 40.0f);

            bindTexture2DUnit(gl, 0, buf.prev);
            bindTexture2DUnit(gl, 1, buf.curr);
            bindTexture2DUnit(gl, 2, buf.gradXY);
            bindTexture2DUnit(gl, 3, buf.flowXY);
            gl->glBindImageTexture(0, buf.patchFlowXY, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
            dispatch2D(gl, buf.patchGridW, buf.patchGridH);
            imageBarrier(gl);

            progs.densifyGather->bind();
            progs.densifyGather->setUniformValue("uPrev", 0);
            progs.densifyGather->setUniformValue("uCurr", 1);
            progs.densifyGather->setUniformValue("uPatchFlowXY", 2);
            setUniformI2(gl, *progs.densifyGather, "uImgSize", buf.width, buf.height);
            setUniformI2(gl, *progs.densifyGather, "uGridSize", buf.patchGridW, buf.patchGridH);
            progs.densifyGather->setUniformValue("uPatchRadius", patchRadius);
            progs.densifyGather->setUniformValue("uStride", stride);

            bindTexture2DUnit(gl, 0, buf.prev);
            bindTexture2DUnit(gl, 1, buf.curr);
            bindTexture2DUnit(gl, 2, buf.patchFlowXY);
            gl->glBindImageTexture(0, buf.flowXY, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RG32F);
            dispatch2D(gl, buf.width, buf.height);
            imageBarrier(gl);
        }

        progs.boxSmooth->bind();
        progs.boxSmooth->setUniformValue("uSrcFlow", 0);
        setUniformI2(gl, *progs.boxSmooth, "uSize", buf.width, buf.height);
        for (int s = 0; s < info.smoothingPasses; ++s) {
            setUniformI2(gl, *progs.boxSmooth, "uDir", 1, 0);
            bindTexture2DUnit(gl, 0, buf.flowXY);
            gl->glBindImageTexture(0, buf.smoothTmp, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
            dispatch2D(gl, buf.width, buf.height);
            imageBarrier(gl);

            setUniformI2(gl, *progs.boxSmooth, "uDir", 0, 1);
            bindTexture2DUnit(gl, 0, buf.smoothTmp);
            gl->glBindImageTexture(0, buf.flowXY, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
            dispatch2D(gl, buf.width, buf.height);
            imageBarrier(gl);
        }
    }

    const auto &finest = levels[0];
    const float scaleX = static_cast<float>(frameWidth) / static_cast<float>(finest.width);
    const float scaleY = static_cast<float>(frameHeight) / static_cast<float>(finest.height);
    const float maxShiftX = static_cast<float>(frameWidth) * 0.22f;
    const float maxShiftY = static_cast<float>(frameHeight) * 0.22f;

    progs.packScaledFlow->bind();
    progs.packScaledFlow->setUniformValue("uFinestFlow", 0);
    setUniformI2(gl, *progs.packScaledFlow, "uSize", finest.width, finest.height);
    progs.packScaledFlow->setUniformValue("uScale", scaleX, scaleY);
    progs.packScaledFlow->setUniformValue("uMaxShift", maxShiftX, maxShiftY);
    bindTexture2DUnit(gl, 0, finest.flowXY);
    gl->glBindImageTexture(0, packedFlowTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
    dispatch2D(gl, finest.width, finest.height);
    imageBarrier(gl);
}

} // namespace

GlComputeDeviceInfo probeGlComputeDevice() {
    GlContextLease lease;
    lease.acquire();
    return lease.info;
}

FlowField computeOpticalFlowGl(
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

    GlContextLease lease;
    if (!lease.acquire()) return result;

    GlDisPrograms progs;
    QString err;
    if (!progs.init(err)) return result;

    std::vector<GlLevelTextures> levels;
    if (!allocateGlLevels(lease.gl, baseW, baseH, preset, levels)) {
        progs.reset();
        return result;
    }

    GLuint inPrev = createImmutableTex2D(lease.gl, GL_R32F, frameWidth, frameHeight, GL_LINEAR);
    GLuint inCurr = createImmutableTex2D(lease.gl, GL_R32F, frameWidth, frameHeight, GL_LINEAR);
    GLuint packedFlow = createImmutableTex2D(lease.gl, GL_RG32F, baseW, baseH, GL_LINEAR);

    lease.gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    lease.gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    lease.gl->glBindTexture(GL_TEXTURE_2D, inPrev);
    lease.gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frameWidth, frameHeight, GL_RED, GL_FLOAT, prevGray);
    lease.gl->glBindTexture(GL_TEXTURE_2D, inCurr);
    lease.gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frameWidth, frameHeight, GL_RED, GL_FLOAT, currGray);

    std::unique_ptr<QOpenGLShaderProgram> copyGray;
    static constexpr const char *kDownsampleCopyFloat = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uSrc;
layout(r32f, binding = 0) writeonly uniform image2D uDst;
uniform ivec2 uDstSize;
void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uDstSize.x || y >= uDstSize.y) return;
    vec2 uv = (vec2(x, y) + 0.5) / vec2(uDstSize);
    imageStore(uDst, ivec2(x, y), vec4(texture(uSrc, uv).r, 0.0, 0.0, 1.0));
}
)glsl";
    static constexpr const char *kDumpFlowSsbo = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D uFlow;
layout(std430, binding = 0) writeonly buffer OutBuf { vec2 flows[]; };
uniform ivec2 uSize;
void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= uSize.x || y >= uSize.y) return;
    flows[y * uSize.x + x] = texelFetch(uFlow, ivec2(x, y), 0).rg;
}
)glsl";

    std::unique_ptr<QOpenGLShaderProgram> dumpFlow;
    if (compileComputeProgram(copyGray, kDownsampleCopyFloat, "copyGray", err) &&
        compileComputeProgram(dumpFlow, kDumpFlowSsbo, "dumpFlow", err)) {
        copyGray->bind();
        copyGray->setUniformValue("uSrc", 0);
        setUniformI2(lease.gl, *copyGray, "uDstSize", baseW, baseH);
        bindTexture2DUnit(lease.gl, 0, inPrev);
        lease.gl->glBindImageTexture(0, levels[0].prev, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
        dispatch2D(lease.gl, baseW, baseH);
        bindTexture2DUnit(lease.gl, 0, inCurr);
        lease.gl->glBindImageTexture(0, levels[0].curr, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
        dispatch2D(lease.gl, baseW, baseH);
        imageBarrier(lease.gl);

        runDisPyramidGl(lease.gl, progs, levels, packedFlow, frameWidth, frameHeight, preset);

        GLuint ssbo = 0;
        const size_t bytes = result.data.size() * sizeof(float);
        lease.gl->glGenBuffers(1, &ssbo);
        lease.gl->glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
        lease.gl->glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr, GL_DYNAMIC_READ);
        lease.gl->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo);

        dumpFlow->bind();
        dumpFlow->setUniformValue("uFlow", 0);
        setUniformI2(lease.gl, *dumpFlow, "uSize", baseW, baseH);
        bindTexture2DUnit(lease.gl, 0, packedFlow);
        dispatch2D(lease.gl, baseW, baseH);
        lease.gl->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

        if (const auto *mapped = lease.gl->glMapBufferRange(
                GL_SHADER_STORAGE_BUFFER, 0, static_cast<GLsizeiptr>(bytes), GL_MAP_READ_BIT)) {
            std::memcpy(result.data.data(), mapped, bytes);
            lease.gl->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        }
        lease.gl->glDeleteBuffers(1, &ssbo);
    }

    GLuint tids[] = {inPrev, inCurr, packedFlow};
    lease.gl->glDeleteTextures(3, tids);
    freeGlLevels(lease.gl, levels);
    progs.reset();
    copyGray.reset();
    dumpFlow.reset();
    return result;
}

struct GlComputeRenderEngine::Impl {
    int workW = 0;
    int workH = 0;
    int chromaW = 0;
    int chromaH = 0;
    int targetW = 0;
    int targetH = 0;
    int targetChromaW = 0;
    int targetChromaH = 0;
    int strideWords = 0;
    int uvWordOffset = 0;
    size_t outSsboBytes = 0;

    int rotNorm = 0;
    bool useBt709 = true;
    SmoothnessPreset preset = SmoothnessPreset::Balanced;
    bool initialized = false;
    QString lastError;

    GlContextLease lease;
    GlDisPrograms disProgs;
    std::unique_ptr<QOpenGLShaderProgram> resampleYuv420Prog;
    std::unique_ptr<QOpenGLShaderProgram> resampleNv12Prog;
    std::unique_ptr<QOpenGLShaderProgram> extractBaseGrayProg;
    std::unique_ptr<QOpenGLShaderProgram> warpToNv12Prog;

    GLuint texY[2] = {0, 0};
    GLuint texU[2] = {0, 0};
    GLuint texV[2] = {0, 0};
    int prevSlot = 0;
    int currSlot = 0;

    GLuint stageTexY = 0;
    GLuint stageTexU = 0;
    GLuint stageTexV = 0;
    GLuint stageTexUV = 0;
    int stageW = 0;
    int stageH = 0;
    bool stageHasSemiPlanar = false;
    std::vector<uint8_t> compactRowTmp;

    int baseW = 0;
    int baseH = 0;
    std::vector<GlLevelTextures> levels;
    GLuint packedFlowTex = 0;
    GLuint outNv12Ssbo = 0;

    bool ensureCurrent() {
        return lease.ctx && lease.surf && lease.ctx->makeCurrent(lease.surf.get());
    }

    bool ensureStaging(int srcW, int srcH, bool semiPlanarNv12) {
        auto *gl = lease.gl;
        if (stageW == srcW && stageH == srcH && (!semiPlanarNv12 || stageHasSemiPlanar) &&
            stageTexY != 0 && (semiPlanarNv12 ? stageTexUV != 0 : stageTexU != 0)) {
            return true;
        }
        GLuint delTids[] = {stageTexY, stageTexU, stageTexV, stageTexUV};
        gl->glDeleteTextures(4, delTids);
        stageTexY = stageTexU = stageTexV = stageTexUV = 0;

        const int srcCW = std::max(1, srcW / 2);
        const int srcCH = std::max(1, srcH / 2);
        stageTexY = createImmutableTex2D(gl, GL_R8, srcW, srcH, GL_LINEAR);
        if (semiPlanarNv12) {
            stageTexUV = createImmutableTex2D(gl, GL_RG8, srcCW, srcCH, GL_LINEAR);
        } else {
            stageTexU = createImmutableTex2D(gl, GL_R8, srcCW, srcCH, GL_LINEAR);
            stageTexV = createImmutableTex2D(gl, GL_R8, srcCW, srcCH, GL_LINEAR);
        }
        stageW = srcW;
        stageH = srcH;
        stageHasSemiPlanar = semiPlanarNv12;
        return stageTexY != 0;
    }

    void uploadTexR8(GLuint tex, const uint8_t *ptr, int stride, int w, int h) {
        auto *gl = lease.gl;
        gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, stride == w ? 0 : stride);
        gl->glBindTexture(GL_TEXTURE_2D, tex);
        gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, GL_UNSIGNED_BYTE, ptr);
        gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }

    void uploadTexRG8(GLuint tex, const uint8_t *ptr, int byteStride, int cw, int ch) {
        auto *gl = lease.gl;
        gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if ((byteStride & 1) == 0) {
            const int rowTexels = (byteStride == cw * 2) ? 0 : (byteStride / 2);
            gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, rowTexels);
            gl->glBindTexture(GL_TEXTURE_2D, tex);
            gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cw, ch, GL_RG, GL_UNSIGNED_BYTE, ptr);
            gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        } else {
            compactRowTmp.resize(static_cast<size_t>(cw * 2) * ch);
            for (int r = 0; r < ch; ++r) {
                std::memcpy(compactRowTmp.data() + static_cast<size_t>(r) * cw * 2,
                            ptr + static_cast<size_t>(r) * byteStride,
                            static_cast<size_t>(cw * 2));
            }
            gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            gl->glBindTexture(GL_TEXTURE_2D, tex);
            gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cw, ch, GL_RG, GL_UNSIGNED_BYTE, compactRowTmp.data());
        }
    }

    void buildCurrBaseGrayAndOptionalFlow(int slot, bool computeFlow) {
        auto *gl = lease.gl;
        extractBaseGrayProg->bind();
        extractBaseGrayProg->setUniformValue("uSrcY", 0);
        setUniformI2(gl, *extractBaseGrayProg, "uDstSize", baseW, baseH);
        bindTexture2DUnit(gl, 0, texY[slot]);
        gl->glBindImageTexture(0, levels[0].curr, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
        dispatch2D(gl, baseW, baseH);
        imageBarrier(gl);

        if (computeFlow) {
            runDisPyramidGl(gl, disProgs, levels, packedFlowTex, workW, workH, preset);
        } else {
            disProgs.zeroFlow->bind();
            setUniformI2(gl, *disProgs.zeroFlow, "uSize", baseW, baseH);
            gl->glBindImageTexture(0, packedFlowTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
            dispatch2D(gl, baseW, baseH);
            imageBarrier(gl);
        }
    }

    const uint8_t *dispatchAndMapWarpNv12(float t) {
        auto *gl = lease.gl;
        gl->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, outNv12Ssbo);
        warpToNv12Prog->bind();
        warpToNv12Prog->setUniformValue("uPrevY", 0);
        warpToNv12Prog->setUniformValue("uPrevU", 1);
        warpToNv12Prog->setUniformValue("uPrevV", 2);
        warpToNv12Prog->setUniformValue("uCurrY", 3);
        warpToNv12Prog->setUniformValue("uCurrU", 4);
        warpToNv12Prog->setUniformValue("uCurrV", 5);
        warpToNv12Prog->setUniformValue("uFlowXY", 6);
        setUniformI2(gl, *warpToNv12Prog, "uWorkSize", workW, workH);
        setUniformI2(gl, *warpToNv12Prog, "uTargetSize", targetW, targetH);
        warpToNv12Prog->setUniformValue("uStrideWords", strideWords);
        warpToNv12Prog->setUniformValue("uUvWordOffset", uvWordOffset);
        warpToNv12Prog->setUniformValue("uRotNorm", rotNorm);
        warpToNv12Prog->setUniformValue("uUseBt709", useBt709 ? 1 : 0);
        warpToNv12Prog->setUniformValue("uT", t);

        bindTexture2DUnit(gl, 0, texY[prevSlot]);
        bindTexture2DUnit(gl, 1, texU[prevSlot]);
        bindTexture2DUnit(gl, 2, texV[prevSlot]);
        bindTexture2DUnit(gl, 3, texY[currSlot]);
        bindTexture2DUnit(gl, 4, texU[currSlot]);
        bindTexture2DUnit(gl, 5, texV[currSlot]);
        bindTexture2DUnit(gl, 6, packedFlowTex);

        dispatch2D(gl, strideWords, targetChromaH);
        gl->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

        gl->glBindBuffer(GL_SHADER_STORAGE_BUFFER, outNv12Ssbo);
        const auto *mapped = static_cast<const uint8_t *>(gl->glMapBufferRange(
            GL_SHADER_STORAGE_BUFFER, 0, static_cast<GLsizeiptr>(outSsboBytes), GL_MAP_READ_BIT));
        if (!mapped) {
            lastError = QStringLiteral("OpenGL Compute output buffer map failed.");
        }
        return mapped;
    }

    ~Impl() {
        if (lease.ctx && lease.surf && lease.ctx->makeCurrent(lease.surf.get())) {
            auto *gl = lease.gl;
            if (gl) {
                GLuint del1[] = {texY[0], texY[1], texU[0], texU[1], texV[0], texV[1],
                                 stageTexY, stageTexU, stageTexV, stageTexUV, packedFlowTex};
                gl->glDeleteTextures(11, del1);
                if (outNv12Ssbo) gl->glDeleteBuffers(1, &outNv12Ssbo);
                freeGlLevels(gl, levels);
            }
            resampleYuv420Prog.reset();
            resampleNv12Prog.reset();
            extractBaseGrayProg.reset();
            warpToNv12Prog.reset();
            disProgs.reset();
        }
        lease.release();
    }
};

GlComputeRenderEngine::GlComputeRenderEngine(
    int workWidth,
    int workHeight,
    int targetWidth,
    int targetHeight,
    int rotationDegrees,
    bool useBt709,
    SmoothnessPreset preset,
    bool allowSoftwareGl)
    : m_impl(std::make_unique<Impl>()) {
    m_impl->workW = workWidth;
    m_impl->workH = workHeight;
    m_impl->chromaW = std::max(1, workWidth / 2);
    m_impl->chromaH = std::max(1, workHeight / 2);
    m_impl->targetW = targetWidth;
    m_impl->targetH = targetHeight;
    m_impl->targetChromaW = std::max(1, targetWidth / 2);
    m_impl->targetChromaH = std::max(1, targetHeight / 2);
    m_impl->strideWords = std::max(1, (targetWidth + 3) / 4);
    m_impl->uvWordOffset = m_impl->strideWords * targetHeight;
    m_impl->outSsboBytes = static_cast<size_t>(m_impl->strideWords) *
                           static_cast<size_t>(targetHeight + m_impl->targetChromaH) * sizeof(uint32_t);

    m_impl->rotNorm = ((rotationDegrees % 360) + 360) % 360;
    m_impl->useBt709 = useBt709;
    m_impl->preset = preset;

    if (!m_impl->lease.acquire()) {
        m_impl->lastError = m_impl->lease.error;
        return;
    }
    if (!allowSoftwareGl && !m_impl->lease.info.isHardwareGpu) {
        m_impl->lastError = QStringLiteral("OpenGL renderer '%1' is software emulation.")
                                .arg(m_impl->lease.info.renderer);
        return;
    }

    auto *gl = m_impl->lease.gl;
    if (!m_impl->disProgs.init(m_impl->lastError) ||
        !compileComputeProgram(m_impl->resampleYuv420Prog, kResampleYuv420Shader, "resampleYuv420", m_impl->lastError) ||
        !compileComputeProgram(m_impl->resampleNv12Prog, kResampleNv12Shader, "resampleNv12", m_impl->lastError) ||
        !compileComputeProgram(m_impl->extractBaseGrayProg, kExtractBaseGrayShader, "extractBaseGray", m_impl->lastError) ||
        !compileComputeProgram(m_impl->warpToNv12Prog, kWarpToNv12FusedShader, "warpToNv12Fused", m_impl->lastError)) {
        return;
    }

    auto [bw, bh] = computeFlowBaseDimensions(workWidth, workHeight, preset);
    m_impl->baseW = bw;
    m_impl->baseH = bh;

    if (!allocateGlLevels(gl, bw, bh, preset, m_impl->levels)) {
        m_impl->lastError = QStringLiteral("Failed to allocate OpenGL Compute pyramid textures.");
        return;
    }

    for (int s = 0; s < 2; ++s) {
        m_impl->texY[s] = createImmutableTex2D(gl, GL_R8, workWidth, workHeight, GL_LINEAR);
        m_impl->texU[s] = createImmutableTex2D(gl, GL_R8, m_impl->chromaW, m_impl->chromaH, GL_LINEAR);
        m_impl->texV[s] = createImmutableTex2D(gl, GL_R8, m_impl->chromaW, m_impl->chromaH, GL_LINEAR);
        if (!m_impl->texY[s] || !m_impl->texU[s] || !m_impl->texV[s]) {
            m_impl->lastError = QStringLiteral("Failed to allocate OpenGL Compute frame textures.");
            return;
        }
    }

    m_impl->packedFlowTex = createImmutableTex2D(gl, GL_RG32F, bw, bh, GL_LINEAR);
    if (!m_impl->packedFlowTex) {
        m_impl->lastError = QStringLiteral("Failed to allocate OpenGL flow field texture.");
        return;
    }

    gl->glGenBuffers(1, &m_impl->outNv12Ssbo);
    gl->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_impl->outNv12Ssbo);
    gl->glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(m_impl->outSsboBytes), nullptr, GL_DYNAMIC_READ);
    gl->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    m_impl->initialized = true;
}

GlComputeRenderEngine::~GlComputeRenderEngine() = default;

bool GlComputeRenderEngine::isInitialized() const {
    return m_impl && m_impl->initialized;
}

QString GlComputeRenderEngine::backendDisplayName() const {
    if (m_impl && !m_impl->lease.info.renderer.isEmpty()) {
        return QStringLiteral("OpenGL Compute (%1)").arg(m_impl->lease.info.renderer);
    }
    return QStringLiteral("OpenGL Compute GPU");
}

int GlComputeRenderEngine::baseFlowWidth() const {
    return m_impl ? m_impl->baseW : 0;
}

int GlComputeRenderEngine::baseFlowHeight() const {
    return m_impl ? m_impl->baseH : 0;
}

QString GlComputeRenderEngine::lastError() const {
    return m_impl ? m_impl->lastError : QString();
}

bool GlComputeRenderEngine::uploadFirstFrameFromHostYuv420P(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uPtr, int uStride,
    const uint8_t *vPtr, int vStride,
    int srcW, int srcH) {
    if (!isInitialized() || !m_impl->ensureCurrent()) return false;
    m_impl->prevSlot = 0;
    m_impl->currSlot = 0;

    auto *gl = m_impl->lease.gl;
    const int srcCW = std::max(1, srcW / 2);
    const int srcCH = std::max(1, srcH / 2);

    if (srcW == m_impl->workW && srcH == m_impl->workH) {
        m_impl->uploadTexR8(m_impl->texY[0], yPtr, yStride, srcW, srcH);
        m_impl->uploadTexR8(m_impl->texU[0], uPtr, uStride, srcCW, srcCH);
        m_impl->uploadTexR8(m_impl->texV[0], vPtr, vStride, srcCW, srcCH);
    } else {
        if (!m_impl->ensureStaging(srcW, srcH, false)) return false;
        m_impl->uploadTexR8(m_impl->stageTexY, yPtr, yStride, srcW, srcH);
        m_impl->uploadTexR8(m_impl->stageTexU, uPtr, uStride, srcCW, srcCH);
        m_impl->uploadTexR8(m_impl->stageTexV, vPtr, vStride, srcCW, srcCH);

        m_impl->resampleYuv420Prog->bind();
        m_impl->resampleYuv420Prog->setUniformValue("uSrcY", 0);
        m_impl->resampleYuv420Prog->setUniformValue("uSrcU", 1);
        m_impl->resampleYuv420Prog->setUniformValue("uSrcV", 2);
        setUniformI2(gl, *m_impl->resampleYuv420Prog, "uDstSize", m_impl->workW, m_impl->workH);
        setUniformI2(gl, *m_impl->resampleYuv420Prog, "uDstChromaSize", m_impl->chromaW, m_impl->chromaH);

        bindTexture2DUnit(gl, 0, m_impl->stageTexY);
        bindTexture2DUnit(gl, 1, m_impl->stageTexU);
        bindTexture2DUnit(gl, 2, m_impl->stageTexV);
        gl->glBindImageTexture(0, m_impl->texY[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
        gl->glBindImageTexture(1, m_impl->texU[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
        gl->glBindImageTexture(2, m_impl->texV[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
        dispatch2D(gl, m_impl->workW, m_impl->workH);
        imageBarrier(gl);
    }

    m_impl->buildCurrBaseGrayAndOptionalFlow(0, false);
    return true;
}

bool GlComputeRenderEngine::advanceAndUploadFromHostYuv420P(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uPtr, int uStride,
    const uint8_t *vPtr, int vStride,
    int srcW, int srcH,
    bool computeFlow) {
    if (!isInitialized() || !m_impl->ensureCurrent()) return false;
    if (m_impl->prevSlot == m_impl->currSlot) {
        m_impl->prevSlot = 0;
        m_impl->currSlot = 1;
    } else {
        std::swap(m_impl->prevSlot, m_impl->currSlot);
    }
    std::swap(m_impl->levels[0].prev, m_impl->levels[0].curr);

    const int cs = m_impl->currSlot;
    auto *gl = m_impl->lease.gl;
    const int srcCW = std::max(1, srcW / 2);
    const int srcCH = std::max(1, srcH / 2);

    if (srcW == m_impl->workW && srcH == m_impl->workH) {
        m_impl->uploadTexR8(m_impl->texY[cs], yPtr, yStride, srcW, srcH);
        m_impl->uploadTexR8(m_impl->texU[cs], uPtr, uStride, srcCW, srcCH);
        m_impl->uploadTexR8(m_impl->texV[cs], vPtr, vStride, srcCW, srcCH);
    } else {
        if (!m_impl->ensureStaging(srcW, srcH, false)) return false;
        m_impl->uploadTexR8(m_impl->stageTexY, yPtr, yStride, srcW, srcH);
        m_impl->uploadTexR8(m_impl->stageTexU, uPtr, uStride, srcCW, srcCH);
        m_impl->uploadTexR8(m_impl->stageTexV, vPtr, vStride, srcCW, srcCH);

        m_impl->resampleYuv420Prog->bind();
        m_impl->resampleYuv420Prog->setUniformValue("uSrcY", 0);
        m_impl->resampleYuv420Prog->setUniformValue("uSrcU", 1);
        m_impl->resampleYuv420Prog->setUniformValue("uSrcV", 2);
        setUniformI2(gl, *m_impl->resampleYuv420Prog, "uDstSize", m_impl->workW, m_impl->workH);
        setUniformI2(gl, *m_impl->resampleYuv420Prog, "uDstChromaSize", m_impl->chromaW, m_impl->chromaH);

        bindTexture2DUnit(gl, 0, m_impl->stageTexY);
        bindTexture2DUnit(gl, 1, m_impl->stageTexU);
        bindTexture2DUnit(gl, 2, m_impl->stageTexV);
        gl->glBindImageTexture(0, m_impl->texY[cs], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
        gl->glBindImageTexture(1, m_impl->texU[cs], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
        gl->glBindImageTexture(2, m_impl->texV[cs], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
        dispatch2D(gl, m_impl->workW, m_impl->workH);
        imageBarrier(gl);
    }

    m_impl->buildCurrBaseGrayAndOptionalFlow(cs, computeFlow);
    return true;
}

bool GlComputeRenderEngine::uploadFirstFrameFromHostNv12(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uvPtr, int uvStride,
    int srcW, int srcH) {
    if (!isInitialized() || !m_impl->ensureCurrent()) return false;
    if (!m_impl->ensureStaging(srcW, srcH, true)) return false;

    m_impl->prevSlot = 0;
    m_impl->currSlot = 0;
    auto *gl = m_impl->lease.gl;
    const int srcCW = std::max(1, srcW / 2);
    const int srcCH = std::max(1, srcH / 2);

    m_impl->uploadTexR8(m_impl->stageTexY, yPtr, yStride, srcW, srcH);
    m_impl->uploadTexRG8(m_impl->stageTexUV, uvPtr, uvStride, srcCW, srcCH);

    m_impl->resampleNv12Prog->bind();
    m_impl->resampleNv12Prog->setUniformValue("uSrcY", 0);
    m_impl->resampleNv12Prog->setUniformValue("uSrcUV", 1);
    setUniformI2(gl, *m_impl->resampleNv12Prog, "uDstSize", m_impl->workW, m_impl->workH);
    setUniformI2(gl, *m_impl->resampleNv12Prog, "uDstChromaSize", m_impl->chromaW, m_impl->chromaH);

    bindTexture2DUnit(gl, 0, m_impl->stageTexY);
    bindTexture2DUnit(gl, 1, m_impl->stageTexUV);
    gl->glBindImageTexture(0, m_impl->texY[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
    gl->glBindImageTexture(1, m_impl->texU[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
    gl->glBindImageTexture(2, m_impl->texV[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
    dispatch2D(gl, m_impl->workW, m_impl->workH);
    imageBarrier(gl);

    m_impl->buildCurrBaseGrayAndOptionalFlow(0, false);
    return true;
}

bool GlComputeRenderEngine::advanceAndUploadFromHostNv12(
    const uint8_t *yPtr, int yStride,
    const uint8_t *uvPtr, int uvStride,
    int srcW, int srcH,
    bool computeFlow) {
    if (!isInitialized() || !m_impl->ensureCurrent()) return false;
    if (!m_impl->ensureStaging(srcW, srcH, true)) return false;

    if (m_impl->prevSlot == m_impl->currSlot) {
        m_impl->prevSlot = 0;
        m_impl->currSlot = 1;
    } else {
        std::swap(m_impl->prevSlot, m_impl->currSlot);
    }
    std::swap(m_impl->levels[0].prev, m_impl->levels[0].curr);

    const int cs = m_impl->currSlot;
    auto *gl = m_impl->lease.gl;
    const int srcCW = std::max(1, srcW / 2);
    const int srcCH = std::max(1, srcH / 2);

    m_impl->uploadTexR8(m_impl->stageTexY, yPtr, yStride, srcW, srcH);
    m_impl->uploadTexRG8(m_impl->stageTexUV, uvPtr, uvStride, srcCW, srcCH);

    m_impl->resampleNv12Prog->bind();
    m_impl->resampleNv12Prog->setUniformValue("uSrcY", 0);
    m_impl->resampleNv12Prog->setUniformValue("uSrcUV", 1);
    setUniformI2(gl, *m_impl->resampleNv12Prog, "uDstSize", m_impl->workW, m_impl->workH);
    setUniformI2(gl, *m_impl->resampleNv12Prog, "uDstChromaSize", m_impl->chromaW, m_impl->chromaH);

    bindTexture2DUnit(gl, 0, m_impl->stageTexY);
    bindTexture2DUnit(gl, 1, m_impl->stageTexUV);
    gl->glBindImageTexture(0, m_impl->texY[cs], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
    gl->glBindImageTexture(1, m_impl->texU[cs], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
    gl->glBindImageTexture(2, m_impl->texV[cs], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
    dispatch2D(gl, m_impl->workW, m_impl->workH);
    imageBarrier(gl);

    m_impl->buildCurrBaseGrayAndOptionalFlow(cs, computeFlow);
    return true;
}

bool GlComputeRenderEngine::warpFrameToHostNv12(
    float t,
    uint8_t *dstY, int dstYStride,
    uint8_t *dstUV, int dstUVStride) {
    if (!isInitialized() || !m_impl->ensureCurrent()) return false;
    const uint8_t *mapped = m_impl->dispatchAndMapWarpNv12(t);
    if (!mapped) return false;

    const int tw = m_impl->targetW;
    const int th = m_impl->targetH;
    const int tch = m_impl->targetChromaH;
    const int ssboStride = m_impl->strideWords * 4;
    const uint8_t *srcY = mapped;
    const uint8_t *srcUV = mapped + static_cast<size_t>(m_impl->uvWordOffset) * 4;

    if (dstYStride == ssboStride) {
        std::memcpy(dstY, srcY, static_cast<size_t>(ssboStride) * th);
    } else {
        for (int y = 0; y < th; ++y) {
            std::memcpy(dstY + static_cast<size_t>(y) * dstYStride,
                        srcY + static_cast<size_t>(y) * ssboStride,
                        static_cast<size_t>(tw));
        }
    }
    if (dstUVStride == ssboStride) {
        std::memcpy(dstUV, srcUV, static_cast<size_t>(ssboStride) * tch);
    } else {
        for (int cy = 0; cy < tch; ++cy) {
            std::memcpy(dstUV + static_cast<size_t>(cy) * dstUVStride,
                        srcUV + static_cast<size_t>(cy) * ssboStride,
                        static_cast<size_t>(tw));
        }
    }

    m_impl->lease.gl->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    return true;
}

bool GlComputeRenderEngine::warpFrameToHostYuv420P(
    float t,
    uint8_t *dstY, int dstYStride,
    uint8_t *dstU, int dstUStride,
    uint8_t *dstV, int dstVStride) {
    if (!isInitialized() || !m_impl->ensureCurrent()) return false;
    const uint8_t *mapped = m_impl->dispatchAndMapWarpNv12(t);
    if (!mapped) return false;

    const int tw = m_impl->targetW;
    const int th = m_impl->targetH;
    const int tcw = m_impl->targetChromaW;
    const int tch = m_impl->targetChromaH;
    const int ssboStride = m_impl->strideWords * 4;
    const uint8_t *srcY = mapped;
    const uint8_t *srcUV = mapped + static_cast<size_t>(m_impl->uvWordOffset) * 4;

    if (dstYStride == ssboStride) {
        std::memcpy(dstY, srcY, static_cast<size_t>(ssboStride) * th);
    } else {
        for (int y = 0; y < th; ++y) {
            std::memcpy(dstY + static_cast<size_t>(y) * dstYStride,
                        srcY + static_cast<size_t>(y) * ssboStride,
                        static_cast<size_t>(tw));
        }
    }

    for (int cy = 0; cy < tch; ++cy) {
        const uint8_t *uvRow = srcUV + static_cast<size_t>(cy) * ssboStride;
        uint8_t *uRow = dstU + static_cast<size_t>(cy) * dstUStride;
        uint8_t *vRow = dstV + static_cast<size_t>(cy) * dstVStride;
        for (int cx = 0; cx < tcw; ++cx) {
            uRow[cx] = uvRow[cx * 2];
            vRow[cx] = uvRow[cx * 2 + 1];
        }
    }

    m_impl->lease.gl->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    return true;
}

} // namespace purrmo
