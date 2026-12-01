#include "portal_file_picker.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QUuid>
#include <QUrl>
#include <QWindow>

namespace purrmo {

namespace {

struct PortalFilterRule {
    uint type;
    QString pattern;
};

struct PortalFilter {
    QString name;
    QList<PortalFilterRule> rules;
};

QDBusArgument &operator<<(QDBusArgument &arg, const PortalFilterRule &rule) {
    arg.beginStructure();
    arg << rule.type << rule.pattern;
    arg.endStructure();
    return arg;
}

const QDBusArgument &operator>>(const QDBusArgument &arg, PortalFilterRule &rule) {
    arg.beginStructure();
    arg >> rule.type >> rule.pattern;
    arg.endStructure();
    return arg;
}

QDBusArgument &operator<<(QDBusArgument &arg, const PortalFilter &filter) {
    arg.beginStructure();
    arg << filter.name << filter.rules;
    arg.endStructure();
    return arg;
}

const QDBusArgument &operator>>(const QDBusArgument &arg, PortalFilter &filter) {
    arg.beginStructure();
    arg >> filter.name >> filter.rules;
    arg.endStructure();
    return arg;
}

void registerPortalTypes() {
    static bool registered = false;
    if (registered) return;
    registered = true;
    qRegisterMetaType<PortalFilterRule>("PortalFilterRule");
    qRegisterMetaType<QList<PortalFilterRule>>("QList<PortalFilterRule>");
    qRegisterMetaType<PortalFilter>("PortalFilter");
    qRegisterMetaType<QList<PortalFilter>>("QList<PortalFilter>");
    qDBusRegisterMetaType<PortalFilterRule>();
    qDBusRegisterMetaType<QList<PortalFilterRule>>();
    qDBusRegisterMetaType<PortalFilter>();
    qDBusRegisterMetaType<QList<PortalFilter>>();
}

} // namespace

PortalFilePicker::PortalFilePicker(QObject *parent)
    : QObject(parent) {
    registerPortalTypes();
}

void PortalFilePicker::openVideoPicker(QWindow *parentWindow) {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit portalUnavailable();
        return;
    }

    const QString token = QUuid::createUuid().toString(QUuid::Id128);
    const QString parentWin = parentWindow ? QString() : QString();

    PortalFilter videoFilter{
        QStringLiteral("Video files"),
        {{1u, QStringLiteral("video/*")},
         {0u, QStringLiteral("*.mp4")},
         {0u, QStringLiteral("*.mov")},
         {0u, QStringLiteral("*.mkv")},
         {0u, QStringLiteral("*.webm")},
         {0u, QStringLiteral("*.avi")}}};

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), token);
    options.insert(QStringLiteral("multiple"), false);
    options.insert(QStringLiteral("accept_label"), QStringLiteral("Pick Video"));
    options.insert(QStringLiteral("filters"), QVariant::fromValue(QList<PortalFilter>{videoFilter}));

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.FileChooser"),
        QStringLiteral("OpenFile"));
    msg << parentWin << QStringLiteral("Pick a Video for PurrMo") << options;

    auto pending = bus.asyncCall(msg, 3000);
    auto *watcher = new QDBusPendingCallWatcher(pending, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, bus]() {
        watcher->deleteLater();
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        if (reply.isError()) {
            emit portalUnavailable();
            return;
        }
        const QString reqPath = reply.value().path();
        if (!m_activeRequestPath.isEmpty()) {
            QDBusConnection::sessionBus().disconnect(
                QStringLiteral("org.freedesktop.portal.Desktop"),
                m_activeRequestPath,
                QStringLiteral("org.freedesktop.portal.Request"),
                QStringLiteral("Response"),
                this,
                SLOT(handlePortalResponse(uint, QVariantMap)));
        }
        m_activeRequestPath = reqPath;
        const bool hooked = QDBusConnection::sessionBus().connect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            m_activeRequestPath,
            QStringLiteral("org.freedesktop.portal.Request"),
            QStringLiteral("Response"),
            this,
            SLOT(handlePortalResponse(uint, QVariantMap)));
        if (!hooked) {
            emit portalUnavailable();
        }
    });
}

void PortalFilePicker::handlePortalResponse(uint response, const QVariantMap &results) {
    if (!m_activeRequestPath.isEmpty()) {
        QDBusConnection::sessionBus().disconnect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            m_activeRequestPath,
            QStringLiteral("org.freedesktop.portal.Request"),
            QStringLiteral("Response"),
            this,
            SLOT(handlePortalResponse(uint, QVariantMap)));
        m_activeRequestPath.clear();
    }

    if (response != 0) {
        emit pickerCancelled();
        return;
    }

    const QStringList uris = results.value(QStringLiteral("uris")).toStringList();
    if (uris.isEmpty()) {
        emit pickerCancelled();
        return;
    }
    const QUrl url(uris.first());
    const QString localPath = url.isLocalFile() ? url.toLocalFile() : uris.first();
    if (!localPath.isEmpty()) {
        emit videoPicked(localPath);
    } else {
        emit pickerCancelled();
    }
}

} // namespace purrmo
