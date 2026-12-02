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

struct PreparedPacket {
    std::vector<uint8_t> data;
    qint64 ptsUs = 0;
    qint64 durationUs = 0;
    bool isKey = false;
};

constexpr const char *kDefaultAssHeader =
    "[Script Info]\n"
    "ScriptType: v4.00+\n"
    "PlayResX: 384\n"
    "PlayResY: 288\n\n"
    "[V4+ Styles]\n"
    "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, "
    "Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, "
    "Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
    "Style: Default,Arial,18,&Hffffff,&Hffffff,&H0,&H0,0,0,0,0,100,100,0,0,1,1,0,2,10,10,10,0\n\n"
    "[Events]\n"
    "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";

bool isMp4PassthroughAudioCodec(AVCodecID id) {
    return id == AV_CODEC_ID_AAC ||
           id == AV_CODEC_ID_MP3 ||
           id == AV_CODEC_ID_AC3 ||
           id == AV_CODEC_ID_EAC3 ||
           id == AV_CODEC_ID_ALAC;
}

bool isTextSubtitleCodec(AVCodecID id) {
    if (id == AV_CODEC_ID_MOV_TEXT ||
        id == AV_CODEC_ID_SUBRIP ||
        id == AV_CODEC_ID_SRT ||
        id == AV_CODEC_ID_ASS ||
        id == AV_CODEC_ID_SSA ||
        id == AV_CODEC_ID_WEBVTT ||
        id == AV_CODEC_ID_TEXT) {
        return true;
    }
    if (const AVCodecDescriptor *desc = avcodec_descriptor_get(id)) {
        return (desc->props & AV_CODEC_PROP_TEXT_SUB) != 0;
    }
    return false;
}

void copyStreamMetadataAndDisposition(AVStream *dst, const AVStream *src, const char *defaultHandler) {
    if (!dst || !src) return;
    dst->disposition = src->disposition;
    const char *keys[] = {"language", "title", "handler_name"};
    for (const char *k : keys) {
        if (const AVDictionaryEntry *e = av_dict_get(src->metadata, k, nullptr, 0)) {
            av_dict_set(&dst->metadata, k, e->value, 0);
        }
    }
    if (!av_dict_get(dst->metadata, "handler_name", nullptr, 0) && defaultHandler) {
        av_dict_set(&dst->metadata, "handler_name", defaultHandler, 0);
    }
}

struct MuxTrackState {
    enum class Kind {
        AudioPassthrough,
        AudioEncode,
        SubtitleToMovText
    };

    int srcStreamIndex = -1;
    AVStream *inStream = nullptr;
    Kind kind = Kind::AudioPassthrough;
    AVCodecParameters *outParams = nullptr;
    AVRational outPreferredTimeBase{1, AV_TIME_BASE};
    const char *handlerName = "SoundHandler";

    // Runtime decoders/encoders (released once track packets are gathered)
    AVCodecContext *dec = nullptr;
    AVCodecContext *enc = nullptr;
    SwrContext *swrToS16 = nullptr;
    SwrContext *swrToFltp = nullptr;
    AVFrame *decFrame = nullptr;
    AVFrame *encAudioFrame = nullptr;

    // Audio passthrough / transcode state
    qint64 lastAudioPtsUs = -1;
    int sampleRate = 48000;
    int channels = 2;
    int encFrameSize = 1024;
    double srcStepPerOutFrame = 1.0;
    double readPosInBuf = 0.0;
    qint64 totalOutAudioFrames = 0;
    qint64 maxOutAudioFrames = 0;
    qint64 nextEncAudioPtsSamples = 0;
    std::vector<int16_t> pcmBuf;
    size_t pcmHeadFrames = 0;
    std::vector<int16_t> outS16Chunk;

    std::vector<PreparedPacket> packets;
    size_t muxCursor = 0;
    AVStream *outStream = nullptr;
    qint64 lastOutPts = -1;

    MuxTrackState() = default;
    MuxTrackState(const MuxTrackState &) = delete;
    MuxTrackState &operator=(const MuxTrackState &) = delete;
    MuxTrackState(MuxTrackState &&other) noexcept { *this = std::move(other); }
    MuxTrackState &operator=(MuxTrackState &&other) noexcept {
        if (this == &other) return *this;
        releaseCodecs();
        if (outParams) avcodec_parameters_free(&outParams);
        srcStreamIndex = other.srcStreamIndex;
        inStream = other.inStream;
        kind = other.kind;
        outParams = other.outParams;
        other.outParams = nullptr;
        outPreferredTimeBase = other.outPreferredTimeBase;
        handlerName = other.handlerName;
        dec = other.dec; other.dec = nullptr;
        enc = other.enc; other.enc = nullptr;
        swrToS16 = other.swrToS16; other.swrToS16 = nullptr;
        swrToFltp = other.swrToFltp; other.swrToFltp = nullptr;
        decFrame = other.decFrame; other.decFrame = nullptr;
        encAudioFrame = other.encAudioFrame; other.encAudioFrame = nullptr;
        lastAudioPtsUs = other.lastAudioPtsUs;
        sampleRate = other.sampleRate;
        channels = other.channels;
        encFrameSize = other.encFrameSize;
        srcStepPerOutFrame = other.srcStepPerOutFrame;
        readPosInBuf = other.readPosInBuf;
        totalOutAudioFrames = other.totalOutAudioFrames;
        maxOutAudioFrames = other.maxOutAudioFrames;
        nextEncAudioPtsSamples = other.nextEncAudioPtsSamples;
        pcmBuf = std::move(other.pcmBuf);
        pcmHeadFrames = other.pcmHeadFrames;
        outS16Chunk = std::move(other.outS16Chunk);
        packets = std::move(other.packets);
        muxCursor = other.muxCursor;
        outStream = other.outStream;
        lastOutPts = other.lastOutPts;
        return *this;
    }

