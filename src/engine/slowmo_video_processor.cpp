#include "slowmo_video_processor.h"
#include "cuda_optical_flow.cuh"
#include "device_hardware_inspector.h"
#include "media_export_helper.h"
#include "video_warp_engine.h"
#include "models/frame_rate_scheduler.h"
#include "models/output_resolution_helper.h"
#include "models/render_progress_tracker.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#if PURRMO_HAS_CUDA
#include <libavutil/hwcontext_cuda.h>
#endif
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>
#if PURRMO_HAS_CUDA
#include <cuda_runtime.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace purrmo {

namespace {

QString avErrString(int errnum) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(errnum, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

int readRotationDegrees(const AVStream *stream) {
    if (!stream || !stream->codecpar) return 0;
    const AVPacketSideData *sd = av_packet_side_data_get(
        stream->codecpar->coded_side_data,
        stream->codecpar->nb_coded_side_data,
        AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 9 * sizeof(int32_t)) return 0;
    const double theta = -av_display_rotation_get(reinterpret_cast<const int32_t *>(sd->data));
    if (std::isnan(theta)) return 0;
    const int deg = ((static_cast<int>(std::llround(theta)) % 360) + 360) % 360;
    return ((deg + 45) / 90 * 90) % 360;
}

bool detectUseBt709(const AVCodecParameters *par, int rawW, int rawH) {
    if (par) {
        if (par->color_space == AVCOL_SPC_BT709) return true;
        if (par->color_space == AVCOL_SPC_BT470BG || par->color_space == AVCOL_SPC_SMPTE170M) {
            return false;
        }
    }
    return std::max(rawW, rawH) >= 1280;
}

#if PURRMO_HAS_CUDA
enum AVPixelFormat getCudaHwFormat(AVCodecContext *, const enum AVPixelFormat *pix_fmts) {
    for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; p++) {
        if (*p == AV_PIX_FMT_CUDA) return *p;
    }
    return AV_PIX_FMT_NONE;
}
#endif

enum AVPixelFormat getVaapiHwFormat(AVCodecContext *, const enum AVPixelFormat *pix_fmts) {
    for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; p++) {
        if (*p == AV_PIX_FMT_VAAPI) return *p;
    }
    return AV_PIX_FMT_NONE;
}

bool isCodecHwDecodeFriendly(AVCodecID id) {
    switch (id) {
    case AV_CODEC_ID_H264:
    case AV_CODEC_ID_HEVC:
    case AV_CODEC_ID_VP8:
    case AV_CODEC_ID_VP9:
    case AV_CODEC_ID_MPEG1VIDEO:
    case AV_CODEC_ID_MPEG2VIDEO:
    case AV_CODEC_ID_MPEG4:
    case AV_CODEC_ID_VC1:
        return true;
    default:
        return false;
    }
}

enum class EncoderPreference {
    Auto,
    Nvenc,
    Vaapi,
    Qsv,
    X264
};

EncoderPreference resolveRequestedEncoderPreference() {
    const QString env = qEnvironmentVariable("PURRMO_FORCE_ENCODER").trimmed().toLower();
    if (env == QStringLiteral("nvenc")) return EncoderPreference::Nvenc;
    if (env == QStringLiteral("vaapi")) return EncoderPreference::Vaapi;
    if (env == QStringLiteral("qsv")) return EncoderPreference::Qsv;
    if (env == QStringLiteral("x264") || env == QStringLiteral("libx264") || env == QStringLiteral("cpu")) {
        return EncoderPreference::X264;
    }
    return EncoderPreference::Auto;
}

enum class ActiveEncoderPath {
    NvencCudaZeroCopy,
    NvencHostNv12,
    VaapiHw,
    QsvHostNv12,
    Libx264
};

struct AudioPacketBuffer {
    std::vector<uint8_t> data;
    qint64 ptsUs = 0;
    qint64 durationUs = 0;
    bool isKey = false;
};

