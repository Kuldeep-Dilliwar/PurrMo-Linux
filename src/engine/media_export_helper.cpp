#include "media_export_helper.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libswscale/swscale.h>
}

#include <QClipboard>
#include <QDateTime>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace purrmo {

namespace {

int readStreamRotation(const AVStream *stream) {
    if (!stream || !stream->codecpar) return 0;
    const AVPacketSideData *sd = av_packet_side_data_get(
        stream->codecpar->coded_side_data,
        stream->codecpar->nb_coded_side_data,
        AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 9 * sizeof(int32_t)) return 0;

    const double theta = -av_display_rotation_get(reinterpret_cast<const int32_t *>(sd->data));
    if (std::isnan(theta)) return 0;
    int deg = static_cast<int>(std::llround(theta));
    deg = ((deg % 360) + 360) % 360;
    // Snap to cardinal 90° steps matching Android MediaMetadataRetriever rotation
    const int snapped = ((deg + 45) / 90 * 90) % 360;
    return snapped;
}

QImage avFrameToQImage(AVFrame *frame, int maxDimPx) {
    if (!frame || frame->width <= 0 || frame->height <= 0) return {};

    int dstW = frame->width;
    int dstH = frame->height;
    const int maxSide = std::max(dstW, dstH);
    if (maxSide > maxDimPx) {
        const double ratio = static_cast<double>(maxDimPx) / static_cast<double>(maxSide);
        dstW = std::max(16, static_cast<int>(std::llround(dstW * ratio)) & ~1);
        dstH = std::max(16, static_cast<int>(std::llround(dstH * ratio)) & ~1);
    }

    SwsContext *sws = sws_getContext(
        frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
        dstW, dstH, AV_PIX_FMT_RGBA,
        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) return {};

    QImage img(dstW, dstH, QImage::Format_RGBA8888);
    uint8_t *dstData[1] = {img.bits()};
    int dstLinesize[1] = {static_cast<int>(img.bytesPerLine())};
    sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dstData, dstLinesize);
    sws_freeContext(sws);
    return img;
}

QImage rotateThumbnailIfNeeded(QImage img, int rotation) {
    if (img.isNull() || rotation == 0) return img;
    QTransform tf;
    tf.rotate(rotation);
    return img.transformed(tf, Qt::SmoothTransformation);
}

QImage decodeFrameNearUs(
    AVFormatContext *fmtCtx,
    int videoIdx,
    AVCodecContext *decCtx,
    qint64 targetUs,
    int rotation,
    int maxDimPx) {
    AVStream *st = fmtCtx->streams[videoIdx];
    const int64_t seekTs = av_rescale_q(std::max<qint64>(0, targetUs), AVRational{1, AV_TIME_BASE}, st->time_base);
    av_seek_frame(fmtCtx, videoIdx, seekTs, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(decCtx);

    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    QImage out;
    bool done = false;
    int decodedCount = 0;

    while (!done && av_read_frame(fmtCtx, pkt) >= 0) {
        if (pkt->stream_index == videoIdx) {
            if (avcodec_send_packet(decCtx, pkt) >= 0) {
                while (avcodec_receive_frame(decCtx, frame) >= 0) {
                    decodedCount++;
                    const qint64 ptsUs = (frame->best_effort_timestamp != AV_NOPTS_VALUE)
                                             ? av_rescale_q(frame->best_effort_timestamp, st->time_base, AVRational{1, AV_TIME_BASE})
                                             : 0;
                    if (ptsUs >= targetUs - 40'000 || decodedCount >= 16) {
                        out = rotateThumbnailIfNeeded(avFrameToQImage(frame, maxDimPx), rotation);
                        done = true;
                        break;
                    }
                }
            }
        }
        av_packet_unref(pkt);
    }

    if (out.isNull()) {
        avcodec_send_packet(decCtx, nullptr);
        if (avcodec_receive_frame(decCtx, frame) >= 0) {
            out = rotateThumbnailIfNeeded(avFrameToQImage(frame, maxDimPx), rotation);
        }
    }

    av_frame_free(&frame);
    av_packet_free(&pkt);
    return out;
}

} // namespace

QString MediaExportHelper::getClipsDirectory() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.local/share/PurrMo");
    QDir dir(base + QStringLiteral("/purrmo_clips"));
    if (!dir.exists()) dir.mkpath(QStringLiteral("."));
    return dir.absolutePath();
}