    ~MuxTrackState() {
        releaseCodecs();
        if (outParams) avcodec_parameters_free(&outParams);
    }

    void releaseCodecs() {
        av_frame_free(&decFrame);
        av_frame_free(&encAudioFrame);
        swr_free(&swrToS16);
        swr_free(&swrToFltp);
        avcodec_free_context(&dec);
        avcodec_free_context(&enc);
        pcmBuf.clear();
        pcmBuf.shrink_to_fit();
        outS16Chunk.clear();
        outS16Chunk.shrink_to_fit();
    }

    void encodeOutS16Chunks(bool flushAll, AVPacket *scratchPkt) {
        if (!enc || !swrToFltp || !encAudioFrame) return;
        const size_t step = static_cast<size_t>(encFrameSize) * static_cast<size_t>(channels);
        size_t offsetSamples = 0;

        auto sendSamples = [&](const int16_t *ptr, int frameCount) {
            av_frame_make_writable(encAudioFrame);
            encAudioFrame->nb_samples = frameCount;
            const uint8_t *inPtr[1] = {reinterpret_cast<const uint8_t *>(ptr)};
            swr_convert(swrToFltp, encAudioFrame->data, frameCount, inPtr, frameCount);
            encAudioFrame->pts = nextEncAudioPtsSamples;
            nextEncAudioPtsSamples += frameCount;

            if (avcodec_send_frame(enc, encAudioFrame) >= 0) {
                while (avcodec_receive_packet(enc, scratchPkt) >= 0) {
                    PreparedPacket ab;
                    ab.data.assign(scratchPkt->data, scratchPkt->data + scratchPkt->size);
                    ab.ptsUs = av_rescale_q(scratchPkt->pts, enc->time_base, AVRational{1, AV_TIME_BASE});
                    ab.durationUs = av_rescale_q(scratchPkt->duration, enc->time_base, AVRational{1, AV_TIME_BASE});
                    ab.isKey = (scratchPkt->flags & AV_PKT_FLAG_KEY) != 0;
                    packets.push_back(std::move(ab));
                    av_packet_unref(scratchPkt);
                }
            }
        };

        while (offsetSamples + step <= outS16Chunk.size()) {
            sendSamples(outS16Chunk.data() + offsetSamples, encFrameSize);
            offsetSamples += step;
        }
        if (offsetSamples > 0) {
            outS16Chunk.erase(outS16Chunk.begin(), outS16Chunk.begin() + static_cast<ptrdiff_t>(offsetSamples));
        }

        if (flushAll) {
            if (!outS16Chunk.empty()) {
                const int remFrames = static_cast<int>(outS16Chunk.size() / static_cast<size_t>(channels));
                if (remFrames > 0) {
                    sendSamples(outS16Chunk.data(), remFrames);
                }
                outS16Chunk.clear();
            }
            avcodec_send_frame(enc, nullptr);
            while (avcodec_receive_packet(enc, scratchPkt) >= 0) {
                PreparedPacket ab;
                ab.data.assign(scratchPkt->data, scratchPkt->data + scratchPkt->size);
                ab.ptsUs = av_rescale_q(scratchPkt->pts, enc->time_base, AVRational{1, AV_TIME_BASE});
                ab.durationUs = av_rescale_q(scratchPkt->duration, enc->time_base, AVRational{1, AV_TIME_BASE});
                ab.isKey = (scratchPkt->flags & AV_PKT_FLAG_KEY) != 0;
                packets.push_back(std::move(ab));
                av_packet_unref(scratchPkt);
            }
        }
    }

