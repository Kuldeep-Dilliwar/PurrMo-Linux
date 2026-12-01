#pragma once

#include "models/purrmo_types.h"
#include <QString>

namespace purrmo {

class MediaExportHelper {
public:
    static QString getClipsDirectory();
    static QString getCacheDirectory();
    static QString getGalleryExportDirectory();

    static VideoMetadata inspectVideo(const QString &filePath, const QString &cacheDir);
    static QString saveThumbnailForVideo(const QString &videoPath, const QString &outThumbPath);
    static bool saveToLinuxGallery(const QString &sourcePath, const QString &displayTitle, QString *outSavedPath = nullptr);

    static void copyClipToClipboard(const QString &filePath);
    static bool revealInFileManager(const QString &filePath);
    static bool openInDefaultPlayer(const QString &filePath);
};

} // namespace purrmo