QString MediaExportHelper::getCacheDirectory() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.cache/PurrMo");
    QDir dir(base);
    if (!dir.exists()) dir.mkpath(QStringLiteral("."));
    return dir.absolutePath();
}

QString MediaExportHelper::getGalleryExportDirectory() {
    QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (movies.isEmpty()) movies = QDir::homePath() + QStringLiteral("/Videos");
    QDir dir(movies + QStringLiteral("/PurrMo"));
    if (!dir.exists()) dir.mkpath(QStringLiteral("."));
    return dir.absolutePath();
}

VideoMetadata MediaExportHelper::inspectVideo(const QString &filePath, const QString &cacheDir) {
    VideoMetadata meta;
    meta.filePath = filePath;
    meta.displayName = QFileInfo(filePath).completeBaseName();
    if (meta.displayName.isEmpty()) meta.displayName = QStringLiteral("PurrMo Clip");

    AVFormatContext *fmtCtx = nullptr;
    if (avformat_open_input(&fmtCtx, filePath.toUtf8().constData(), nullptr, nullptr) < 0 || !fmtCtx) {
        return meta;
    }
    if (avformat_find_stream_info(fmtCtx, nullptr) < 0) {
        avformat_close_input(&fmtCtx);
        return meta;
    }

    int videoIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoIdx < 0) {
        avformat_close_input(&fmtCtx);
        return meta;
    }

    for (unsigned i = 0; i < fmtCtx->nb_streams; ++i) {
        const AVCodecParameters *cp = fmtCtx->streams[i]->codecpar;
        if (!cp) continue;
        if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
            meta.audioTrackCount++;
        } else if (cp->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            meta.subtitleTrackCount++;
        }
    }
    meta.hasAudio = (meta.audioTrackCount > 0);
    AVStream *vStream = fmtCtx->streams[videoIdx];
    meta.width = std::max(16, vStream->codecpar->width);
    meta.height = std::max(16, vStream->codecpar->height);
    meta.rotation = readStreamRotation(vStream);

    AVRational rate = av_guess_frame_rate(fmtCtx, vStream, nullptr);
    if (rate.num > 0 && rate.den > 0) {
        meta.fps = std::clamp(static_cast<int>(std::llround(av_q2d(rate))), 15, 360);
    } else {
        meta.fps = 30;
    }

    qint64 durMs = 0;
    if (fmtCtx->duration != AV_NOPTS_VALUE && fmtCtx->duration > 0) {
        durMs = (fmtCtx->duration * 1000LL) / AV_TIME_BASE;
    } else if (vStream->duration != AV_NOPTS_VALUE && vStream->duration > 0) {
        durMs = av_rescale_q(vStream->duration, vStream->time_base, AVRational{1, 1000});
    }
    meta.durationMs = std::max<qint64>(500, durMs > 0 ? durMs : 2000);

    // Extract 8 lightweight filmstrip thumbnails
    const AVCodec *dec = avcodec_find_decoder(vStream->codecpar->codec_id);
    if (dec) {
        AVCodecContext *decCtx = avcodec_alloc_context3(dec);
        if (decCtx && avcodec_parameters_to_context(decCtx, vStream->codecpar) >= 0) {
            decCtx->thread_count = 2;
            if (avcodec_open2(decCtx, dec, nullptr) >= 0) {
                QDir thumbDir(cacheDir + QStringLiteral("/filmstrips"));
                if (!thumbDir.exists()) thumbDir.mkpath(QStringLiteral("."));
                // Clean stale filmstrips older than current session
                const auto oldFiles = thumbDir.entryInfoList(QDir::Files, QDir::Time);
                for (int k = 40; k < oldFiles.size(); ++k) {
                    QFile::remove(oldFiles[k].absoluteFilePath());
                }

                const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
                constexpr int kThumbCount = 8;
                for (int i = 0; i < kThumbCount; ++i) {
                    const qint64 timeUs = ((meta.durationMs * i) / kThumbCount) * 1000LL;
                    QImage img = decodeFrameNearUs(fmtCtx, videoIdx, decCtx, timeUs, meta.rotation, 140);
                    if (!img.isNull()) {
                        const QString outPath = thumbDir.filePath(QStringLiteral("fs_%1_%2.jpg").arg(stamp).arg(i));
                        if (img.save(outPath, "JPEG", 84)) {
                            meta.filmstripThumbPaths.append(outPath);
                        }
                    }
                }
            }
            avcodec_free_context(&decCtx);
        }
    }

    avformat_close_input(&fmtCtx);
    return meta;
}