    void stretchAvailablePcm(bool finalDrain, AVPacket *scratchPkt) {
        const size_t totalFrames = pcmBuf.size() / static_cast<size_t>(channels);
        if (totalFrames <= pcmHeadFrames) return;

        while (totalOutAudioFrames < maxOutAudioFrames) {
            const size_t absIdx0 = pcmHeadFrames + static_cast<size_t>(readPosInBuf);
            if (!finalDrain) {
                if (absIdx0 + 1 >= totalFrames) break;
            } else {
                if (absIdx0 >= totalFrames) break;
            }
            const size_t absIdx1 = std::min(absIdx0 + 1, totalFrames - 1);
            const double floorPos = std::floor(readPosInBuf);
            const float frac = static_cast<float>(readPosInBuf - floorPos);

            for (int ch = 0; ch < channels; ++ch) {
                const float s0 = static_cast<float>(pcmBuf[absIdx0 * static_cast<size_t>(channels) + ch]);
                const float s1 = static_cast<float>(pcmBuf[absIdx1 * static_cast<size_t>(channels) + ch]);
                const int v = static_cast<int>(std::lround(s0 + (s1 - s0) * frac));
                outS16Chunk.push_back(static_cast<int16_t>(std::clamp(v, -32768, 32767)));
            }

            readPosInBuf += srcStepPerOutFrame;
            totalOutAudioFrames++;

            if (outS16Chunk.size() >= static_cast<size_t>(encFrameSize) * static_cast<size_t>(channels) * 2) {
                encodeOutS16Chunks(false, scratchPkt);
            }
        }

        const size_t consumedFrames = static_cast<size_t>(std::max(0.0, std::floor(readPosInBuf)));
        if (consumedFrames > 0) {
            pcmHeadFrames += consumedFrames;
            readPosInBuf -= static_cast<double>(consumedFrames);
        }
        if (pcmHeadFrames >= 8192) {
            const size_t eraseSamples = pcmHeadFrames * static_cast<size_t>(channels);
            pcmBuf.erase(pcmBuf.begin(), pcmBuf.begin() + static_cast<ptrdiff_t>(eraseSamples));
            pcmHeadFrames = 0;
        }
    }
};

bool initAudioEncodeTrack(
    MuxTrackState &track,
    double effSpeed,
    qint64 actualVideoDurationUs) {
    AVStream *inSt = track.inStream;
    const AVCodec *decCodec = avcodec_find_decoder(inSt->codecpar->codec_id);
    if (!decCodec) return false;
    track.dec = avcodec_alloc_context3(decCodec);
    if (!track.dec || avcodec_parameters_to_context(track.dec, inSt->codecpar) < 0 ||
        avcodec_open2(track.dec, decCodec, nullptr) < 0) {
        return false;
    }

    const int sampleRate = std::clamp(track.dec->sample_rate > 0 ? track.dec->sample_rate : 48000, 8000, 192000);
    const int srcCh = track.dec->ch_layout.nb_channels;
    const int preferredCh = (srcCh >= 3 && srcCh <= 6) ? srcCh : std::clamp(srcCh > 0 ? srcCh : 2, 1, 2);

    const AVCodec *encCodec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!encCodec) return false;

    auto tryOpenEnc = [&](int chCount) -> bool {
        AVChannelLayout layout;
        av_channel_layout_default(&layout, chCount);
        AVCodecContext *c = avcodec_alloc_context3(encCodec);
        c->sample_fmt = AV_SAMPLE_FMT_FLTP;
        c->sample_rate = sampleRate;
        c->bit_rate = (chCount > 2) ? 256'000 : 160'000;
        av_channel_layout_copy(&c->ch_layout, &layout);
        c->time_base = AVRational{1, sampleRate};
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        av_channel_layout_uninit(&layout);
        if (avcodec_open2(c, encCodec, nullptr) < 0) {
            avcodec_free_context(&c);
            return false;
        }
        track.enc = c;
        track.channels = chCount;
        return true;
    };

    if (!tryOpenEnc(preferredCh) && (preferredCh == 2 || !tryOpenEnc(2))) {
        return false;
    }

    track.sampleRate = sampleRate;
    track.srcStepPerOutFrame = std::clamp(effSpeed, 0.125, 1.0);
    track.maxOutAudioFrames = std::max<qint64>(
        1, std::llround((static_cast<double>(actualVideoDurationUs) / 1'000'000.0) * static_cast<double>(sampleRate)) +
               (sampleRate / 25));

    swr_alloc_set_opts2(
        &track.swrToS16,
        &track.enc->ch_layout, AV_SAMPLE_FMT_S16, sampleRate,
        &track.dec->ch_layout, track.dec->sample_fmt,
        track.dec->sample_rate > 0 ? track.dec->sample_rate : sampleRate,
        0, nullptr);
    swr_alloc_set_opts2(
        &track.swrToFltp,
        &track.enc->ch_layout, track.enc->sample_fmt, sampleRate,
        &track.enc->ch_layout, AV_SAMPLE_FMT_S16, sampleRate,
        0, nullptr);
    if (!track.swrToS16 || swr_init(track.swrToS16) < 0 ||
        !track.swrToFltp || swr_init(track.swrToFltp) < 0) {
        return false;
    }

    track.encFrameSize = track.enc->frame_size > 0 ? track.enc->frame_size : 1024;
    track.decFrame = av_frame_alloc();
    track.encAudioFrame = av_frame_alloc();
    track.encAudioFrame->format = track.enc->sample_fmt;
    track.encAudioFrame->sample_rate = sampleRate;
    av_channel_layout_copy(&track.encAudioFrame->ch_layout, &track.enc->ch_layout);
    track.encAudioFrame->nb_samples = track.encFrameSize;
    if (av_frame_get_buffer(track.encAudioFrame, 0) < 0) return false;

    track.outParams = avcodec_parameters_alloc();
    avcodec_parameters_from_context(track.outParams, track.enc);
    track.outParams->codec_tag = 0;
    track.outPreferredTimeBase = track.enc->time_base;
    track.handlerName = "SoundHandler";
    return true;
}