bool muxVideoWithPassthroughAudio(
    const QString &originalPath,
    const QString &videoOnlyPath,
    const QString &finalOutputPath,
    qint64 videoOriginPtsUs,
    qint64 actualVideoDurationUs,
    std::atomic<bool> &isCancelled,
    const std::function<void(float)> &onAudioProgress) {
    AVFormatContext *vFmt = nullptr;
    AVFormatContext *aFmt = nullptr;
    AVFormatContext *outFmt = nullptr;
    AVPacket *pkt = av_packet_alloc();
    bool ok = false;

    auto cleanup = [&]() {
        av_packet_free(&pkt);
        if (outFmt) {
            if (!(outFmt->oformat->flags & AVFMT_NOFILE) && outFmt->pb) {
                avio_closep(&outFmt->pb);
            }
            avformat_free_context(outFmt);
        }
        if (vFmt) avformat_close_input(&vFmt);
        if (aFmt) avformat_close_input(&aFmt);
    };

    if (avformat_open_input(&vFmt, videoOnlyPath.toUtf8().constData(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(vFmt, nullptr) < 0) {
        cleanup();
        return false;
    }
    const int vIdx = av_find_best_stream(vFmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vIdx < 0) {
        cleanup();
        return false;
    }

    if (avformat_open_input(&aFmt, originalPath.toUtf8().constData(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(aFmt, nullptr) < 0) {
        cleanup();
        return false;
    }
    const int aIdx = av_find_best_stream(aFmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (aIdx < 0) {
        cleanup();
        return false;
    }

    AVStream *inVStream = vFmt->streams[vIdx];
    AVStream *inAStream = aFmt->streams[aIdx];

    if (avformat_alloc_output_context2(&outFmt, nullptr, "mp4", finalOutputPath.toUtf8().constData()) < 0 || !outFmt) {
        cleanup();
        return false;
    }

    // Verify MP4 container supports input audio codec directly for bit-exact passthrough
    const bool mp4SupportsAudio = (inAStream->codecpar->codec_id == AV_CODEC_ID_AAC ||
                                   inAStream->codecpar->codec_id == AV_CODEC_ID_MP3 ||
                                   inAStream->codecpar->codec_id == AV_CODEC_ID_AC3 ||
                                   inAStream->codecpar->codec_id == AV_CODEC_ID_EAC3);
    if (!mp4SupportsAudio) {
        cleanup();
        return false;
    }

    if (videoOriginPtsUs > 0) {
        const int64_t seekTs = av_rescale_q(videoOriginPtsUs, AVRational{1, AV_TIME_BASE}, inAStream->time_base);
        av_seek_frame(aFmt, aIdx, seekTs, AVSEEK_FLAG_BACKWARD);
    }

    std::vector<AudioPacketBuffer> audioPackets;
    qint64 lastAudioPtsUs = -1;
    const qint64 maxSourceAudioPtsUs = videoOriginPtsUs + actualVideoDurationUs + 25'000;

    while (av_read_frame(aFmt, pkt) >= 0) {
        if (isCancelled.load()) {
            av_packet_unref(pkt);
            cleanup();
            return false;
        }
        if (pkt->stream_index == aIdx) {
            const qint64 rawPts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
            const qint64 sampleTimeUs = (rawPts != AV_NOPTS_VALUE)
                                            ? av_rescale_q(rawPts, inAStream->time_base, AVRational{1, AV_TIME_BASE})
                                            : 0;
            if (sampleTimeUs > maxSourceAudioPtsUs) {
                av_packet_unref(pkt);
                break;
            }
            auto shifted = FrameRateScheduler::shiftPassthroughAudioPtsUs(
                sampleTimeUs, videoOriginPtsUs, actualVideoDurationUs, lastAudioPtsUs);
            if (shifted.has_value() && pkt->size > 0) {
                lastAudioPtsUs = *shifted;
                AudioPacketBuffer buf;
                buf.data.assign(pkt->data, pkt->data + pkt->size);
                buf.ptsUs = *shifted;
                buf.durationUs = (pkt->duration > 0)
                                     ? av_rescale_q(pkt->duration, inAStream->time_base, AVRational{1, AV_TIME_BASE})
                                     : 0;
                buf.isKey = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
                audioPackets.push_back(std::move(buf));
            }
        }
        av_packet_unref(pkt);
    }

    if (audioPackets.empty()) {
        cleanup();
        return false;
    }
    if (onAudioProgress) onAudioProgress(0.45f);

    AVStream *outVStream = avformat_new_stream(outFmt, nullptr);
    AVStream *outAStream = avformat_new_stream(outFmt, nullptr);
    if (!outVStream || !outAStream) {
        cleanup();
        return false;
    }
    avcodec_parameters_copy(outVStream->codecpar, inVStream->codecpar);
    outVStream->codecpar->codec_tag = 0;
    outVStream->time_base = inVStream->time_base;

    avcodec_parameters_copy(outAStream->codecpar, inAStream->codecpar);
    outAStream->codecpar->codec_tag = 0;
    outAStream->time_base = AVRational{1, AV_TIME_BASE};

    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&outFmt->pb, finalOutputPath.toUtf8().constData(), AVIO_FLAG_WRITE) < 0) {
            cleanup();
            return false;
        }
    }
    AVDictionary *muxOpts = nullptr;
    av_dict_set(&muxOpts, "movflags", "+faststart", 0);
    if (avformat_write_header(outFmt, &muxOpts) < 0) {
        av_dict_free(&muxOpts);
        cleanup();
        return false;
    }
    av_dict_free(&muxOpts);

    // Interleave video & audio packets
    size_t audioIdx = 0;
    bool videoDone = false;
    bool hasPendingVideo = false;
    AVPacket *vPkt = av_packet_alloc();

    auto readNextVideo = [&]() {
        while (!videoDone) {
            if (av_read_frame(vFmt, vPkt) < 0) {
                videoDone = true;
                return;
            }
            if (vPkt->stream_index == vIdx) {
                hasPendingVideo = true;
                return;
            }
            av_packet_unref(vPkt);
        }
    };

    readNextVideo();
    int vWritten = 0;
    int aWritten = 0;
    qint64 lastVOutPts = -1;

    while (hasPendingVideo || audioIdx < audioPackets.size()) {
        if (isCancelled.load()) {
            av_packet_free(&vPkt);
            cleanup();
            return false;
        }
        qint64 nextVideoUs = std::numeric_limits<qint64>::max();
        if (hasPendingVideo) {
            const qint64 ts = (vPkt->pts != AV_NOPTS_VALUE) ? vPkt->pts : vPkt->dts;
            nextVideoUs = (ts != AV_NOPTS_VALUE)
                              ? av_rescale_q(ts, inVStream->time_base, AVRational{1, AV_TIME_BASE})
                              : 0;
        }
        const qint64 nextAudioUs = (audioIdx < audioPackets.size())
                                       ? audioPackets[audioIdx].ptsUs
                                       : std::numeric_limits<qint64>::max();

        if (hasPendingVideo && nextVideoUs <= nextAudioUs) {
            const qint64 safePts = std::max<qint64>(nextVideoUs, lastVOutPts < 0 ? 0 : lastVOutPts + 1);
            lastVOutPts = safePts;
            vPkt->pts = av_rescale_q(safePts, AVRational{1, AV_TIME_BASE}, outVStream->time_base);
            vPkt->dts = vPkt->pts;
            vPkt->duration = av_rescale_q(vPkt->duration, inVStream->time_base, outVStream->time_base);
            vPkt->stream_index = outVStream->index;
            av_interleaved_write_frame(outFmt, vPkt);
            av_packet_unref(vPkt);
            hasPendingVideo = false;
            vWritten++;
            readNextVideo();
        } else if (audioIdx < audioPackets.size()) {
            const auto &ab = audioPackets[audioIdx++];
            av_new_packet(pkt, static_cast<int>(ab.data.size()));
            std::memcpy(pkt->data, ab.data.data(), ab.data.size());
            pkt->pts = av_rescale_q(ab.ptsUs, AVRational{1, AV_TIME_BASE}, outAStream->time_base);
            pkt->dts = pkt->pts;
            pkt->duration = av_rescale_q(ab.durationUs, AVRational{1, AV_TIME_BASE}, outAStream->time_base);
            pkt->flags = ab.isKey ? AV_PKT_FLAG_KEY : 0;
            pkt->stream_index = outAStream->index;
            av_interleaved_write_frame(outFmt, pkt);
            av_packet_unref(pkt);
            aWritten++;
        }
    }
    av_packet_free(&vPkt);

    if (vWritten > 0 && aWritten > 0) {
        av_write_trailer(outFmt);
        if (onAudioProgress) onAudioProgress(1.0f);
        ok = true;
    }

    cleanup();
    return ok;
}

bool muxVideoWithSlowMoAudio(
    const QString &originalPath,
    const QString &videoOnlyPath,
    const QString &finalOutputPath,
    qint64 videoOriginPtsUs,
    qint64 videoEndPtsUs,
    qint64 actualVideoDurationUs,
    float speedFactor,
    bool isFpsBoostFallbackTranscode,
    std::atomic<bool> &isCancelled,
    const std::function<void(float)> &onAudioProgress) {
    AVFormatContext *vFmt = nullptr;
    AVFormatContext *aFmt = nullptr;
    AVFormatContext *outFmt = nullptr;
    AVCodecContext *aDec = nullptr;
    AVCodecContext *aEnc = nullptr;
    SwrContext *swrToS16 = nullptr;
    SwrContext *swrToFltp = nullptr;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *decFrame = av_frame_alloc();
    bool ok = false;

    auto cleanup = [&]() {
        av_frame_free(&decFrame);
        av_packet_free(&pkt);
        swr_free(&swrToS16);
        swr_free(&swrToFltp);
        avcodec_free_context(&aDec);
        avcodec_free_context(&aEnc);
        if (outFmt) {
            if (!(outFmt->oformat->flags & AVFMT_NOFILE) && outFmt->pb) {
                avio_closep(&outFmt->pb);
            }
            avformat_free_context(outFmt);
        }
        if (vFmt) avformat_close_input(&vFmt);
        if (aFmt) avformat_close_input(&aFmt);
    };

    if (avformat_open_input(&vFmt, videoOnlyPath.toUtf8().constData(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(vFmt, nullptr) < 0) {
        cleanup();
        return false;
    }
    const int vIdx = av_find_best_stream(vFmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vIdx < 0) {
        cleanup();
        return false;
    }

    if (avformat_open_input(&aFmt, originalPath.toUtf8().constData(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(aFmt, nullptr) < 0) {
        cleanup();
        return false;
    }
    const int aIdx = av_find_best_stream(aFmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (aIdx < 0) {
        cleanup();
        return false;
    }

    AVStream *inVStream = vFmt->streams[vIdx];
    AVStream *inAStream = aFmt->streams[aIdx];

    const AVCodec *decCodec = avcodec_find_decoder(inAStream->codecpar->codec_id);
    if (!decCodec) {
        cleanup();
        return false;
    }
    aDec = avcodec_alloc_context3(decCodec);
    if (!aDec || avcodec_parameters_to_context(aDec, inAStream->codecpar) < 0 ||
        avcodec_open2(aDec, decCodec, nullptr) < 0) {
        cleanup();
        return false;
    }

    const int sampleRate = std::clamp(aDec->sample_rate > 0 ? aDec->sample_rate : 48000, 8000, 192000);
    const int channels = std::clamp(aDec->ch_layout.nb_channels > 0 ? aDec->ch_layout.nb_channels : 2, 1, 2);
    AVChannelLayout outLayout;
    av_channel_layout_default(&outLayout, channels);

    swr_alloc_set_opts2(
        &swrToS16,
        &outLayout, AV_SAMPLE_FMT_S16, sampleRate,
        &aDec->ch_layout, aDec->sample_fmt, aDec->sample_rate > 0 ? aDec->sample_rate : sampleRate,
        0, nullptr);
    if (!swrToS16 || swr_init(swrToS16) < 0) {
        av_channel_layout_uninit(&outLayout);
        cleanup();
        return false;
    }

    if (videoOriginPtsUs > 0) {
        const int64_t seekTs = av_rescale_q(videoOriginPtsUs, AVRational{1, AV_TIME_BASE}, inAStream->time_base);
        av_seek_frame(aFmt, aIdx, seekTs, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(aDec);
    }

    std::vector<int16_t> flatPcm;
    const size_t maxSamples = static_cast<size_t>(sampleRate) * static_cast<size_t>(channels) * 60;
    const qint64 audioEndUs = isFpsBoostFallbackTranscode
                                  ? (videoOriginPtsUs + actualVideoDurationUs)
                                  : videoEndPtsUs;

    auto consumeDecodedAudioFrame = [&](AVFrame *f) {
        const qint64 rawPts = (f->best_effort_timestamp != AV_NOPTS_VALUE) ? f->best_effort_timestamp : f->pts;
        const qint64 ptsUs = (rawPts != AV_NOPTS_VALUE)
                                 ? av_rescale_q(rawPts, inAStream->time_base, AVRational{1, AV_TIME_BASE})
                                 : videoOriginPtsUs;
        if (ptsUs < videoOriginPtsUs - 5'000 || ptsUs > audioEndUs + 15'000) return;

        const int outCap = static_cast<int>(av_rescale_rnd(
            swr_get_delay(swrToS16, aDec->sample_rate) + f->nb_samples,
            sampleRate, aDec->sample_rate, AV_ROUND_UP));
        std::vector<int16_t> tmp(static_cast<size_t>(std::max(1, outCap)) * channels);
        uint8_t *outPtr[1] = {reinterpret_cast<uint8_t *>(tmp.data())};
        const int converted = swr_convert(swrToS16, outPtr, outCap, const_cast<const uint8_t **>(f->data), f->nb_samples);
        if (converted > 0) {
            flatPcm.insert(flatPcm.end(), tmp.begin(), tmp.begin() + converted * channels);
        }
    };

    while (flatPcm.size() < maxSamples && av_read_frame(aFmt, pkt) >= 0) {
        if (isCancelled.load()) {
            av_packet_unref(pkt);
            av_channel_layout_uninit(&outLayout);
            cleanup();
            return false;
        }
        if (pkt->stream_index == aIdx) {
            const qint64 rawPts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
            const qint64 ptsUs = (rawPts != AV_NOPTS_VALUE)
                                     ? av_rescale_q(rawPts, inAStream->time_base, AVRational{1, AV_TIME_BASE})
                                     : videoOriginPtsUs;
            if (ptsUs > audioEndUs + 50'000) {
                av_packet_unref(pkt);
                break;
            }
            if (avcodec_send_packet(aDec, pkt) >= 0) {
                while (avcodec_receive_frame(aDec, decFrame) >= 0) {
                    consumeDecodedAudioFrame(decFrame);
                }
            }
        }
        av_packet_unref(pkt);
    }
    avcodec_send_packet(aDec, nullptr);
    while (avcodec_receive_frame(aDec, decFrame) >= 0) {
        consumeDecodedAudioFrame(decFrame);
    }

    const int inFrames = static_cast<int>(flatPcm.size() / channels);
    if (inFrames < 64) {
        av_channel_layout_uninit(&outLayout);
        cleanup();
        return false;
    }
    if (onAudioProgress) onAudioProgress(0.30f);

    const float effSpeed = isFpsBoostFallbackTranscode ? 1.0f : speedFactor;
    const int outFrames = FrameRateScheduler::resolveStretchedAudioOutFrames(
        inFrames, sampleRate, effSpeed, actualVideoDurationUs);
    if (outFrames <= 0) {
        av_channel_layout_uninit(&outLayout);
        cleanup();
        return false;
    }

    const double effectiveStretchRatio = static_cast<double>(outFrames) / static_cast<double>(inFrames);
    std::vector<int16_t> stretchedPcm(static_cast<size_t>(outFrames) * channels);
    for (int f = 0; f < outFrames; ++f) {
        const double srcPos = static_cast<double>(f) / effectiveStretchRatio;
        const int i0 = std::clamp(static_cast<int>(srcPos), 0, inFrames - 1);
        const int i1 = std::clamp(i0 + 1, 0, inFrames - 1);
        const float frac = static_cast<float>(srcPos - i0);
        for (int ch = 0; ch < channels; ++ch) {
            const float s0 = static_cast<float>(flatPcm[static_cast<size_t>(i0) * channels + ch]);
            const float s1 = static_cast<float>(flatPcm[static_cast<size_t>(i1) * channels + ch]);
            const int v = static_cast<int>(std::lround(s0 + (s1 - s0) * frac));
            stretchedPcm[static_cast<size_t>(f) * channels + ch] = static_cast<int16_t>(std::clamp(v, -32768, 32767));
        }
    }
    if (onAudioProgress) onAudioProgress(0.55f);

    const AVCodec *encCodec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!encCodec) {
        av_channel_layout_uninit(&outLayout);
        cleanup();
        return false;
    }
    aEnc = avcodec_alloc_context3(encCodec);
    aEnc->sample_fmt = AV_SAMPLE_FMT_FLTP;
    aEnc->bit_rate = 128'000;
    aEnc->sample_rate = sampleRate;
    av_channel_layout_copy(&aEnc->ch_layout, &outLayout);
    aEnc->time_base = AVRational{1, sampleRate};

    if (avformat_alloc_output_context2(&outFmt, nullptr, "mp4", finalOutputPath.toUtf8().constData()) < 0 || !outFmt) {
        av_channel_layout_uninit(&outLayout);
        cleanup();
        return false;
    }
    if (outFmt->oformat->flags & AVFMT_GLOBALHEADER) {
        aEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (avcodec_open2(aEnc, encCodec, nullptr) < 0) {
        av_channel_layout_uninit(&outLayout);
        cleanup();
        return false;
    }

    swr_alloc_set_opts2(
        &swrToFltp,
        &aEnc->ch_layout, aEnc->sample_fmt, sampleRate,
        &outLayout, AV_SAMPLE_FMT_S16, sampleRate,
        0, nullptr);
    av_channel_layout_uninit(&outLayout);
    if (!swrToFltp || swr_init(swrToFltp) < 0) {
        cleanup();
        return false;
    }

    const int frameSize = aEnc->frame_size > 0 ? aEnc->frame_size : 1024;
    AVFrame *encAudioFrame = av_frame_alloc();
    encAudioFrame->format = aEnc->sample_fmt;
    encAudioFrame->sample_rate = sampleRate;
    av_channel_layout_copy(&encAudioFrame->ch_layout, &aEnc->ch_layout);
    encAudioFrame->nb_samples = frameSize;
    av_frame_get_buffer(encAudioFrame, 0);

    std::vector<AudioPacketBuffer> encodedAudioPackets;
    int cursor = 0;
    qint64 ptsSamples = 0;
    while (cursor < outFrames) {
        if (isCancelled.load()) {
            av_frame_free(&encAudioFrame);
            cleanup();
            return false;
        }
        const int chunk = std::min(frameSize, outFrames - cursor);
        av_frame_make_writable(encAudioFrame);
        encAudioFrame->nb_samples = chunk;
        const uint8_t *inPtr[1] = {reinterpret_cast<const uint8_t *>(stretchedPcm.data() + static_cast<size_t>(cursor) * channels)};
        swr_convert(swrToFltp, encAudioFrame->data, chunk, inPtr, chunk);
        encAudioFrame->pts = ptsSamples;
        ptsSamples += chunk;
        cursor += chunk;

        if (avcodec_send_frame(aEnc, encAudioFrame) >= 0) {
            while (avcodec_receive_packet(aEnc, pkt) >= 0) {
                AudioPacketBuffer ab;
                ab.data.assign(pkt->data, pkt->data + pkt->size);
                ab.ptsUs = av_rescale_q(pkt->pts, aEnc->time_base, AVRational{1, AV_TIME_BASE});
                ab.durationUs = av_rescale_q(pkt->duration, aEnc->time_base, AVRational{1, AV_TIME_BASE});
                ab.isKey = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
                encodedAudioPackets.push_back(std::move(ab));
                av_packet_unref(pkt);
            }
        }
    }
    avcodec_send_frame(aEnc, nullptr);
    while (avcodec_receive_packet(aEnc, pkt) >= 0) {
        AudioPacketBuffer ab;
        ab.data.assign(pkt->data, pkt->data + pkt->size);
        ab.ptsUs = av_rescale_q(pkt->pts, aEnc->time_base, AVRational{1, AV_TIME_BASE});
        ab.durationUs = av_rescale_q(pkt->duration, aEnc->time_base, AVRational{1, AV_TIME_BASE});
        ab.isKey = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
        encodedAudioPackets.push_back(std::move(ab));
        av_packet_unref(pkt);
    }
    av_frame_free(&encAudioFrame);

    if (encodedAudioPackets.empty()) {
        cleanup();
        return false;
    }
    if (onAudioProgress) onAudioProgress(0.80f);

    AVStream *outVStream = avformat_new_stream(outFmt, nullptr);
    AVStream *outAStream = avformat_new_stream(outFmt, nullptr);
    if (!outVStream || !outAStream) {
        cleanup();
        return false;
    }
    avcodec_parameters_copy(outVStream->codecpar, inVStream->codecpar);
    outVStream->codecpar->codec_tag = 0;
    outVStream->time_base = inVStream->time_base;

    avcodec_parameters_from_context(outAStream->codecpar, aEnc);
    outAStream->codecpar->codec_tag = 0;
    outAStream->time_base = aEnc->time_base;

    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&outFmt->pb, finalOutputPath.toUtf8().constData(), AVIO_FLAG_WRITE) < 0) {
            cleanup();
            return false;
        }
    }
    AVDictionary *muxOpts = nullptr;
    av_dict_set(&muxOpts, "movflags", "+faststart", 0);
    if (avformat_write_header(outFmt, &muxOpts) < 0) {
        av_dict_free(&muxOpts);
        cleanup();
        return false;
    }
    av_dict_free(&muxOpts);

    size_t audioIdx = 0;
    bool videoDone = false;
    bool hasPendingVideo = false;
    AVPacket *vPkt = av_packet_alloc();
    auto readNextVideo = [&]() {
        while (!videoDone) {
            if (av_read_frame(vFmt, vPkt) < 0) {
                videoDone = true;
                return;
            }
            if (vPkt->stream_index == vIdx) {
                hasPendingVideo = true;
                return;
            }
            av_packet_unref(vPkt);
        }
    };
    readNextVideo();

    int vWritten = 0;
    int aWritten = 0;
    qint64 lastVOutPts = -1;
    qint64 lastAOutPtsUs = -1;

    while (hasPendingVideo || audioIdx < encodedAudioPackets.size()) {
        if (isCancelled.load()) {
            av_packet_free(&vPkt);
            cleanup();
            return false;
        }
        qint64 nextVideoUs = std::numeric_limits<qint64>::max();
        if (hasPendingVideo) {
            const qint64 ts = (vPkt->pts != AV_NOPTS_VALUE) ? vPkt->pts : vPkt->dts;
            nextVideoUs = (ts != AV_NOPTS_VALUE)
                              ? av_rescale_q(ts, inVStream->time_base, AVRational{1, AV_TIME_BASE})
                              : 0;
        }
        const qint64 nextAudioUs = (audioIdx < encodedAudioPackets.size())
                                       ? encodedAudioPackets[audioIdx].ptsUs
                                       : std::numeric_limits<qint64>::max();

        if (hasPendingVideo && nextVideoUs <= nextAudioUs) {
            const qint64 safePts = std::max<qint64>(nextVideoUs, lastVOutPts < 0 ? 0 : lastVOutPts + 1);
            lastVOutPts = safePts;
            vPkt->pts = av_rescale_q(safePts, AVRational{1, AV_TIME_BASE}, outVStream->time_base);
            vPkt->dts = vPkt->pts;
            vPkt->duration = av_rescale_q(vPkt->duration, inVStream->time_base, outVStream->time_base);
            vPkt->stream_index = outVStream->index;
            av_interleaved_write_frame(outFmt, vPkt);
            av_packet_unref(vPkt);
            hasPendingVideo = false;
            vWritten++;
            readNextVideo();
        } else if (audioIdx < encodedAudioPackets.size()) {
            const auto &ab = encodedAudioPackets[audioIdx++];
            const qint64 safeAudioUs = std::max<qint64>(ab.ptsUs, lastAOutPtsUs < 0 ? 0 : lastAOutPtsUs + 1);
            lastAOutPtsUs = safeAudioUs;
            av_new_packet(pkt, static_cast<int>(ab.data.size()));
            std::memcpy(pkt->data, ab.data.data(), ab.data.size());
            pkt->pts = av_rescale_q(safeAudioUs, AVRational{1, AV_TIME_BASE}, outAStream->time_base);
            pkt->dts = pkt->pts;
            pkt->duration = av_rescale_q(ab.durationUs, AVRational{1, AV_TIME_BASE}, outAStream->time_base);
            pkt->flags = ab.isKey ? AV_PKT_FLAG_KEY : 0;
            pkt->stream_index = outAStream->index;
            av_interleaved_write_frame(outFmt, pkt);
            av_packet_unref(pkt);
            aWritten++;
        }
    }
    av_packet_free(&vPkt);

    if (vWritten > 0 && aWritten > 0) {
        av_write_trailer(outFmt);
        if (onAudioProgress) onAudioProgress(1.0f);
        ok = true;
    }

    cleanup();
    return ok;
}

} // namespace

RenderResult SlowMoVideoProcessor::processVideo(
    const ProcessVideoRequest &request,
    std::atomic<bool> &isCancelled,
    const std::function<void(const RenderProgress &)> &onProgress,
    QString *outError) {
    RenderResult result;
    QElapsedTimer elapsedTimer;
    elapsedTimer.start();

    QDir(request.tempDir).mkpath(QStringLiteral("."));
    QDir(QFileInfo(request.outputFilePath).absolutePath()).mkpath(QStringLiteral("."));
    const QString videoTempPath = QDir(request.tempDir).filePath(
        QStringLiteral("purrmo_vid_%1.mp4").arg(QDateTime::currentMSecsSinceEpoch()));
    QString targetPath = request.outputFilePath;

    AVFormatContext *inFmt = nullptr;
    AVCodecContext *decCtx = nullptr;
    AVCodecContext *encCtx = nullptr;
    AVFormatContext *outFmt = nullptr;
    AVBufferRef *cudaHwDevCtx = nullptr;
    AVBufferRef *vaapiHwDevCtx = nullptr;
    SwsContext *swsToYuv420 = nullptr;
    int swsInW = 0;
    int swsInH = 0;
    int swsInFmt = AV_PIX_FMT_NONE;
    AVFrame *decFrame = av_frame_alloc();
    AVFrame *yuv420TmpFrame = nullptr;
    AVFrame *vaapiStagingNv12 = nullptr;
    AVFrame *encFrame = av_frame_alloc();
    AVPacket *inPkt = av_packet_alloc();
    AVPacket *outPkt = av_packet_alloc();
    std::unique_ptr<IVideoWarpEngine> warpEngine;

    auto failCleanup = [&](const QString &msg) -> RenderResult {
        if (outError) *outError = msg;
        warpEngine.reset();
        av_packet_free(&inPkt);
        av_packet_free(&outPkt);
        av_frame_free(&decFrame);
        av_frame_free(&yuv420TmpFrame);
        av_frame_free(&vaapiStagingNv12);
        av_frame_free(&encFrame);
        sws_freeContext(swsToYuv420);
        if (outFmt) {
            if (!(outFmt->oformat->flags & AVFMT_NOFILE) && outFmt->pb) avio_closep(&outFmt->pb);
            avformat_free_context(outFmt);
        }
        avcodec_free_context(&encCtx);
        avcodec_free_context(&decCtx);
        av_buffer_unref(&vaapiHwDevCtx);
        av_buffer_unref(&cudaHwDevCtx);
        if (inFmt) avformat_close_input(&inFmt);
        QFile::remove(videoTempPath);
        QFile::remove(request.outputFilePath);
        return RenderResult{};
    };

    if (avformat_open_input(&inFmt, request.inputPath.toUtf8().constData(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(inFmt, nullptr) < 0) {
        return failCleanup(QStringLiteral("Could not open input video."));
    }

    const int videoIdx = av_find_best_stream(inFmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoIdx < 0) {
        return failCleanup(QStringLiteral("No video track found in selected file."));
    }
    const bool hasAudioTrack = av_find_best_stream(inFmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
    const bool willIncludeAudio = !request.muteAudio && hasAudioTrack;
    targetPath = willIncludeAudio ? videoTempPath : request.outputFilePath;

    AVStream *vStream = inFmt->streams[videoIdx];
    const int rawWidth = vStream->codecpar->width;
    const int rawHeight = vStream->codecpar->height;
    const int rotation = readRotationDegrees(vStream);
    const bool rotated = (rotation == 90 || rotation == 270);
    const AVRational guessedRate = av_guess_frame_rate(inFmt, vStream, nullptr);
    const int sourceFps = (guessedRate.num > 0 && guessedRate.den > 0)
                              ? std::clamp(static_cast<int>(std::llround(av_q2d(guessedRate))), 15, 240)
                              : 30;
    int sourceBitRate = 0;
    if (vStream->codecpar->bit_rate > 0) {
        sourceBitRate = static_cast<int>(std::min<int64_t>(vStream->codecpar->bit_rate, 200'000'000));
    } else if (inFmt->bit_rate > 0) {
        const int64_t approxVideo = hasAudioTrack ? std::max<int64_t>(100'000, inFmt->bit_rate - 160'000) : inFmt->bit_rate;
        sourceBitRate = static_cast<int>(std::min<int64_t>(approxVideo, 200'000'000));
    } else if (inFmt->duration > 0) {
        const qint64 fileSize = QFileInfo(request.inputPath).size();
        if (fileSize > 0) {
            const double sec = static_cast<double>(inFmt->duration) / static_cast<double>(AV_TIME_BASE);
            if (sec > 0.1) {
                sourceBitRate = static_cast<int>(std::clamp(std::llround((fileSize * 8.0) / sec), 100'000LL, 200'000'000LL));
            }
        }
    }
    const bool useBt709 = detectUseBt709(vStream->codecpar, rawWidth, rawHeight);

    // Pre-flight disk space check before spending minutes on a huge long render
    const qint64 preTrimMs = std::max<qint64>(300, request.trimEndMs - request.trimStartMs);
    {
        auto [estW, estH] = OutputResolutionHelper::resolveWorkingDimensions(rawWidth, rawHeight, request.outputQuality, 2, 4096);
        const int estFps = resolveTargetFps(request.targetFpsPreset, sourceFps, 240);
        const int estBitRate = OutputResolutionHelper::resolveTargetBitRate(estW, estH, estFps, request.outputQuality, sourceBitRate);
        const double estOutSec = (static_cast<double>(preTrimMs) / 1000.0) /
                                 std::clamp(static_cast<double>(speedPresetInfo(request.speedPreset).factor), 0.125, 1.0);
        const qint64 estOutBytes = static_cast<qint64>(estOutSec * (static_cast<double>(estBitRate) / 8.0));
        const QStorageInfo tempVol(QFileInfo(targetPath).absolutePath());
        const QStorageInfo outVol(QFileInfo(request.outputFilePath).absolutePath());
        const bool sameMount = (tempVol.rootPath() == outVol.rootPath());
        const qint64 needBytes = willIncludeAudio && sameMount
                                     ? (estOutBytes * 205LL) / 100LL
                                     : (estOutBytes * 105LL) / 100LL;
        const qint64 availBytes = outVol.bytesAvailable();
        if (availBytes > 0 && needBytes > availBytes) {
            const double needGb = static_cast<double>(needBytes) / (1024.0 * 1024.0 * 1024.0);
            const double availGb = static_cast<double>(availBytes) / (1024.0 * 1024.0 * 1024.0);
            return failCleanup(
                QStringLiteral("Not enough free disk space (~%1 GB needed, %2 GB available). Try Compact or Full HD quality, or trim a shorter segment.")
                    .arg(needGb, 0, 'f', 1)
                    .arg(availGb, 0, 'f', 1));
        }
    }

    const int maxEncLong = 4096;
    auto [workWidth, workHeight] = OutputResolutionHelper::resolveWorkingDimensions(
        rawWidth, rawHeight, request.outputQuality, 2, maxEncLong);
    const int targetWidth = rotated ? workHeight : workWidth;
    const int targetHeight = rotated ? workWidth : workHeight;

    // 1. Initialize best compute backend (CUDA -> OpenGL 4.3 Compute GPU -> Multi-Core CPU)
    const WarpBackendPreference backendPref = resolveRequestedWarpBackend();
    warpEngine = createBestVideoWarpEngine(
        workWidth, workHeight,
        targetWidth, targetHeight,
        rotation, useBt709,
        request.smoothnessPreset,
        backendPref);
    if (!warpEngine || !warpEngine->isInitialized()) {
        return failCleanup(QStringLiteral("Failed to initialize optical-flow compute engine."));
    }

#if PURRMO_HAS_CUDA
    const bool hasCudaDevice = warpEngine->supportsZeroCopyCudaFrames() &&
                               (cudaFree(nullptr) == cudaSuccess) &&
                               (av_hwdevice_ctx_create(
                                    &cudaHwDevCtx, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, AV_CUDA_USE_CURRENT_CONTEXT) >= 0);
#else
    const bool hasCudaDevice = false;
#endif

    const int requestedFps = resolveTargetFps(request.targetFpsPreset, sourceFps, 240);
    const std::vector<int> fpsLadder = [&]() {
        std::vector<int> v;
        for (int candidate : {requestedFps, 120, 60, 30}) {
            if (candidate <= requestedFps && std::find(v.begin(), v.end(), candidate) == v.end()) {
                v.push_back(candidate);
            }
        }
        if (v.empty()) v.push_back(30);
        return v;
    }();

    if (avformat_alloc_output_context2(&outFmt, nullptr, "mp4", targetPath.toUtf8().constData()) < 0 || !outFmt) {
        return failCleanup(QStringLiteral("Unable to initialize MP4 muxer."));
    }

    const EncoderPreference encPref = resolveRequestedEncoderPreference();
    const bool allowNvenc = (encPref == EncoderPreference::Auto || encPref == EncoderPreference::Nvenc);
    const bool allowVaapi = (encPref == EncoderPreference::Auto || encPref == EncoderPreference::Vaapi);
    const bool allowQsv = (encPref == EncoderPreference::Auto || encPref == EncoderPreference::Qsv);
    const bool allowX264 = (encPref == EncoderPreference::Auto || encPref == EncoderPreference::X264);

    const AVCodec *nvencCodec = allowNvenc ? avcodec_find_encoder_by_name("h264_nvenc") : nullptr;
    const AVCodec *vaapiCodec = allowVaapi ? avcodec_find_encoder_by_name("h264_vaapi") : nullptr;
    const AVCodec *qsvCodec = allowQsv ? avcodec_find_encoder_by_name("h264_qsv") : nullptr;
    const AVCodec *x264Codec = allowX264 ? avcodec_find_encoder_by_name("libx264") : nullptr;
    if (allowX264 && !x264Codec) x264Codec = avcodec_find_encoder(AV_CODEC_ID_H264);

    const QString vaapiRenderNode = (vaapiCodec && (encPref == EncoderPreference::Vaapi || !nvencCodec || !hasCudaDevice))
                                        ? DeviceHardwareInspector::findWorkingVaapiRenderDevice(1280, 720, 60)
                                        : QString();

    int outputFps = 30;
    ActiveEncoderPath activeEncoderPath = ActiveEncoderPath::Libx264;
    QString activeEncoderLabel = QStringLiteral("libx264");

    auto tryOpenEncoder = [&](ActiveEncoderPath mode, int tryFps) -> bool {
        const AVCodec *codec = nullptr;
        switch (mode) {
        case ActiveEncoderPath::NvencCudaZeroCopy:
        case ActiveEncoderPath::NvencHostNv12:
            codec = nvencCodec;
            break;
        case ActiveEncoderPath::VaapiHw:
            codec = vaapiCodec;
            break;
        case ActiveEncoderPath::QsvHostNv12:
            codec = qsvCodec;
            break;
        case ActiveEncoderPath::Libx264:
            codec = x264Codec;
            break;
        }
        if (!codec) return false;
        if (mode == ActiveEncoderPath::NvencCudaZeroCopy && (!warpEngine->supportsZeroCopyCudaFrames() || !hasCudaDevice || !cudaHwDevCtx)) {
            return false;
        }
        if (mode == ActiveEncoderPath::VaapiHw) {
            if (vaapiRenderNode.isEmpty()) return false;
            if (!vaapiHwDevCtx &&
                av_hwdevice_ctx_create(&vaapiHwDevCtx, AV_HWDEVICE_TYPE_VAAPI,
                                       vaapiRenderNode.toUtf8().constData(), nullptr, 0) < 0) {
                return false;
            }
        }

        auto configureCommon = [&](AVCodecContext *c) {
            c->codec_id = codec->id;
            c->width = targetWidth;
            c->height = targetHeight;
            c->time_base = AVRational{1, tryFps * 100};
            c->framerate = AVRational{tryFps, 1};
            c->bit_rate = OutputResolutionHelper::resolveTargetBitRate(
                targetWidth, targetHeight, tryFps, request.outputQuality, sourceBitRate);
            c->gop_size = tryFps;
            c->max_b_frames = 0;
            c->colorspace = useBt709 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
            c->color_primaries = useBt709 ? AVCOL_PRI_BT709 : AVCOL_PRI_SMPTE170M;
            c->color_trc = useBt709 ? AVCOL_TRC_BT709 : AVCOL_TRC_SMPTE170M;
            c->color_range = AVCOL_RANGE_MPEG;
            if (outFmt->oformat->flags & AVFMT_GLOBALHEADER) {
                c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            }
        };

        auto openOnce = [&](bool tryWithProfileOpt) -> AVCodecContext * {
            AVCodecContext *c = avcodec_alloc_context3(codec);
            if (!c) return nullptr;
            configureCommon(c);

            const char *profileStr = (request.outputQuality == OutputQualityPreset::Compact) ? "main" : "high";
            if (mode == ActiveEncoderPath::NvencCudaZeroCopy) {
                AVBufferRef *framesRef = av_hwframe_ctx_alloc(cudaHwDevCtx);
                if (!framesRef) {
                    avcodec_free_context(&c);
                    return nullptr;
                }
                auto *fc = reinterpret_cast<AVHWFramesContext *>(framesRef->data);
                fc->format = AV_PIX_FMT_CUDA;
                fc->sw_format = AV_PIX_FMT_NV12;
                fc->width = targetWidth;
                fc->height = targetHeight;
                fc->initial_pool_size = 16;
                if (av_hwframe_ctx_init(framesRef) < 0) {
                    av_buffer_unref(&framesRef);
                    avcodec_free_context(&c);
                    return nullptr;
                }
                c->pix_fmt = AV_PIX_FMT_CUDA;
                c->hw_frames_ctx = framesRef;
                av_opt_set(c->priv_data, "preset", "p2", 0);
                av_opt_set(c->priv_data, "tune", "hq", 0);
                av_opt_set(c->priv_data, "rc", "vbr", 0);
                av_opt_set(c->priv_data, "rc-lookahead", "0", 0);
                av_opt_set(c->priv_data, "lookahead_level", "0", 0);
                av_opt_set(c->priv_data, "multipass", "disabled", 0);
                av_opt_set(c->priv_data, "zerolatency", "1", 0);
                if (tryWithProfileOpt) av_opt_set(c->priv_data, "profile", profileStr, 0);
            } else if (mode == ActiveEncoderPath::NvencHostNv12) {
                c->pix_fmt = AV_PIX_FMT_NV12;
                av_opt_set(c->priv_data, "preset", "p2", 0);
                av_opt_set(c->priv_data, "tune", "hq", 0);
                av_opt_set(c->priv_data, "rc", "vbr", 0);
                av_opt_set(c->priv_data, "rc-lookahead", "0", 0);
                av_opt_set(c->priv_data, "multipass", "disabled", 0);
                av_opt_set(c->priv_data, "zerolatency", "1", 0);
                if (tryWithProfileOpt) av_opt_set(c->priv_data, "profile", profileStr, 0);
            } else if (mode == ActiveEncoderPath::VaapiHw) {
                AVBufferRef *framesRef = av_hwframe_ctx_alloc(vaapiHwDevCtx);
                if (!framesRef) {
                    avcodec_free_context(&c);
                    return nullptr;
                }
                auto *fc = reinterpret_cast<AVHWFramesContext *>(framesRef->data);
                fc->format = AV_PIX_FMT_VAAPI;
                fc->sw_format = AV_PIX_FMT_NV12;
                fc->width = targetWidth;
                fc->height = targetHeight;
                fc->initial_pool_size = 16;
                if (av_hwframe_ctx_init(framesRef) < 0) {
                    av_buffer_unref(&framesRef);
                    avcodec_free_context(&c);
                    return nullptr;
                }
                c->pix_fmt = AV_PIX_FMT_VAAPI;
                c->hw_frames_ctx = framesRef;
                if (tryWithProfileOpt) av_opt_set(c->priv_data, "profile", profileStr, 0);
            } else if (mode == ActiveEncoderPath::QsvHostNv12) {
                c->pix_fmt = AV_PIX_FMT_NV12;
                av_opt_set(c->priv_data, "preset", "fast", 0);
                if (tryWithProfileOpt) av_opt_set(c->priv_data, "profile", profileStr, 0);
            } else {
                c->pix_fmt = AV_PIX_FMT_YUV420P;
                c->thread_count = 0;
                av_opt_set(c->priv_data, "preset", "fast", 0);
                if (tryWithProfileOpt) av_opt_set(c->priv_data, "profile", profileStr, 0);
            }

            if (avcodec_open2(c, codec, nullptr) < 0) {
                avcodec_free_context(&c);
                return nullptr;
            }
            return c;
        };

        AVCodecContext *opened = openOnce(true);
        if (!opened) opened = openOnce(false);
        if (!opened) return false;
        encCtx = opened;
        return true;
    };

    bool encOpened = false;
    // Pass 1: Try all hardware encoders across the FPS ladder before falling back to CPU libx264
    for (int tryFps : fpsLadder) {
        if (warpEngine->supportsZeroCopyCudaFrames() && hasCudaDevice && nvencCodec &&
            tryOpenEncoder(ActiveEncoderPath::NvencCudaZeroCopy, tryFps)) {
            outputFps = tryFps;
            activeEncoderPath = ActiveEncoderPath::NvencCudaZeroCopy;
            activeEncoderLabel = QStringLiteral("NVENC");
            encOpened = true;
            break;
        }
        if (nvencCodec && tryOpenEncoder(ActiveEncoderPath::NvencHostNv12, tryFps)) {
            outputFps = tryFps;
            activeEncoderPath = ActiveEncoderPath::NvencHostNv12;
            activeEncoderLabel = QStringLiteral("NVENC");
            encOpened = true;
            break;
        }
        if (vaapiCodec && !vaapiRenderNode.isEmpty() &&
            tryOpenEncoder(ActiveEncoderPath::VaapiHw, tryFps)) {
            outputFps = tryFps;
            activeEncoderPath = ActiveEncoderPath::VaapiHw;
            activeEncoderLabel = QStringLiteral("VA-API");
            encOpened = true;
            break;
        }
        if (qsvCodec && tryOpenEncoder(ActiveEncoderPath::QsvHostNv12, tryFps)) {
            outputFps = tryFps;
            activeEncoderPath = ActiveEncoderPath::QsvHostNv12;
            activeEncoderLabel = QStringLiteral("QSV");
            encOpened = true;
            break;
        }
    }
    // Pass 2: Portable CPU libx264 fallback when no hardware encoder succeeded or PURRMO_FORCE_ENCODER=x264
    if (!encOpened && x264Codec) {
        for (int tryFps : fpsLadder) {
            if (tryOpenEncoder(ActiveEncoderPath::Libx264, tryFps)) {
                outputFps = tryFps;
                activeEncoderPath = ActiveEncoderPath::Libx264;
                activeEncoderLabel = QStringLiteral("x264");
                encOpened = true;
                break;
            }
        }
    }
    if (!encOpened || !encCtx) {
        return failCleanup(QStringLiteral("Failed to configure H.264 encoder for %1\u00D7%2.").arg(targetWidth).arg(targetHeight));
    }

    if (activeEncoderPath == ActiveEncoderPath::VaapiHw) {
        vaapiStagingNv12 = av_frame_alloc();
        vaapiStagingNv12->format = AV_PIX_FMT_NV12;
        vaapiStagingNv12->width = targetWidth;
        vaapiStagingNv12->height = targetHeight;
        if (av_frame_get_buffer(vaapiStagingNv12, 32) < 0) {
            return failCleanup(QStringLiteral("Failed to allocate VA-API NV12 transfer staging frame."));
        }
    }

    AVStream *outVStream = avformat_new_stream(outFmt, nullptr);
    if (!outVStream || avcodec_parameters_from_context(outVStream->codecpar, encCtx) < 0) {
        return failCleanup(QStringLiteral("Failed to copy encoder parameters to MP4 stream."));
    }
    outVStream->time_base = encCtx->time_base;

    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&outFmt->pb, targetPath.toUtf8().constData(), AVIO_FLAG_WRITE) < 0) {
            return failCleanup(QStringLiteral("Failed to open output MP4 file for writing."));
        }
    }
    AVDictionary *muxOpts = nullptr;
    if (!willIncludeAudio) {
        av_dict_set(&muxOpts, "movflags", "+faststart", 0);
    }
    if (avformat_write_header(outFmt, willIncludeAudio ? nullptr : &muxOpts) < 0) {
        av_dict_free(&muxOpts);
        return failCleanup(QStringLiteral("Failed to write MP4 header."));
    }
    av_dict_free(&muxOpts);

    // Open video decoder (NVIDIA NVDEC CUDA zero-copy when CUDA active, fast multi-thread SW decode otherwise)
    const AVCodec *decCodec = avcodec_find_decoder(vStream->codecpar->codec_id);
    if (!decCodec) {
        return failCleanup(QStringLiteral("Unsupported input video codec."));
    }

    bool usingNvdec = false;
#if PURRMO_HAS_CUDA
    if (hasCudaDevice && cudaHwDevCtx && isCodecHwDecodeFriendly(vStream->codecpar->codec_id)) {
        decCtx = avcodec_alloc_context3(decCodec);
        if (decCtx && avcodec_parameters_to_context(decCtx, vStream->codecpar) >= 0) {
            decCtx->hw_device_ctx = av_buffer_ref(cudaHwDevCtx);
            decCtx->get_format = getCudaHwFormat;
            if (avcodec_open2(decCtx, decCodec, nullptr) >= 0) {
                usingNvdec = true;
            } else {
                avcodec_free_context(&decCtx);
            }
        }
    }
#endif
    if (!usingNvdec) {
        decCtx = avcodec_alloc_context3(decCodec);
        if (!decCtx || avcodec_parameters_to_context(decCtx, vStream->codecpar) < 0) {
            return failCleanup(QStringLiteral("Unable to initialize video decoder."));
        }
        decCtx->thread_count = 0;
        if (avcodec_open2(decCtx, decCodec, nullptr) < 0) {
            return failCleanup(QStringLiteral("Unable to open video decoder."));
        }
    }

    void *externalNvdecStream = nullptr;
#if PURRMO_HAS_CUDA
    if (usingNvdec && cudaHwDevCtx) {
        const auto *hwDev = reinterpret_cast<const AVHWDeviceContext *>(cudaHwDevCtx->data);
        if (hwDev && hwDev->hwctx) {
            const auto *cudaDev = static_cast<const AVCUDADeviceContext *>(hwDev->hwctx);
            externalNvdecStream = cudaDev->stream;
        }
    }
#endif

    const qint64 trimDurationMs = std::max<qint64>(300, request.trimEndMs - request.trimStartMs);
    const int estimatedSourceFrames = std::max(2, static_cast<int>(std::llround((trimDurationMs / 1000.0) * sourceFps)));
    FrameRateScheduler frameScheduler(speedPresetInfo(request.speedPreset).factor, outputFps);
    RenderProgressTracker progressTracker(request.trimStartMs, request.trimEndMs, willIncludeAudio);
    QString frameFailureDetail;

    const QString modeBadge = [&]() {
        const auto sp = speedPresetInfo(request.speedPreset);
        if (sp.isFpsBoostOnly) return QStringLiteral("%1fps Boost").arg(outputFps);
        if (outputFps != sourceFps) return QStringLiteral("%1 \u00B7 %2fps").arg(sp.label).arg(outputFps);
        return sp.label;
    }();

    if (onProgress) {
        RenderProgress initProg;
        initProg.fraction = 0.0f;
        initProg.currentSourceFrame = 0;
        initProg.estimatedSourceFrames = estimatedSourceFrames;
        initProg.generatedOutputFrames = 0;
        initProg.stageLabel = QStringLiteral("Warming up %1\u00D7%2 \u00B7 %3fps %4 + %5\u2026")
                                  .arg(targetWidth)
                                  .arg(targetHeight)
                                  .arg(outputFps)
                                  .arg(warpEngine->backendShortTag(), activeEncoderLabel);
        initProg.elapsedMs = std::max<qint64>(0, elapsedTimer.elapsed());
        onProgress(initProg);
    }

    const qint64 startUs = request.trimStartMs * 1000LL;
    const qint64 endUs = request.trimEndMs * 1000LL;
    if (startUs > 0) {
        const int64_t seekTs = av_rescale_q(startUs, AVRational{1, AV_TIME_BASE}, vStream->time_base);
        av_seek_frame(inFmt, videoIdx, seekTs, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(decCtx);
    }

    bool hasPrevFrame = false;
    qint64 firstVideoSrcPtsUs = -1;
    qint64 lastVideoSrcPtsUs = -1;
    int sourceFramesProcessed = 0;
    int outputFrameCount = 0;
    qint64 lastEncPts = -1;
    bool decodeDone = false;

    auto drainVideoEncoder = [&](bool eof) -> bool {
        if (eof) avcodec_send_frame(encCtx, nullptr);
        while (true) {
            const int rc = avcodec_receive_packet(encCtx, outPkt);
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) break;
            if (rc < 0) {
                frameFailureDetail = QStringLiteral("Encoder error (%1): %2").arg(rc).arg(avErrString(rc));
                return false;
            }
            av_packet_rescale_ts(outPkt, encCtx->time_base, outVStream->time_base);
            outPkt->stream_index = outVStream->index;
            const int writeRc = av_interleaved_write_frame(outFmt, outPkt);
            av_packet_unref(outPkt);
            if (writeRc < 0) {
                if (writeRc == AVERROR(ENOSPC)) {
                    frameFailureDetail = QStringLiteral(
                        "Ran out of disk space while writing output MP4 at %1 frames (~%2). Free disk space or use Compact / Full HD quality.")
                        .arg(outputFrameCount)
                        .arg(modeBadge);
                } else {
                    frameFailureDetail = QStringLiteral("MP4 mux write error (%1): %2").arg(writeRc).arg(avErrString(writeRc));
                }
                return false;
            }
        }
        return true;
    };

    auto encodeWarpedFrame = [&](float t, qint64 presentationTimeUs) -> bool {
        av_frame_unref(encFrame);
        if (activeEncoderPath == ActiveEncoderPath::NvencCudaZeroCopy) {
            int bufRc = av_hwframe_get_buffer(encCtx->hw_frames_ctx, encFrame, 0);
            if (bufRc < 0) {
                if (!drainVideoEncoder(false)) return false;
                bufRc = av_hwframe_get_buffer(encCtx->hw_frames_ctx, encFrame, 0);
                if (bufRc < 0) {
                    frameFailureDetail = QStringLiteral("Failed to allocate CUDA NVENC frame (%1): %2").arg(bufRc).arg(avErrString(bufRc));
                    return false;
                }
            }
            if (!warpEngine->warpFrameToCudaNv12(
                    t, encFrame->data[0], encFrame->linesize[0],
                    encFrame->data[1], encFrame->linesize[1])) {
                frameFailureDetail = warpEngine->lastError().isEmpty()
                                         ? QStringLiteral("CUDA frame warp failed.")
                                         : warpEngine->lastError();
                return false;
            }
        } else if (activeEncoderPath == ActiveEncoderPath::VaapiHw) {
            av_frame_make_writable(vaapiStagingNv12);
            if (!warpEngine->warpFrameToHostNv12(
                    t, vaapiStagingNv12->data[0], vaapiStagingNv12->linesize[0],
                    vaapiStagingNv12->data[1], vaapiStagingNv12->linesize[1])) {
                frameFailureDetail = warpEngine->lastError().isEmpty()
                                         ? QStringLiteral("Frame warp to VA-API NV12 failed.")
                                         : warpEngine->lastError();
                return false;
            }
            int bufRc = av_hwframe_get_buffer(encCtx->hw_frames_ctx, encFrame, 0);
            if (bufRc < 0) {
                if (!drainVideoEncoder(false)) return false;
                bufRc = av_hwframe_get_buffer(encCtx->hw_frames_ctx, encFrame, 0);
                if (bufRc < 0) {
                    frameFailureDetail = QStringLiteral("Failed to allocate VA-API surface (%1): %2").arg(bufRc).arg(avErrString(bufRc));
                    return false;
                }
            }
            const int trRc = av_hwframe_transfer_data(encFrame, vaapiStagingNv12, 0);
            if (trRc < 0) {
                frameFailureDetail = QStringLiteral("Failed to upload frame to VA-API surface (%1): %2").arg(trRc).arg(avErrString(trRc));
                return false;
            }
        } else if (activeEncoderPath == ActiveEncoderPath::NvencHostNv12 ||
                   activeEncoderPath == ActiveEncoderPath::QsvHostNv12) {
            encFrame->format = AV_PIX_FMT_NV12;
            encFrame->width = targetWidth;
            encFrame->height = targetHeight;
            const int bufRc = av_frame_get_buffer(encFrame, 32);
            if (bufRc < 0) {
                frameFailureDetail = QStringLiteral("Failed to allocate NV12 encode frame (%1): %2").arg(bufRc).arg(avErrString(bufRc));
                return false;
            }
            if (!warpEngine->warpFrameToHostNv12(
                    t, encFrame->data[0], encFrame->linesize[0],
                    encFrame->data[1], encFrame->linesize[1])) {
                frameFailureDetail = warpEngine->lastError().isEmpty()
                                         ? QStringLiteral("Frame warp to host NV12 failed.")
                                         : warpEngine->lastError();
                return false;
            }
        } else {
            encFrame->format = AV_PIX_FMT_YUV420P;
            encFrame->width = targetWidth;
            encFrame->height = targetHeight;
            const int bufRc = av_frame_get_buffer(encFrame, 32);
            if (bufRc < 0) {
                frameFailureDetail = QStringLiteral("Failed to allocate YUV420P encode frame (%1): %2").arg(bufRc).arg(avErrString(bufRc));
                return false;
            }
            if (!warpEngine->warpFrameToHostYuv420P(
                    t,
                    encFrame->data[0], encFrame->linesize[0],
                    encFrame->data[1], encFrame->linesize[1],
                    encFrame->data[2], encFrame->linesize[2])) {
                frameFailureDetail = warpEngine->lastError().isEmpty()
                                         ? QStringLiteral("Frame warp to host YUV420P failed.")
                                         : warpEngine->lastError();
                return false;
            }
        }

        qint64 encPts = av_rescale_q(presentationTimeUs, AVRational{1, AV_TIME_BASE}, encCtx->time_base);
        if (lastEncPts >= 0 && encPts <= lastEncPts) encPts = lastEncPts + 1;
        lastEncPts = encPts;
        encFrame->pts = encPts;

        int sendRc = avcodec_send_frame(encCtx, encFrame);
        if (sendRc == AVERROR(EAGAIN)) {
            if (!drainVideoEncoder(false)) return false;
            sendRc = avcodec_send_frame(encCtx, encFrame);
        }
        if (sendRc < 0) {
            frameFailureDetail = QStringLiteral("%1 encode submission failed (%2): %3")
                                     .arg(activeEncoderLabel)
                                     .arg(sendRc)
                                     .arg(avErrString(sendRc));
            return false;
        }
        outputFrameCount++;
        return drainVideoEncoder(false);
    };

    auto uploadDecodedFrame = [&](AVFrame *f, bool isFirst, bool computeFlow) -> bool {
#if PURRMO_HAS_CUDA
        if (f->format == AV_PIX_FMT_CUDA && f->hw_frames_ctx && warpEngine->supportsZeroCopyCudaFrames()) {
            if (externalNvdecStream && !warpEngine->waitForExternalCudaStream(externalNvdecStream)) {
                frameFailureDetail = warpEngine->lastError().isEmpty()
                                         ? QStringLiteral("NVDEC stream sync failed.")
                                         : warpEngine->lastError();
                return false;
            }
            const auto *hwFc = reinterpret_cast<const AVHWFramesContext *>(f->hw_frames_ctx->data);
            const bool isP010 = (hwFc->sw_format == AV_PIX_FMT_P010LE);
            const bool ok = isFirst
                                ? warpEngine->uploadFirstFrameFromCudaNv12(
                                      f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->width, f->height, isP010)
                                : warpEngine->advanceAndUploadFromCudaNv12(
                                      f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->width, f->height, isP010, computeFlow);
            if (!ok) {
                frameFailureDetail = warpEngine->lastError().isEmpty()
                                         ? QStringLiteral("CUDA optical flow upload failed on NVDEC frame.")
                                         : warpEngine->lastError();
            }
            return ok;
        }
#endif

        if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) {
            const bool ok = isFirst
                                ? warpEngine->uploadFirstFrameFromHostYuv420P(
                                      f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->data[2], f->linesize[2],
                                      f->width, f->height)
                                : warpEngine->advanceAndUploadFromHostYuv420P(
                                      f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->data[2], f->linesize[2],
                                      f->width, f->height, computeFlow);
            if (!ok) {
                frameFailureDetail = warpEngine->lastError().isEmpty()
                                         ? QStringLiteral("%1 optical flow failed on YUV420P frame.").arg(warpEngine->backendShortTag())
                                         : warpEngine->lastError();
            }
            return ok;
        }

        if (f->format == AV_PIX_FMT_NV12) {
            const bool ok = isFirst
                                ? warpEngine->uploadFirstFrameFromHostNv12(
                                      f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->width, f->height)
                                : warpEngine->advanceAndUploadFromHostNv12(
                                      f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->width, f->height, computeFlow);
            if (!ok) {
                frameFailureDetail = warpEngine->lastError().isEmpty()
                                         ? QStringLiteral("%1 optical flow failed on NV12 frame.").arg(warpEngine->backendShortTag())
                                         : warpEngine->lastError();
            }
            return ok;
        }

        // Convert exotic pixel formats (e.g., 10-bit software or YUV422) or handle mid-stream format change
        if (!swsToYuv420 || f->width != swsInW || f->height != swsInH || f->format != swsInFmt) {
            sws_freeContext(swsToYuv420);
            swsToYuv420 = sws_getContext(
                f->width, f->height, static_cast<AVPixelFormat>(f->format),
                workWidth, workHeight, AV_PIX_FMT_YUV420P,
                SWS_BILINEAR, nullptr, nullptr, nullptr);
            swsInW = f->width;
            swsInH = f->height;
            swsInFmt = f->format;
            if (!yuv420TmpFrame) {
                yuv420TmpFrame = av_frame_alloc();
                yuv420TmpFrame->format = AV_PIX_FMT_YUV420P;
                yuv420TmpFrame->width = workWidth;
                yuv420TmpFrame->height = workHeight;
                av_frame_get_buffer(yuv420TmpFrame, 32);
            }
        }
        if (!swsToYuv420 || !yuv420TmpFrame) {
            frameFailureDetail = QStringLiteral("Failed to convert decoded pixel format (%1) to YUV420P.").arg(f->format);
            return false;
        }
        av_frame_make_writable(yuv420TmpFrame);
        sws_scale(swsToYuv420, f->data, f->linesize, 0, f->height, yuv420TmpFrame->data, yuv420TmpFrame->linesize);
        const bool ok = isFirst
                            ? warpEngine->uploadFirstFrameFromHostYuv420P(
                                  yuv420TmpFrame->data[0], yuv420TmpFrame->linesize[0],
                                  yuv420TmpFrame->data[1], yuv420TmpFrame->linesize[1],
                                  yuv420TmpFrame->data[2], yuv420TmpFrame->linesize[2],
                                  workWidth, workHeight)
                            : warpEngine->advanceAndUploadFromHostYuv420P(
                                  yuv420TmpFrame->data[0], yuv420TmpFrame->linesize[0],
                                  yuv420TmpFrame->data[1], yuv420TmpFrame->linesize[1],
                                  yuv420TmpFrame->data[2], yuv420TmpFrame->linesize[2],
                                  workWidth, workHeight, computeFlow);
        if (!ok) {
            frameFailureDetail = warpEngine->lastError().isEmpty()
                                     ? QStringLiteral("%1 optical flow failed after color conversion.").arg(warpEngine->backendShortTag())
                                     : warpEngine->lastError();
        }
        return ok;
    };

    auto processDecodedFrame = [&](AVFrame *f) -> bool {
        if (isCancelled.load()) return false;
        const qint64 rawTs = (f->best_effort_timestamp != AV_NOPTS_VALUE) ? f->best_effort_timestamp : f->pts;
        qint64 ptsUs = (rawTs != AV_NOPTS_VALUE)
                           ? av_rescale_q(rawTs, vStream->time_base, AVRational{1, AV_TIME_BASE})
                           : (lastVideoSrcPtsUs >= 0 ? lastVideoSrcPtsUs + (1'000'000LL / sourceFps) : startUs);

        if (ptsUs > endUs + 5'000) {
            decodeDone = true;
            return true;
        }
        if (ptsUs < startUs - 5'000) {
            return true;
        }

        if (!hasPrevFrame) {
            firstVideoSrcPtsUs = ptsUs;
            lastVideoSrcPtsUs = ptsUs;
            const auto first = frameScheduler.onFirstSourceFrame(ptsUs);
            if (!uploadDecodedFrame(f, true, false)) return false;
            if (!encodeWarpedFrame(first.t, first.presentationTimeUs)) return false;
            hasPrevFrame = true;
            sourceFramesProcessed = 1;
        } else {
            if (ptsUs > lastVideoSrcPtsUs) lastVideoSrcPtsUs = ptsUs;
            const auto scheduledFrames = frameScheduler.onNextSourceFrame(ptsUs);
            const bool needFlow = FrameRateScheduler::requiresOpticalFlow(scheduledFrames);
            if (!uploadDecodedFrame(f, false, needFlow)) return false;
            for (const auto &scheduled : scheduledFrames) {
                if (isCancelled.load()) return false;
                if (!encodeWarpedFrame(scheduled.t, scheduled.presentationTimeUs)) return false;
            }
            sourceFramesProcessed++;
        }

        if (onProgress) {
            const qint64 elapsedMs = std::max<qint64>(1, elapsedTimer.elapsed());
            const float liveFps = (static_cast<float>(outputFrameCount) * 1000.0f) / static_cast<float>(elapsedMs);
            const auto tracked = progressTracker.onVideoFrame(
                ptsUs, sourceFramesProcessed, estimatedSourceFrames, elapsedMs);

            RenderProgress prog;
            prog.fraction = tracked.fraction;
            prog.currentSourceFrame = sourceFramesProcessed;
            prog.estimatedSourceFrames = estimatedSourceFrames;
            prog.generatedOutputFrames = outputFrameCount;
            prog.stageLabel = QStringLiteral("%1\u00D7%2 \u00B7 Frame %3 (%4)")
                                  .arg(targetWidth)
                                  .arg(targetHeight)
                                  .arg(outputFrameCount)
                                  .arg(modeBadge);
            prog.currentFps = liveFps;
            prog.elapsedMs = elapsedMs;
            prog.estimatedRemainingMs = tracked.estimatedRemainingMs;
            onProgress(prog);
        }

        if (ptsUs >= endUs) {
            decodeDone = true;
        }
        return true;
    };

    while (!decodeDone) {
        if (isCancelled.load()) {
            return failCleanup(QStringLiteral("Render cancelled."));
        }
        const int readRc = av_read_frame(inFmt, inPkt);
        if (readRc < 0) {
            break;
        }
        if (inPkt->stream_index == videoIdx) {
            int decSendRc = avcodec_send_packet(decCtx, inPkt);
            if (decSendRc == AVERROR(EAGAIN)) {
                while (!decodeDone && avcodec_receive_frame(decCtx, decFrame) >= 0) {
                    if (!processDecodedFrame(decFrame)) {
                        av_packet_unref(inPkt);
                        return failCleanup(isCancelled.load()
                                               ? QStringLiteral("Render cancelled.")
                                               : (frameFailureDetail.isEmpty()
                                                      ? QStringLiteral("GPU frame render failed.")
                                                      : frameFailureDetail));
                    }
                    av_frame_unref(decFrame);
                }
                decSendRc = avcodec_send_packet(decCtx, inPkt);
            }
            if (decSendRc >= 0) {
                while (!decodeDone && avcodec_receive_frame(decCtx, decFrame) >= 0) {
                    if (!processDecodedFrame(decFrame)) {
                        av_packet_unref(inPkt);
                        return failCleanup(isCancelled.load()
                                               ? QStringLiteral("Render cancelled.")
                                               : (frameFailureDetail.isEmpty()
                                                      ? QStringLiteral("GPU frame render failed.")
                                                      : frameFailureDetail));
                    }
                    av_frame_unref(decFrame);
                }
            }
        }
        av_packet_unref(inPkt);
    }

    if (!decodeDone && !isCancelled.load()) {
        avcodec_send_packet(decCtx, nullptr);
        while (!decodeDone && avcodec_receive_frame(decCtx, decFrame) >= 0) {
            if (!processDecodedFrame(decFrame)) {
                return failCleanup(isCancelled.load()
                                       ? QStringLiteral("Render cancelled.")
                                       : (frameFailureDetail.isEmpty()
                                              ? QStringLiteral("GPU frame render failed.")
                                              : frameFailureDetail));
            }
            av_frame_unref(decFrame);
        }
    }

    if (outputFrameCount < 2) {
        return failCleanup(QStringLiteral("Not enough frames decoded in the selected trim window."));
    }

    if (!drainVideoEncoder(true)) {
        return failCleanup(frameFailureDetail.isEmpty()
                               ? QStringLiteral("Failed to flush hardware encoder.")
                               : frameFailureDetail);
    }
    const int trailerRc = av_write_trailer(outFmt);
    if (trailerRc < 0) {
        return failCleanup(trailerRc == AVERROR(ENOSPC)
                               ? QStringLiteral("Out of disk space finalizing MP4 container.")
                               : QStringLiteral("Failed to finalize MP4 trailer (%1): %2").arg(trailerRc).arg(avErrString(trailerRc)));
    }

    // Tear down video codecs/containers cleanly before audio pass
    warpEngine.reset();
    av_packet_free(&inPkt);
    av_packet_free(&outPkt);
    av_frame_free(&decFrame);
    av_frame_free(&yuv420TmpFrame);
    av_frame_free(&vaapiStagingNv12);
    av_frame_free(&encFrame);
    sws_freeContext(swsToYuv420);
    if (!(outFmt->oformat->flags & AVFMT_NOFILE) && outFmt->pb) avio_closep(&outFmt->pb);
    avformat_free_context(outFmt);
    outFmt = nullptr;
    avcodec_free_context(&encCtx);
    avcodec_free_context(&decCtx);
    av_buffer_unref(&vaapiHwDevCtx);
    av_buffer_unref(&cudaHwDevCtx);
    avformat_close_input(&inFmt);

    const qint64 videoOriginPtsUs = (firstVideoSrcPtsUs >= 0) ? firstVideoSrcPtsUs : startUs;
    const qint64 videoEndPtsUs = (lastVideoSrcPtsUs > videoOriginPtsUs) ? lastVideoSrcPtsUs : endUs;
    const qint64 actualVideoDurationUs = std::max(
        frameScheduler.totalScheduledDurationUs(),
        (static_cast<qint64>(outputFrameCount) * 1'000'000LL) / static_cast<qint64>(outputFps));

    if (willIncludeAudio && !isCancelled.load()) {
        auto emitAudioProgress = [&](float audioRatio, const QString &label) {
            if (!onProgress) return;
            const qint64 elapsedNow = std::max<qint64>(1, elapsedTimer.elapsed());
            const auto tracked = progressTracker.onAudioStage(audioRatio, elapsedNow);
            RenderProgress p;
            p.fraction = tracked.fraction;
            p.currentSourceFrame = sourceFramesProcessed;
            p.estimatedSourceFrames = std::max(sourceFramesProcessed, estimatedSourceFrames);
            p.generatedOutputFrames = outputFrameCount;
            p.stageLabel = label;
            p.currentFps = (static_cast<float>(outputFrameCount) * 1000.0f) / static_cast<float>(elapsedNow);
            p.elapsedMs = elapsedNow;
            p.estimatedRemainingMs = tracked.estimatedRemainingMs;
            onProgress(p);
        };

        bool audioMerged = false;
        if (speedPresetInfo(request.speedPreset).isFpsBoostOnly) {
            emitAudioProgress(0.0f, QStringLiteral("Keeping original soundtrack in sync\u2026"));
            audioMerged = muxVideoWithPassthroughAudio(
                request.inputPath, videoTempPath, request.outputFilePath,
                videoOriginPtsUs, actualVideoDurationUs, isCancelled,
                [&](float r) {
                    emitAudioProgress(r, QStringLiteral("Frame-locking audio & %1fps video\u2026").arg(outputFps));
                });
            if (!audioMerged && !isCancelled.load()) {
                // Source audio wasn't AAC/MP3 (e.g. Opus/Vorbis/PCM) — transcode cleanly at 1.0x speed
                audioMerged = muxVideoWithSlowMoAudio(
                    request.inputPath, videoTempPath, request.outputFilePath,
                    videoOriginPtsUs, videoEndPtsUs, actualVideoDurationUs,
                    1.0f, true, isCancelled,
                    [&](float r) {
                        emitAudioProgress(r, QStringLiteral("Frame-locking audio & %1fps video\u2026").arg(outputFps));
                    });
            }
        } else {
            emitAudioProgress(0.0f, QStringLiteral("Stretching slow-mo soundtrack\u2026"));
            audioMerged = muxVideoWithSlowMoAudio(
                request.inputPath, videoTempPath, request.outputFilePath,
                videoOriginPtsUs, videoEndPtsUs, actualVideoDurationUs,
                speedPresetInfo(request.speedPreset).factor, false, isCancelled,
                [&](float r) {
                    const QString lbl = (r < 0.75f)
                                            ? QStringLiteral("Stretching slow-mo soundtrack\u2026")
                                            : QStringLiteral("Frame-locking soundtrack & %1fps video\u2026").arg(outputFps);
                    emitAudioProgress(r, lbl);
                });
        }

        if (!audioMerged && !isCancelled.load()) {
            QFile::remove(request.outputFilePath);
            if (!QFile::rename(videoTempPath, request.outputFilePath)) {
                QFile::copy(videoTempPath, request.outputFilePath);
                QFile::remove(videoTempPath);
            }
        } else {
            QFile::remove(videoTempPath);
        }
    }

    if (isCancelled.load()) {
        QFile::remove(request.outputFilePath);
        QFile::remove(videoTempPath);
        if (outError) *outError = QStringLiteral("Render cancelled.");
        return RenderResult{};
    }

    const qint64 finalizeElapsedMs = std::max<qint64>(1, elapsedTimer.elapsed());
    if (onProgress) {
        const auto fin = progressTracker.onFinalizing(finalizeElapsedMs);
        RenderProgress p;
        p.fraction = fin.fraction;
        p.currentSourceFrame = sourceFramesProcessed;
        p.estimatedSourceFrames = std::max(sourceFramesProcessed, estimatedSourceFrames);
        p.generatedOutputFrames = outputFrameCount;
        p.stageLabel = QStringLiteral("Saving MP4 & preview thumbnail\u2026");
        p.currentFps = (static_cast<float>(outputFrameCount) * 1000.0f) / static_cast<float>(finalizeElapsedMs);
        p.elapsedMs = finalizeElapsedMs;
        p.estimatedRemainingMs = fin.estimatedRemainingMs;
        onProgress(p);
    }

    const QString thumbPath = MediaExportHelper::saveThumbnailForVideo(
        request.outputFilePath, request.thumbnailFilePath);
    const qint64 outputDurationMs = std::max<qint64>(
        300, (static_cast<qint64>(outputFrameCount) * 1000LL) / static_cast<qint64>(outputFps));
    const qint64 totalElapsedMs = std::max<qint64>(1, elapsedTimer.elapsed());
    const float avgRenderFps = (static_cast<float>(outputFrameCount) * 1000.0f) / static_cast<float>(totalElapsedMs);

    if (onProgress) {
        const auto done = progressTracker.onCompleted();
        RenderProgress p;
        p.fraction = done.fraction;
        p.currentSourceFrame = sourceFramesProcessed;
        p.estimatedSourceFrames = std::max(sourceFramesProcessed, estimatedSourceFrames);
        p.generatedOutputFrames = outputFrameCount;
        p.stageLabel = QStringLiteral("Purr-fect! Ready to watch");
        p.currentFps = avgRenderFps;
        p.elapsedMs = totalElapsedMs;
        p.estimatedRemainingMs = done.estimatedRemainingMs;
        onProgress(p);
    }

    result.outputFilePath = request.outputFilePath;
    result.thumbnailPath = thumbPath;
    result.outputWidth = targetWidth;
    result.outputHeight = targetHeight;
    result.fps = outputFps;
    result.requestedFps = requestedFps;
    result.originalTrimDurationMs = trimDurationMs;
    result.outputDurationMs = outputDurationMs;
    result.totalOutputFrames = outputFrameCount;
    result.renderElapsedMs = totalElapsedMs;
    result.averageRenderFps = avgRenderFps;
    return result;
}

} // namespace purrmo
