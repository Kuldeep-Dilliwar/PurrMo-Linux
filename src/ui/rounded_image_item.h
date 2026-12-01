#pragma once

#include <QImage>
#include <QQuickPaintedItem>
#include <QString>

namespace purrmo {

class RoundedImageItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(int fillMode READ fillMode WRITE setFillMode NOTIFY fillModeChanged)
    Q_PROPERTY(qreal radius READ radius WRITE setRadius NOTIFY radiusChanged)
    Q_PROPERTY(qreal topLeftRadius READ topLeftRadius WRITE setTopLeftRadius NOTIFY radiusChanged)
    Q_PROPERTY(qreal topRightRadius READ topRightRadius WRITE setTopRightRadius NOTIFY radiusChanged)
    Q_PROPERTY(qreal bottomLeftRadius READ bottomLeftRadius WRITE setBottomLeftRadius NOTIFY radiusChanged)
    Q_PROPERTY(qreal bottomRightRadius READ bottomRightRadius WRITE setBottomRightRadius NOTIFY radiusChanged)

public:
    explicit RoundedImageItem(QQuickItem *parent = nullptr);

    QString source() const { return m_source; }
    void setSource(const QString &source);

    int fillMode() const { return m_fillMode; }
    void setFillMode(int fillMode);

    qreal radius() const { return m_radius; }
    void setRadius(qreal radius);

    qreal topLeftRadius() const { return m_topLeftRadius; }
    void setTopLeftRadius(qreal r);

    qreal topRightRadius() const { return m_topRightRadius; }
    void setTopRightRadius(qreal r);

    qreal bottomLeftRadius() const { return m_bottomLeftRadius; }
    void setBottomLeftRadius(qreal r);

    qreal bottomRightRadius() const { return m_bottomRightRadius; }
    void setBottomRightRadius(qreal r);

    void paint(QPainter *painter) override;

signals:
    void sourceChanged();
    void fillModeChanged();
    void radiusChanged();

private:
    void reloadImage();

    QString m_source;
    int m_fillMode = 2; // QQuickImage::PreserveAspectCrop
    qreal m_radius = 24.0;
    qreal m_topLeftRadius = -1.0;
    qreal m_topRightRadius = -1.0;
    qreal m_bottomLeftRadius = -1.0;
    qreal m_bottomRightRadius = -1.0;
    QImage m_image;
};

} // namespace purrmo