bool initSubtitleMovTextTrack(MuxTrackState &track, int videoW, int videoH) {
    AVStream *inSt = track.inStream;
    const AVCodec *decCodec = avcodec_find_decoder(inSt->codecpar->codec_id);
    const AVCodec *encCodec = avcodec_find_encoder(AV_CODEC_ID_MOV_TEXT);
    if (!decCodec || !encCodec) return false;

    track.dec = avcodec_alloc_context3(decCodec);
    if (!track.dec || avcodec_parameters_to_context(track.dec, inSt->codecpar) < 0 ||
        avcodec_open2(track.dec, decCodec, nullptr) < 0) {
        return false;
    }

    track.enc = avcodec_alloc_context3(encCodec);
    track.enc->time_base = AVRational{1, 1000};
    track.enc->width = std::max(16, videoW);
    track.enc->height = std::max(16, videoH);
    const char *hdr = (track.dec->subtitle_header && track.dec->subtitle_header_size > 0)
                          ? reinterpret_cast<const char *>(track.dec->subtitle_header)
                          : kDefaultAssHeader;
    track.enc->subtitle_header_size = static_cast<int>(std::strlen(hdr));
    track.enc->subtitle_header = static_cast<uint8_t *>(av_mallocz(track.enc->subtitle_header_size + 1));
    std::memcpy(track.enc->subtitle_header, hdr, static_cast<size_t>(track.enc->subtitle_header_size));

    if (avcodec_open2(track.enc, encCodec, nullptr) < 0) {
        return false;
    }

    track.outParams = avcodec_parameters_alloc();
    avcodec_parameters_from_context(track.outParams, track.enc);
    track.outParams->codec_tag = 0;
    track.outPreferredTimeBase = AVRational{1, 1000};
    track.handlerName = "SubtitleHandler";
    return true;
}

