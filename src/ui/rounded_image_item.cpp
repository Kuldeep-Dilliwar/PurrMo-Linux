#include "ui/rounded_image_item.h"

#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <QRectF>
#include <QUrl>

#include <algorithm>

namespace purrmo {

namespace {

QString resolveImagePath(const QString &source) {
    if (source.isEmpty()) {
        return {};
    }
    if (source.startsWith(QStringLiteral("qrc:/"))) {
        return QStringLiteral(":/") + source.mid(5);
    }
    if (source.startsWith(QStringLiteral(":/"))) {
        return source;
    }
    if (source.startsWith(QStringLiteral("file://"))) {
        return QUrl(source).toLocalFile();
    }
    return source;
}

QPainterPath buildRoundedRectPath(const QRectF &rect, qreal tl, qreal tr, qreal bl, qreal br) {
    const qreal maxR = std::min(rect.width(), rect.height()) * 0.5;
    tl = std::clamp(tl, 0.0, maxR);
    tr = std::clamp(tr, 0.0, maxR);
    bl = std::clamp(bl, 0.0, maxR);
    br = std::clamp(br, 0.0, maxR);

    QPainterPath path;
    path.moveTo(rect.left() + tl, rect.top());
    path.lineTo(rect.right() - tr, rect.top());
    if (tr > 0.0) {
        path.arcTo(rect.right() - 2.0 * tr, rect.top(), 2.0 * tr, 2.0 * tr, 90.0, -90.0);
    }
    path.lineTo(rect.right(), rect.bottom() - br);
    if (br > 0.0) {
        path.arcTo(rect.right() - 2.0 * br, rect.bottom() - 2.0 * br, 2.0 * br, 2.0 * br, 0.0, -90.0);
    }
    path.lineTo(rect.left() + bl, rect.bottom());
    if (bl > 0.0) {
        path.arcTo(rect.left(), rect.bottom() - 2.0 * bl, 2.0 * bl, 2.0 * bl, 270.0, -90.0);
    }
    path.lineTo(rect.left(), rect.top() + tl);
    if (tl > 0.0) {
        path.arcTo(rect.left(), rect.top(), 2.0 * tl, 2.0 * tl, 180.0, -90.0);
    }
    path.closeSubpath();
    return path;
}

} // namespace

RoundedImageItem::RoundedImageItem(QQuickItem *parent)
    : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    setRenderTarget(QQuickPaintedItem::Image);
}

void RoundedImageItem::setSource(const QString &source) {
    if (m_source == source) {
        return;
    }
    m_source = source;
    reloadImage();
    emit sourceChanged();
    update();
}

void RoundedImageItem::setFillMode(int fillMode) {
    if (m_fillMode == fillMode) {
        return;
    }
    m_fillMode = fillMode;
    emit fillModeChanged();
    update();
}

void RoundedImageItem::setRadius(qreal radius) {
    if (qFuzzyCompare(m_radius, radius)) {
        return;
    }
    m_radius = radius;
    emit radiusChanged();
    update();
}

void RoundedImageItem::setTopLeftRadius(qreal r) {
    if (qFuzzyCompare(m_topLeftRadius, r)) {
        return;
    }
    m_topLeftRadius = r;
    emit radiusChanged();
    update();
}

void RoundedImageItem::setTopRightRadius(qreal r) {
    if (qFuzzyCompare(m_topRightRadius, r)) {
        return;
    }
    m_topRightRadius = r;
    emit radiusChanged();
    update();
}

void RoundedImageItem::setBottomLeftRadius(qreal r) {
    if (qFuzzyCompare(m_bottomLeftRadius, r)) {
        return;
    }
    m_bottomLeftRadius = r;
    emit radiusChanged();
    update();
}

void RoundedImageItem::setBottomRightRadius(qreal r) {
    if (qFuzzyCompare(m_bottomRightRadius, r)) {
        return;
    }
    m_bottomRightRadius = r;
    emit radiusChanged();
    update();
}

void RoundedImageItem::reloadImage() {
    m_image = QImage();
    const QString path = resolveImagePath(m_source);
    if (path.isEmpty()) {
        return;
    }
    m_image.load(path);
}

void RoundedImageItem::paint(QPainter *painter) {
    const QRectF bounds(0.0, 0.0, width(), height());
    if (bounds.isEmpty() || m_image.isNull()) {
        return;
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);

    const qreal tl = (m_topLeftRadius >= 0.0) ? m_topLeftRadius : m_radius;
    const qreal tr = (m_topRightRadius >= 0.0) ? m_topRightRadius : m_radius;
    const qreal bl = (m_bottomLeftRadius >= 0.0) ? m_bottomLeftRadius : m_radius;
    const qreal br = (m_bottomRightRadius >= 0.0) ? m_bottomRightRadius : m_radius;

    painter->setClipPath(buildRoundedRectPath(bounds, tl, tr, bl, br));

    const qreal imgW = static_cast<qreal>(m_image.width());
    const qreal imgH = static_cast<qreal>(m_image.height());
    QRectF targetRect = bounds;

    // 1 == Image.PreserveAspectFit, 2 == Image.PreserveAspectCrop
    if (m_fillMode == 1) {
        const qreal scale = std::min(bounds.width() / imgW, bounds.height() / imgH);
        const qreal dw = imgW * scale;
        const qreal dh = imgH * scale;
        targetRect = QRectF((bounds.width() - dw) * 0.5, (bounds.height() - dh) * 0.5, dw, dh);
    } else if (m_fillMode == 2) {
        const qreal scale = std::max(bounds.width() / imgW, bounds.height() / imgH);
        const qreal dw = imgW * scale;
        const qreal dh = imgH * scale;
        targetRect = QRectF((bounds.width() - dw) * 0.5, (bounds.height() - dh) * 0.5, dw, dh);
    }

    painter->drawImage(targetRect, m_image);
    painter->restore();
}

} // namespace purrmo
