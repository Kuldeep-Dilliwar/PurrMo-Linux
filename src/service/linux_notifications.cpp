#include "linux_notifications.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QFileInfo>
#include <QVariantMap>

namespace purrmo {

namespace {

QString formatDurMs(qint64 ms) {
    const qint64 tenthsTotal = std::max<qint64>(0, ms) / 100;
    const qint64 secs = tenthsTotal / 10;
    const qint64 tenths = tenthsTotal % 10;
    if (secs >= 60) {
        return QStringLiteral("%1:%2.%3")
            .arg(secs / 60)
            .arg(secs % 60, 2, 10, QLatin1Char('0'))
            .arg(tenths);
    }
    return QStringLiteral("%1.%2s").arg(secs).arg(tenths);
}

} // namespace

void LinuxNotifications::sendNotify(
    const QString &summary,
    const QString &body,
    const QString &iconPath,
    int urgency,
    uint replacesId) {
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"),
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("Notify"));

    QVariantMap hints;
    hints.insert(QStringLiteral("urgency"), static_cast<uchar>(urgency));
    hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("purrmo"));

    const QString appIcon = (!iconPath.isEmpty() && QFileInfo::exists(iconPath))
                                ? iconPath
                                : QStringLiteral("purrmo");

    msg << QStringLiteral("PurrMo")
        << replacesId
        << appIcon
        << summary
        << body
        << QStringList{}
        << hints
        << 6000;

    QDBusConnection::sessionBus().asyncCall(msg);
}

void LinuxNotifications::postCompletionNotification(const SlowMoClip &clip, int remainingInQueue) {
    const SpeedPreset sp = speedPresetFromFactor(clip.speedFactor);
    const auto spInfo = speedPresetInfo(sp);
    const QString durLabel = formatDurMs(clip.outputDurationMs);
    const QString queueNote = (remainingInQueue > 0)
                                  ? QStringLiteral(" (%1 more weaving in queue\u2026)").arg(remainingInQueue)
                                  : QString();

    const QString body = spInfo.isFpsBoostOnly
                             ? QStringLiteral("\"%1\" is now boosted to silky %2 fps (%3)!%4")
                                   .arg(clip.title)
                                   .arg(clip.fps)
                                   .arg(durLabel, queueNote)
                             : QStringLiteral("\"%1\" is now %2 of silky %3 (%4 fps) slow motion!%5")
                                   .arg(clip.title, durLabel, spInfo.label)
                                   .arg(clip.fps)
                                   .arg(queueNote);

    sendNotify(
        QStringLiteral("Meow! Your PurrMo is purr-fectly ready!"),
        body,
        clip.thumbnailPath,
        1);
}

void LinuxNotifications::postBatchAllDoneNotification(const std::vector<SlowMoClip> &completedClips) {
    if (completedClips.size() < 2) return;
    QStringList lines;
    lines.reserve(6);
    lines.append(QStringLiteral("All %1 silky slow-mo videos are saved in My Clips!").arg(completedClips.size()));
    const int limit = std::min<int>(static_cast<int>(completedClips.size()), 4);
    for (int i = 0; i < limit; ++i) {
        lines.append(QStringLiteral("\u2022 %1 \u00B7 %2")
                         .arg(completedClips[i].title, formatDurMs(completedClips[i].outputDurationMs)));
    }
    if (completedClips.size() > 4) {
        lines.append(QStringLiteral("+ %1 more silky clips").arg(completedClips.size() - 4));
    }

    sendNotify(
        QStringLiteral("Purr-fect batch! All %1 PurrMos are ready!").arg(completedClips.size()),
        lines.join(QLatin1Char('\n')),
        completedClips.front().thumbnailPath,
        1,
        1002);
}

void LinuxNotifications::postErrorNotification(const QString &clipTitle, const QString &errorMessage) {
    sendNotify(
        QStringLiteral("Aww, PurrMo hit a little hairball"),
        QStringLiteral("\"%1\": %2").arg(clipTitle, errorMessage),
        QString(),
        1,
        1003);
}

} // namespace purrmo