bool muxVideoWithAllAudioAndSubtitles(
    const QString &originalPath,
    const QString &videoOnlyPath,
    const QString &finalOutputPath,
    qint64 videoOriginPtsUs,
    qint64 videoEndPtsUs,
    qint64 actualVideoDurationUs,
    float speedFactor,
    bool isFpsBoostOnly,
    bool includeAudio,
    bool includeSubtitles,
    int videoWidth,
    int videoHeight,
    std::atomic<bool> &isCancelled,
    const std::function<void(float)> &onExtraProgress) {
    AVFormatContext *vFmt = nullptr;
    AVFormatContext *srcFmt = nullptr;
    AVFormatContext *outFmt = nullptr;
    AVPacket *pkt = av_packet_alloc();
    bool ok = false;

    std::vector<MuxTrackState> tracks;
    auto cleanup = [&]() {
        tracks.clear();
        av_packet_free(&pkt);
        if (outFmt) {
            if (!(outFmt->oformat->flags & AVFMT_NOFILE) && outFmt->pb) {
                avio_closep(&outFmt->pb);
            }
            avformat_free_context(outFmt);
        }
        if (vFmt) avformat_close_input(&vFmt);
        if (srcFmt) avformat_close_input(&srcFmt);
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
    AVStream *inVStream = vFmt->streams[vIdx];

    if (avformat_open_input(&srcFmt, originalPath.toUtf8().constData(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(srcFmt, nullptr) < 0) {
        cleanup();
        return false;
    }

    const double effSpeed = isFpsBoostOnly ? 1.0 : std::clamp(static_cast<double>(speedFactor), 0.125, 1.0);
    std::vector<int> streamToTrack(srcFmt->nb_streams, -1);

    for (unsigned i = 0; i < srcFmt->nb_streams; ++i) {
        AVStream *st = srcFmt->streams[i];
        if (!st || !st->codecpar) continue;

        if (includeAudio && st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            MuxTrackState track;
            track.srcStreamIndex = static_cast<int>(i);
            track.inStream = st;
            if (isFpsBoostOnly && isMp4PassthroughAudioCodec(st->codecpar->codec_id)) {
                track.kind = MuxTrackState::Kind::AudioPassthrough;
                track.outParams = avcodec_parameters_alloc();
                avcodec_parameters_copy(track.outParams, st->codecpar);
                track.outParams->codec_tag = 0;
                track.outPreferredTimeBase = AVRational{1, AV_TIME_BASE};
                track.handlerName = "SoundHandler";
                streamToTrack[i] = static_cast<int>(tracks.size());
                tracks.push_back(std::move(track));
            } else {
                track.kind = MuxTrackState::Kind::AudioEncode;
                if (initAudioEncodeTrack(track, effSpeed, actualVideoDurationUs)) {
                    streamToTrack[i] = static_cast<int>(tracks.size());
                    tracks.push_back(std::move(track));
                }
            }
        } else if (includeSubtitles && st->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE &&
                   isTextSubtitleCodec(st->codecpar->codec_id)) {
            MuxTrackState track;
            track.srcStreamIndex = static_cast<int>(i);
            track.inStream = st;
            track.kind = MuxTrackState::Kind::SubtitleToMovText;
            if (initSubtitleMovTextTrack(track, videoWidth, videoHeight)) {
                streamToTrack[i] = static_cast<int>(tracks.size());
                tracks.push_back(std::move(track));
            }
        }
    }

    if (tracks.empty()) {
        cleanup();
        return false;
    }

    bool hasSubTracks = false;
    for (const auto &t : tracks) {
        if (t.kind == MuxTrackState::Kind::SubtitleToMovText) {
            hasSubTracks = true;
            break;
        }
    }

    // Look back slightly so active subtitles that started just before trimStart are captured and clipped
    const qint64 seekStartUs = hasSubTracks
                                   ? std::max<qint64>(0, videoOriginPtsUs - 15'000'000LL)
                                   : std::max<qint64>(0, videoOriginPtsUs - 200'000LL);
    if (seekStartUs > 0) {
        av_seek_frame(srcFmt, -1, seekStartUs, AVSEEK_FLAG_BACKWARD);
    }

    const qint64 trimSrcSpanUs = std::llround(static_cast<double>(actualVideoDurationUs) * effSpeed);
    const qint64 audioEndUs = isFpsBoostOnly ? (videoOriginPtsUs + actualVideoDurationUs) : std::max(videoEndPtsUs, videoOriginPtsUs + trimSrcSpanUs);
    const qint64 subEndUs = std::max(videoEndPtsUs, videoOriginPtsUs + trimSrcSpanUs);
    const qint64 maxReadEndUs = std::max(audioEndUs, subEndUs) + 100'000;

    auto consumeDecodedAudioFrame = [&](MuxTrackState &track, AVFrame *f) {
        const qint64 rawPts = (f->best_effort_timestamp != AV_NOPTS_VALUE) ? f->best_effort_timestamp : f->pts;
        const qint64 ptsUs = (rawPts != AV_NOPTS_VALUE)
                                 ? av_rescale_q(rawPts, track.inStream->time_base, AVRational{1, AV_TIME_BASE})
                                 : videoOriginPtsUs;
        if (ptsUs < videoOriginPtsUs - 5'000 || ptsUs > audioEndUs + 20'000) return;

        const int inRate = track.dec->sample_rate > 0 ? track.dec->sample_rate : track.sampleRate;
        const int outCap = static_cast<int>(av_rescale_rnd(
            swr_get_delay(track.swrToS16, inRate) + f->nb_samples,
            track.sampleRate, inRate, AV_ROUND_UP));
        std::vector<int16_t> tmp(static_cast<size_t>(std::max(1, outCap)) * static_cast<size_t>(track.channels));
        uint8_t *outPtr[1] = {reinterpret_cast<uint8_t *>(tmp.data())};
        const int converted = swr_convert(
            track.swrToS16, outPtr, outCap,
            const_cast<const uint8_t **>(f->data), f->nb_samples);
        if (converted > 0) {
            track.pcmBuf.insert(
                track.pcmBuf.end(),
                tmp.begin(),
                tmp.begin() + static_cast<ptrdiff_t>(converted) * track.channels);
            track.stretchAvailablePcm(false, pkt);
        }
    };

    std::vector<uint8_t> subEncodeBuf(16 * 1024);

    while (av_read_frame(srcFmt, pkt) >= 0) {
        if (isCancelled.load()) {
            av_packet_unref(pkt);
            cleanup();
            return false;
        }
        const int idx = pkt->stream_index;
        AVStream *pktStream = (idx >= 0 && idx < static_cast<int>(srcFmt->nb_streams)) ? srcFmt->streams[idx] : nullptr;
        const qint64 rawPts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
        const qint64 sampleTimeUs = (pktStream && rawPts != AV_NOPTS_VALUE)
                                        ? av_rescale_q(rawPts, pktStream->time_base, AVRational{1, AV_TIME_BASE})
                                        : videoOriginPtsUs;

        if (sampleTimeUs > maxReadEndUs + 2'000'000) {
            av_packet_unref(pkt);
            break;
        }
        if (idx < 0 || idx >= static_cast<int>(streamToTrack.size()) || streamToTrack[idx] < 0) {
            av_packet_unref(pkt);
            continue;
        }

        MuxTrackState &track = tracks[streamToTrack[idx]];
        if (sampleTimeUs > maxReadEndUs) {
            av_packet_unref(pkt);
            continue;
        }

        if (track.kind == MuxTrackState::Kind::AudioPassthrough) {
            if (sampleTimeUs <= audioEndUs + 25'000 && pkt->size > 0) {
                auto shifted = FrameRateScheduler::shiftPassthroughAudioPtsUs(
                    sampleTimeUs, videoOriginPtsUs, actualVideoDurationUs, track.lastAudioPtsUs);
                if (shifted.has_value()) {
                    track.lastAudioPtsUs = *shifted;
                    PreparedPacket ab;
                    ab.data.assign(pkt->data, pkt->data + pkt->size);
                    ab.ptsUs = *shifted;
                    ab.durationUs = (pkt->duration > 0)
                                        ? av_rescale_q(pkt->duration, track.inStream->time_base, AVRational{1, AV_TIME_BASE})
                                        : 0;
                    ab.isKey = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
                    track.packets.push_back(std::move(ab));
                }
            }
        } else if (track.kind == MuxTrackState::Kind::AudioEncode) {
            if (sampleTimeUs >= videoOriginPtsUs - 200'000 && sampleTimeUs <= audioEndUs + 50'000) {
                if (avcodec_send_packet(track.dec, pkt) >= 0) {
                    while (avcodec_receive_frame(track.dec, track.decFrame) >= 0) {
                        consumeDecodedAudioFrame(track, track.decFrame);
                    }
                }
            }
        } else if (track.kind == MuxTrackState::Kind::SubtitleToMovText) {
            AVSubtitle sub = {};
            int gotSub = 0;
            if (avcodec_decode_subtitle2(track.dec, &sub, &gotSub, pkt) >= 0 && gotSub && sub.num_rects > 0) {
                const qint64 basePtsUs = (sub.pts != AV_NOPTS_VALUE) ? sub.pts : sampleTimeUs;
                const qint64 srcStartUs = basePtsUs + static_cast<qint64>(sub.start_display_time) * 1000LL;
                qint64 rawDurUs = 0;
                if (sub.end_display_time > sub.start_display_time) {
                    rawDurUs = static_cast<qint64>(sub.end_display_time - sub.start_display_time) * 1000LL;
                } else if (pkt->duration > 0) {
                    rawDurUs = av_rescale_q(pkt->duration, track.inStream->time_base, AVRational{1, AV_TIME_BASE});
                } else {
                    rawDurUs = 2'000'000LL;
                }
                const qint64 srcEndUs = srcStartUs + rawDurUs;
                const qint64 clippedStart = std::max(srcStartUs, videoOriginPtsUs);
                const qint64 clippedEnd = std::min(srcEndUs, subEndUs);
                if (clippedEnd > clippedStart + 20'000) {
                    const qint64 outStartUs = std::clamp<qint64>(
                        std::llround(static_cast<double>(clippedStart - videoOriginPtsUs) / effSpeed),
                        0, std::max<qint64>(0, actualVideoDurationUs - 50'000));
                    const qint64 outEndUs = std::clamp<qint64>(
                        std::llround(static_cast<double>(clippedEnd - videoOriginPtsUs) / effSpeed),
                        outStartUs + 50'000, actualVideoDurationUs);
                    const qint64 outDurUs = outEndUs - outStartUs;

                    sub.start_display_time = 0;
                    sub.end_display_time = static_cast<uint32_t>(std::max<qint64>(1, outDurUs / 1000LL));
                    const int encBytes = avcodec_encode_subtitle(
                        track.enc, subEncodeBuf.data(), static_cast<int>(subEncodeBuf.size()), &sub);
                    if (encBytes > 0) {
                        PreparedPacket sp;
                        sp.data.assign(subEncodeBuf.data(), subEncodeBuf.data() + encBytes);
                        sp.ptsUs = outStartUs;
                        sp.durationUs = outDurUs;
                        sp.isKey = true;
                        track.packets.push_back(std::move(sp));
                    }
                }
            }
            avsubtitle_free(&sub);
        }

        av_packet_unref(pkt);
    }

    if (onExtraProgress) onExtraProgress(0.55f);

    // Flush encoders and sort/normalize subtitle timing
    for (auto &track : tracks) {
        if (isCancelled.load()) {
            cleanup();
            return false;
        }
        if (track.kind == MuxTrackState::Kind::AudioEncode) {
            avcodec_send_packet(track.dec, nullptr);
            while (avcodec_receive_frame(track.dec, track.decFrame) >= 0) {
                consumeDecodedAudioFrame(track, track.decFrame);
            }
            // Flush swrToS16 tail
            const int delaySamples = static_cast<int>(swr_get_delay(track.swrToS16, track.sampleRate));
            if (delaySamples > 0) {
                std::vector<int16_t> tmp(static_cast<size_t>(delaySamples) * static_cast<size_t>(track.channels));
                uint8_t *outPtr[1] = {reinterpret_cast<uint8_t *>(tmp.data())};
                const int converted = swr_convert(track.swrToS16, outPtr, delaySamples, nullptr, 0);
                if (converted > 0) {
                    track.pcmBuf.insert(
                        track.pcmBuf.end(), tmp.begin(),
                        tmp.begin() + static_cast<ptrdiff_t>(converted) * track.channels);
                }
            }
            track.stretchAvailablePcm(true, pkt);
            track.encodeOutS16Chunks(true, pkt);
            track.releaseCodecs();
        } else if (track.kind == MuxTrackState::Kind::SubtitleToMovText) {
            track.releaseCodecs();
            if (!track.packets.empty()) {
                std::stable_sort(track.packets.begin(), track.packets.end(),
                                 [](const PreparedPacket &a, const PreparedPacket &b) {
                                     return a.ptsUs < b.ptsUs;
                                 });
                for (size_t k = 0; k < track.packets.size(); ++k) {
                    if (k + 1 < track.packets.size()) {
                        if (track.packets[k + 1].ptsUs < track.packets[k].ptsUs + 10'000) {
                            track.packets[k + 1].ptsUs = track.packets[k].ptsUs + 10'000;
                        }
                        const qint64 maxAllowedDur = track.packets[k + 1].ptsUs - track.packets[k].ptsUs;
                        track.packets[k].durationUs = std::min(track.packets[k].durationUs, std::max<qint64>(10'000, maxAllowedDur));
                    }
                }
            }
        }
    }

    size_t nonEmptyTrackCount = 0;
    for (const auto &t : tracks) {
        if (!t.packets.empty()) nonEmptyTrackCount++;
    }
    if (nonEmptyTrackCount == 0) {
        cleanup();
        return false;
    }
    if (onExtraProgress) onExtraProgress(0.80f);

    if (avformat_alloc_output_context2(&outFmt, nullptr, "mp4", finalOutputPath.toUtf8().constData()) < 0 || !outFmt) {
        cleanup();
        return false;
    }

    AVStream *outVStream = avformat_new_stream(outFmt, nullptr);
    if (!outVStream) {
        cleanup();
        return false;
    }
    avcodec_parameters_copy(outVStream->codecpar, inVStream->codecpar);
    outVStream->codecpar->codec_tag = 0;
    outVStream->time_base = inVStream->time_base;
    outVStream->avg_frame_rate = inVStream->avg_frame_rate;
    outVStream->r_frame_rate = inVStream->r_frame_rate;

    for (auto &track : tracks) {
        if (track.packets.empty()) continue;
        AVStream *outSt = avformat_new_stream(outFmt, nullptr);
        if (!outSt) {
            cleanup();
            return false;
        }
        avcodec_parameters_copy(outSt->codecpar, track.outParams);
        outSt->codecpar->codec_tag = 0;
        outSt->time_base = track.outPreferredTimeBase;
        copyStreamMetadataAndDisposition(outSt, track.inStream, track.handlerName);
        track.outStream = outSt;
    }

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
    int extraWritten = 0;
    qint64 lastVOutPts = -1;

    while (true) {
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

        int bestTrackIdx = -1;
        qint64 bestTrackUs = std::numeric_limits<qint64>::max();
        for (size_t i = 0; i < tracks.size(); ++i) {
            const auto &t = tracks[i];
            if (t.outStream && t.muxCursor < t.packets.size()) {
                if (t.packets[t.muxCursor].ptsUs < bestTrackUs) {
                    bestTrackUs = t.packets[t.muxCursor].ptsUs;
                    bestTrackIdx = static_cast<int>(i);
                }
            }
        }

        if (!hasPendingVideo && bestTrackIdx < 0) break;

        if (hasPendingVideo && nextVideoUs <= bestTrackUs) {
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
        } else if (bestTrackIdx >= 0) {
            auto &track = tracks[bestTrackIdx];
            const auto &ab = track.packets[track.muxCursor++];
            qint64 ptsTB = av_rescale_q(ab.ptsUs, AVRational{1, AV_TIME_BASE}, track.outStream->time_base);
            if (track.lastOutPts >= 0 && ptsTB <= track.lastOutPts) {
                ptsTB = track.lastOutPts + 1;
            }
            track.lastOutPts = ptsTB;

            av_new_packet(pkt, static_cast<int>(ab.data.size()));
            std::memcpy(pkt->data, ab.data.data(), ab.data.size());
            pkt->pts = ptsTB;
            pkt->dts = ptsTB;
            const qint64 durTB = av_rescale_q(ab.durationUs, AVRational{1, AV_TIME_BASE}, track.outStream->time_base);
            pkt->duration = (track.kind == MuxTrackState::Kind::SubtitleToMovText) ? std::max<qint64>(1, durTB) : durTB;
            pkt->flags = ab.isKey ? AV_PKT_FLAG_KEY : 0;
            pkt->stream_index = track.outStream->index;
            av_interleaved_write_frame(outFmt, pkt);
            av_packet_unref(pkt);
            extraWritten++;
        }
    }
    av_packet_free(&vPkt);

    if (vWritten > 0 && extraWritten > 0) {
        av_write_trailer(outFmt);
        if (onExtraProgress) onExtraProgress(1.0f);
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
    bool hasAudioTrack = false;
    bool hasTextSubtitleTrack = false;
    for (unsigned i = 0; i < inFmt->nb_streams; ++i) {
        const AVCodecParameters *cp = inFmt->streams[i]->codecpar;
        if (!cp) continue;
        if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
            hasAudioTrack = true;
        } else if (cp->codec_type == AVMEDIA_TYPE_SUBTITLE && isTextSubtitleCodec(cp->codec_id)) {
            hasTextSubtitleTrack = true;
        }
    }
    const bool willIncludeAudio = !request.muteAudio && hasAudioTrack;
    const bool willIncludeExtraStreams = willIncludeAudio || hasTextSubtitleTrack;
    targetPath = willIncludeExtraStreams ? videoTempPath : request.outputFilePath;

    AVStream *vStream = inFmt->streams[videoIdx];
    const int rawWidth = vStream->codecpar->width;
    const int rawHeight = vStream->codecpar->height;
    const int rotation = readRotationDegrees(vStream);
    const bool rotated = (rotation == 90 || rotation == 270);
    const AVRational guessedRate = av_guess_frame_rate(inFmt, vStream, nullptr);
    const int sourceFps = (guessedRate.num > 0 && guessedRate.den > 0)
                              ? std::clamp(static_cast<int>(std::llround(av_q2d(guessedRate))), 15, 360)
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
        const int estFps = resolveTargetFps(request.targetFpsPreset, sourceFps, 360, request.customFps);
        const int estBitRate = OutputResolutionHelper::resolveTargetBitRate(estW, estH, estFps, request.outputQuality, sourceBitRate);
        const double estOutSec = (static_cast<double>(preTrimMs) / 1000.0) /
                                 std::clamp(static_cast<double>(speedPresetInfo(request.speedPreset).factor), 0.125, 1.0);
        const qint64 estOutBytes = static_cast<qint64>(estOutSec * (static_cast<double>(estBitRate) / 8.0));
        const QStorageInfo tempVol(QFileInfo(targetPath).absolutePath());
        const QStorageInfo outVol(QFileInfo(request.outputFilePath).absolutePath());
        const bool sameMount = (tempVol.rootPath() == outVol.rootPath());
        const qint64 needBytes = willIncludeExtraStreams && sameMount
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

    const int requestedFps = resolveTargetFps(request.targetFpsPreset, sourceFps, 360, request.customFps);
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
    outVStream->avg_frame_rate = encCtx->framerate;
    outVStream->r_frame_rate = encCtx->framerate;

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
    RenderProgressTracker progressTracker(request.trimStartMs, request.trimEndMs, willIncludeExtraStreams);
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

    if (willIncludeExtraStreams && !isCancelled.load()) {
        auto emitExtraProgress = [&](float ratio, const QString &label) {
            if (!onProgress) return;
            const qint64 elapsedNow = std::max<qint64>(1, elapsedTimer.elapsed());
            const auto tracked = progressTracker.onAudioStage(ratio, elapsedNow);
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

        const bool isBoost = speedPresetInfo(request.speedPreset).isFpsBoostOnly;
        const QString initMsg = willIncludeAudio
                                    ? (isBoost ? QStringLiteral("Keeping audio tracks & subtitles in sync\u2026")
                                               : QStringLiteral("Stretching soundtracks & timing subtitles\u2026"))
                                    : QStringLiteral("Preserving & timing subtitle tracks\u2026");
        emitExtraProgress(0.0f, initMsg);

        const bool merged = muxVideoWithAllAudioAndSubtitles(
            request.inputPath,
            videoTempPath,
            request.outputFilePath,
            videoOriginPtsUs,
            videoEndPtsUs,
            actualVideoDurationUs,
            speedPresetInfo(request.speedPreset).factor,
            isBoost,
            willIncludeAudio,
            hasTextSubtitleTrack,
            targetWidth,
            targetHeight,
            isCancelled,
            [&](float r) {
                const QString lbl = willIncludeAudio
                                        ? ((r < 0.75f && !isBoost)
                                               ? QStringLiteral("Stretching soundtracks & timing subtitles\u2026")
                                               : QStringLiteral("Frame-locking tracks & %1fps video\u2026").arg(outputFps))
                                        : QStringLiteral("Frame-locking subtitles & %1fps video\u2026").arg(outputFps);
                emitExtraProgress(r, lbl);
            });

        if (!merged && !isCancelled.load()) {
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
