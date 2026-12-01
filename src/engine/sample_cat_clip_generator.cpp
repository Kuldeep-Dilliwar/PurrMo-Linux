#include "sample_cat_clip_generator.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <cmath>

namespace purrmo {

namespace {

constexpr double kPi = 3.14159265358979323846;

void drawKittenScene(QPainter &p, float w, float h, float progress, const QLinearGradient &bgGrad) {
    p.fillRect(QRectF(0, 0, w, h), bgGrad);

    // Soft floating cream clouds
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 170));
    const float cloudOffset = progress * 90.0f;
    p.drawEllipse(QPointF(90.0f + cloudOffset, 120.0f), 44.0, 44.0);
    p.drawEllipse(QPointF(135.0f + cloudOffset, 115.0f), 36.0, 36.0);
    p.drawEllipse(QPointF(360.0f - cloudOffset * 0.7f, 175.0f), 52.0, 52.0);
    p.drawEllipse(QPointF(315.0f - cloudOffset * 0.7f, 180.0f), 38.0, 38.0);

    // Drifting sakura petals
    p.setBrush(QColor("#F08BB2"));
    for (int i = 0; i < 7; ++i) {
        const float angle = progress * 2.0f * static_cast<float>(kPi) + i * 1.1f;
        const float px = std::fmod(i * 78.0f + progress * 220.0f, w + 60.0f) - 30.0f;
        const float py = std::fmod(i * 95.0f + progress * 340.0f + std::sin(angle) * 24.0f + (h + 60.0f), h + 60.0f) - 30.0f;
        p.save();
        p.translate(px, py);
        p.rotate(std::fmod(progress * 360.0f + i * 50.0f, 360.0f));
        p.drawEllipse(QRectF(-10.0, -5.0, 20.0, 10.0));
        p.restore();
    }

    // Bouncing strawberry yarn ball
    const float ballX = w * 0.18f + w * 0.64f * progress;
    const float bounce = std::abs(std::sin(progress * static_cast<float>(kPi) * 2.0f));
    const float ballY = h * 0.72f - bounce * 220.0f;
    const float ballRadius = 34.0f;

    p.setBrush(QColor("#D84B7E"));
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(ballX, ballY), ballRadius, ballRadius);

    p.save();
    p.translate(ballX, ballY);
    p.rotate(progress * 540.0f);
    QPen yarnLinePen(QColor("#FFD8E6"), 4.0);
    yarnLinePen.setCapStyle(Qt::RoundCap);
    p.setPen(yarnLinePen);
    p.setBrush(Qt::NoBrush);
    p.drawArc(QRectF(-24.0, -24.0, 48.0, 48.0), -15 * 16, -140 * 16);
    p.drawArc(QRectF(-16.0, -16.0, 32.0, 32.0), -195 * 16, -145 * 16);
    p.restore();

    // Playful cream kitten leaping across the frame in an arc
    const float catX = w * 0.15f + w * 0.70f * progress;
    const float leapArc = std::sin(progress * static_cast<float>(kPi));
    const float catY = h * 0.68f - leapArc * 190.0f;
    const float tilt = -18.0f + 36.0f * progress;

    p.save();
    p.translate(catX, catY);
    p.rotate(tilt);

    const QColor bodyColor("#FFFDFD");
    const QPen outlinePen(QColor("#8E4662"), 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const QColor earInnerColor("#F9B7CD");
    const QColor blushColor(244, 143, 177, 140);
    const QColor eyeColor("#361F2A");
    const QColor ribbonColor("#D84B7E");

    // Swishing tail
    QPainterPath tailPath;
    const float wag = std::cos(progress * static_cast<float>(kPi) * 4.0f) * 18.0f;
    tailPath.moveTo(-48.0, 14.0);
    tailPath.quadTo(-92.0, -20.0 + wag, -78.0, -56.0 + wag);
    QPen tailPen(bodyColor, 14.0, Qt::SolidLine, Qt::RoundCap);
    p.setPen(tailPen);
    p.setBrush(Qt::NoBrush);
    p.drawPath(tailPath);

    // Chubby oval body
    p.setBrush(bodyColor);
    p.setPen(outlinePen);
    p.drawEllipse(QRectF(-58.0, -20.0, 102.0, 64.0));

    // Head & ears
    const float hx = 44.0f;
    const float hy = -28.0f;

    QPainterPath leftEar;
    leftEar.moveTo(hx - 28.0, hy - 18.0);
    leftEar.lineTo(hx - 22.0, hy - 54.0);
    leftEar.lineTo(hx + 2.0, hy - 28.0);
    leftEar.closeSubpath();

    QPainterPath rightEar;
    rightEar.moveTo(hx + 6.0, hy - 28.0);
    rightEar.lineTo(hx + 30.0, hy - 54.0);
    rightEar.lineTo(hx + 34.0, hy - 16.0);
    rightEar.closeSubpath();

    p.drawPath(leftEar);
    p.drawPath(rightEar);

    p.setPen(Qt::NoPen);
    p.setBrush(earInnerColor);
    p.drawEllipse(QPointF(hx - 14.0, hy - 32.0), 7.0, 7.0);
    p.drawEllipse(QPointF(hx + 20.0, hy - 32.0), 7.0, 7.0);

    p.setBrush(bodyColor);
    p.setPen(outlinePen);
    p.drawEllipse(QPointF(hx + 4.0, hy), 36.0, 36.0);

    // Cute eyes, blush & ribbon bow
    p.setPen(Qt::NoPen);
    p.setBrush(eyeColor);
    p.drawEllipse(QPointF(hx - 9.0, hy - 2.0), 5.0, 5.0);
    p.drawEllipse(QPointF(hx + 18.0, hy - 2.0), 5.0, 5.0);

    p.setBrush(blushColor);
    p.drawEllipse(QPointF(hx - 16.0, hy + 8.0), 7.0, 7.0);
    p.drawEllipse(QPointF(hx + 24.0, hy + 8.0), 7.0, 7.0);

    // Ribbon bow on ear
    p.setBrush(ribbonColor);
    p.drawEllipse(QRectF(hx - 30.0, hy - 44.0, 18.0, 14.0));
    p.drawEllipse(QRectF(hx - 14.0, hy - 42.0, 18.0, 14.0));
    p.setBrush(earInnerColor);
    p.drawEllipse(QPointF(hx - 13.0, hy - 36.0), 5.0, 5.0);

    p.restore();

    // Ground meadow stripe
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#F7C0D3"));
    p.drawRoundedRect(QRectF(-20.0, h * 0.80f, w + 40.0, h * 0.25f + 20.0), 60.0, 60.0);
}

} // namespace