QString MediaExportHelper::saveThumbnailForVideo(const QString &videoPath, const QString &outThumbPath) {
    AVFormatContext *fmtCtx = nullptr;
    if (avformat_open_input(&fmtCtx, videoPath.toUtf8().constData(), nullptr, nullptr) < 0 || !fmtCtx) {
        return {};
    }
    if (avformat_find_stream_info(fmtCtx, nullptr) < 0) {
        avformat_close_input(&fmtCtx);
        return {};
    }

    const int videoIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoIdx < 0) {
        avformat_close_input(&fmtCtx);
        return {};
    }

    AVStream *vStream = fmtCtx->streams[videoIdx];
    const int rotation = readStreamRotation(vStream);
    const AVCodec *dec = avcodec_find_decoder(vStream->codecpar->codec_id);
    QString savedPath;
    if (dec) {
        AVCodecContext *decCtx = avcodec_alloc_context3(dec);
        if (decCtx && avcodec_parameters_to_context(decCtx, vStream->codecpar) >= 0) {
            if (avcodec_open2(decCtx, dec, nullptr) >= 0) {
                QImage thumb = decodeFrameNearUs(fmtCtx, videoIdx, decCtx, 0, rotation, 480);
                if (!thumb.isNull() && thumb.save(outThumbPath, "JPEG", 86)) {
                    savedPath = outThumbPath;
                }
            }
            avcodec_free_context(&decCtx);
        }
    }

    avformat_close_input(&fmtCtx);
    return savedPath;
}

bool MediaExportHelper::saveToLinuxGallery(
    const QString &sourcePath,
    const QString &displayTitle,
    QString *outSavedPath) {
    if (!QFileInfo::exists(sourcePath)) return false;

    QString safeTitle = displayTitle;
    safeTitle.remove(QRegularExpression(QStringLiteral("[^a-zA-Z0-9 _-]")));
    safeTitle = safeTitle.trimmed();
    if (safeTitle.isEmpty()) {
        safeTitle = QStringLiteral("PurrMo_%1").arg(QDateTime::currentMSecsSinceEpoch());
    }

    QDir outDir(getGalleryExportDirectory());
    QString destPath = outDir.filePath(safeTitle + QStringLiteral(".mp4"));
    // Avoid overwriting distinct renders with identical base titles
    int suffix = 2;
    while (QFileInfo::exists(destPath)) {
        destPath = outDir.filePath(QStringLiteral("%1 (%2).mp4").arg(safeTitle).arg(suffix++));
    }

    const QString tmpDest = destPath + QStringLiteral(".part");
    QFile::remove(tmpDest);
    if (!QFile::copy(sourcePath, tmpDest)) {
        QFile::remove(tmpDest);
        return false;
    }
    if (!QFile::rename(tmpDest, destPath)) {
        QFile::remove(tmpDest);
        return false;
    }
    if (outSavedPath) *outSavedPath = destPath;
    return true;
}

void MediaExportHelper::copyClipToClipboard(const QString &filePath) {
    if (!QFileInfo::exists(filePath)) return;
    auto *mime = new QMimeData();
    mime->setUrls({QUrl::fromLocalFile(filePath)});
    mime->setText(filePath);
    if (auto *cb = QGuiApplication::clipboard()) {
        cb->setMimeData(mime);
    } else {
        delete mime;
    }
}

bool MediaExportHelper::revealInFileManager(const QString &filePath) {
    if (!QFileInfo::exists(filePath)) return false;
    const QString fileUri = QUrl::fromLocalFile(filePath).toString();
    QDBusInterface fm(
        QStringLiteral("org.freedesktop.FileManager1"),
        QStringLiteral("/org/freedesktop/FileManager1"),
        QStringLiteral("org.freedesktop.FileManager1"),
        QDBusConnection::sessionBus());
    if (fm.isValid()) {
        auto reply = fm.call(QStringLiteral("ShowItems"), QStringList{fileUri}, QString());
        if (reply.type() != QDBusMessage::ErrorMessage) return true;
    }
    return QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(filePath).absolutePath()));
}

bool MediaExportHelper::openInDefaultPlayer(const QString &filePath) {
    if (!QFileInfo::exists(filePath)) return false;
    return QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
}

} // namespace purrmo
