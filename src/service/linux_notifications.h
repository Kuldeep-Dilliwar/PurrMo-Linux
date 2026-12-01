#pragma once

#include "models/purrmo_types.h"
#include <QString>
#include <vector>

namespace purrmo {

class LinuxNotifications {
public:
    static void postCompletionNotification(const SlowMoClip &clip, int remainingInQueue = 0);
    static void postBatchAllDoneNotification(const std::vector<SlowMoClip> &completedClips);
    static void postErrorNotification(const QString &clipTitle, const QString &errorMessage);

private:
    static void sendNotify(
        const QString &summary,
        const QString &body,
        const QString &iconPath,
        int urgency = 1,
        uint replacesId = 0);
};

} // namespace purrmo