QString SampleCatClipGenerator::getOrCreateSampleClip(const QString &cacheDir) {
    QDir dir(cacheDir);
    if (!dir.exists()) dir.mkpath(QStringLiteral("."));

    const QString samplePath = dir.filePath(QStringLiteral("purrmo_sample_kitten_leap.mp4"));
    QFileInfo fi(samplePath);
    if (fi.exists() && fi.size() > 16'000) {
        return samplePath;
    }
    if (fi.exists()) {
        QFile::remove(samplePath);
    }

    constexpr int width = 480;
    constexpr int height = 640;
    constexpr int fps = 30;
    constexpr int totalFrames = 60;
    constexpr int bitRate = 2'400'000;

    AVFormatContext *fmtCtx = nullptr;
    if (avformat_alloc_output_context2(&fmtCtx, nullptr, "mp4", samplePath.toUtf8().constData()) < 0 || !fmtCtx) {
        return {};
    }

    const AVCodec *codec = avcodec_find_encoder_by_name("h264_nvenc");
    bool usingNvenc = true;
    if (!codec) {
        codec = avcodec_find_encoder_by_name("libx264");
        usingNvenc = false;
    }
    if (!codec) {
        codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        usingNvenc = false;
    }
    if (!codec) {
        avformat_free_context(fmtCtx);
        return {};
    }

    AVStream *stream = avformat_new_stream(fmtCtx, nullptr);
    AVCodecContext *encCtx = avcodec_alloc_context3(codec);
    if (!stream || !encCtx) {
        avcodec_free_context(&encCtx);
        avformat_free_context(fmtCtx);
        return {};
    }

    auto configureEnc = [&](const AVCodec *c, bool nvenc) -> bool {
        encCtx->codec_id = c->id;
        encCtx->width = width;
        encCtx->height = height;
        encCtx->time_base = AVRational{1, fps};
        encCtx->framerate = AVRational{fps, 1};
        encCtx->pix_fmt = AV_PIX_FMT_YUV420P;
        encCtx->bit_rate = bitRate;
        encCtx->gop_size = fps;
        encCtx->max_b_frames = 0;
        if (fmtCtx->oformat->flags & AVFMT_GLOBALHEADER) {
            encCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        if (nvenc) {
            av_opt_set(encCtx->priv_data, "preset", "p4", 0);
            av_opt_set(encCtx->priv_data, "profile", "high", 0);
        } else {
            av_opt_set(encCtx->priv_data, "preset", "fast", 0);
            av_opt_set(encCtx->priv_data, "profile", "high", 0);
        }
        return avcodec_open2(encCtx, c, nullptr) >= 0;
    };

    if (!configureEnc(codec, usingNvenc)) {
        avcodec_free_context(&encCtx);
        const AVCodec *swCodec = avcodec_find_encoder_by_name("libx264");
        if (!swCodec) swCodec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!swCodec) {
            avformat_free_context(fmtCtx);
            return {};
        }
        encCtx = avcodec_alloc_context3(swCodec);
        if (!encCtx || !configureEnc(swCodec, false)) {
            avcodec_free_context(&encCtx);
            avformat_free_context(fmtCtx);
            return {};
        }
    }

    if (avcodec_parameters_from_context(stream->codecpar, encCtx) < 0) {
        avcodec_free_context(&encCtx);
        avformat_free_context(fmtCtx);
        return {};
    }
    stream->time_base = encCtx->time_base;

    if (!(fmtCtx->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&fmtCtx->pb, samplePath.toUtf8().constData(), AVIO_FLAG_WRITE) < 0) {
            avcodec_free_context(&encCtx);
            avformat_free_context(fmtCtx);
            return {};
        }
    }

    if (avformat_write_header(fmtCtx, nullptr) < 0) {
        avio_closep(&fmtCtx->pb);
        avcodec_free_context(&encCtx);
        avformat_free_context(fmtCtx);
        return {};
    }

    AVFrame *yuvFrame = av_frame_alloc();
    yuvFrame->format = AV_PIX_FMT_YUV420P;
    yuvFrame->width = width;
    yuvFrame->height = height;
    av_frame_get_buffer(yuvFrame, 32);

    SwsContext *sws = sws_getContext(
        width, height, AV_PIX_FMT_BGRA,
        width, height, AV_PIX_FMT_YUV420P,
        SWS_BILINEAR, nullptr, nullptr, nullptr);

    AVPacket *pkt = av_packet_alloc();

    auto drainEncoder = [&]() {
        while (true) {
            const int rc = avcodec_receive_packet(encCtx, pkt);
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) break;
            if (rc < 0) break;
            av_packet_rescale_ts(pkt, encCtx->time_base, stream->time_base);
            pkt->stream_index = stream->index;
            av_interleaved_write_frame(fmtCtx, pkt);
            av_packet_unref(pkt);
        }
    };

    QImage img(width, height, QImage::Format_ARGB32);
    QLinearGradient bgGrad(0, 0, width, height);
    bgGrad.setColorAt(0.0, QColor("#FFF8FA"));
    bgGrad.setColorAt(0.5, QColor("#FAD2DF"));
    bgGrad.setColorAt(1.0, QColor("#FFD8E6"));

    for (int f = 0; f < totalFrames; ++f) {
        const float progress = static_cast<float>(f) / static_cast<float>(totalFrames);
        {
            QPainter painter(&img);
            painter.setRenderHint(QPainter::Antialiasing, true);
            drawKittenScene(painter, static_cast<float>(width), static_cast<float>(height), progress, bgGrad);
        }
        av_frame_make_writable(yuvFrame);
        const uint8_t *srcSlices[1] = {img.constBits()};
        int srcStrides[1] = {static_cast<int>(img.bytesPerLine())};
        sws_scale(sws, srcSlices, srcStrides, 0, height, yuvFrame->data, yuvFrame->linesize);
        yuvFrame->pts = f;

        if (avcodec_send_frame(encCtx, yuvFrame) >= 0) {
            drainEncoder();
        }
    }

    avcodec_send_frame(encCtx, nullptr);
    drainEncoder();

    av_write_trailer(fmtCtx);

    av_packet_free(&pkt);
    sws_freeContext(sws);
    av_frame_free(&yuvFrame);
    if (!(fmtCtx->oformat->flags & AVFMT_NOFILE)) {
        avio_closep(&fmtCtx->pb);
    }
    avcodec_free_context(&encCtx);
    avformat_free_context(fmtCtx);

    return samplePath;
}

} // namespace purrmo
