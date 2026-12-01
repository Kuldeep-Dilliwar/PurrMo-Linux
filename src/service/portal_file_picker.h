#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

class QWindow;

namespace purrmo {

class PortalFilePicker : public QObject {
    Q_OBJECT
public:
    explicit PortalFilePicker(QObject *parent = nullptr);

    void openVideoPicker(QWindow *parentWindow = nullptr);

signals:
    void videoPicked(const QString &filePath);
    void pickerCancelled();
    void portalUnavailable();

private slots:
    void handlePortalResponse(uint response, const QVariantMap &results);

private:
    QString m_activeRequestPath;
};

} // namespace purrmo
