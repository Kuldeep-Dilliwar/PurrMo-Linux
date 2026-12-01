#include "data/clip_repository.h"
#include "service/portal_file_picker.h"
#include "service/render_controller.h"
#include "ui/rounded_image_item.h"
#include "viewmodel/purrmo_viewmodel.h"

#include <QCommandLineParser>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QUrl>
#include <QWindow>

namespace {

constexpr const char *kInstanceSocketName = "purrmo-linux-single-instance";

QString resolveArgPath(const QString &arg) {
    if (arg.isEmpty()) return {};
    if (arg.startsWith(QStringLiteral("file://"))) {
        return QUrl(arg).toLocalFile();
    }
    return QFileInfo(arg).absoluteFilePath();
}

} // namespace

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("PurrMo"));
    app.setOrganizationName(QStringLiteral("PurrMo"));
    app.setApplicationDisplayName(QStringLiteral("PurrMo"));
    app.setApplicationVersion(QStringLiteral("1.0.0"));
    app.setDesktopFileName(QStringLiteral("purrmo"));
    app.setWindowIcon(QIcon(QStringLiteral(":/images/ic_purrmo_logo.webp")));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("PurrMo \u2014 Silky GPU Optical-Flow Slow-Motion & High-FPS Video Studio"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("video"), QStringLiteral("Optional video file to open in PurrMo Studio."));
    parser.process(app);

    const QStringList args = parser.positionalArguments();
    const QString incomingVideo = args.isEmpty() ? QString() : resolveArgPath(args.first());

    // Single-task / single-window behavior matching Android launchMode="singleTask"
    {
        QLocalSocket probe;
        probe.connectToServer(QString::fromLatin1(kInstanceSocketName));
        if (probe.waitForConnected(250)) {
            const QByteArray payload = incomingVideo.isEmpty() ? QByteArray("RAISE\n") : ("OPEN:" + incomingVideo.toUtf8() + "\n");
            probe.write(payload);
            probe.waitForBytesWritten(500);
            probe.disconnectFromServer();
            return 0;
        }
    }

    QLocalServer instanceServer;
    QLocalServer::removeServer(QString::fromLatin1(kInstanceSocketName));
    instanceServer.listen(QString::fromLatin1(kInstanceSocketName));

    QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/fredoka.ttf"));
    QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/quicksand.ttf"));
    QQuickStyle::setStyle(QStringLiteral("Material"));
    qmlRegisterType<purrmo::RoundedImageItem>("PurrMo.UI", 1, 0, "RoundedImageItem");

    purrmo::ClipRepository repository;
    purrmo::RenderController renderController(&repository);
    purrmo::PortalFilePicker filePicker;
    purrmo::PurrMoViewModel viewModel(&repository, &renderController, &filePicker);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("vm"), &viewModel);
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return 1;
    }

    QObject::connect(&instanceServer, &QLocalServer::newConnection, &app, [&]() {
        while (auto *sock = instanceServer.nextPendingConnection()) {
            QObject::connect(sock, &QLocalSocket::readyRead, &app, [&, sock]() {
                const QByteArray msg = sock->readAll().trimmed();
                if (msg.startsWith("OPEN:")) {
                    const QString path = QString::fromUtf8(msg.mid(5));
                    viewModel.loadVideoFromPathOrUrl(path, true);
                }
                if (!engine.rootObjects().isEmpty()) {
                    if (auto *win = qobject_cast<QWindow *>(engine.rootObjects().first())) {
                        win->show();
                        win->raise();
                        win->requestActivate();
                    }
                }
                sock->disconnectFromServer();
                sock->deleteLater();
            });
        }
    });

    if (!incomingVideo.isEmpty()) {
        viewModel.loadVideoFromPathOrUrl(incomingVideo, true);
    }

    return app.exec();
}
