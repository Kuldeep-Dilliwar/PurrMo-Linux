#pragma once

#include <QString>

namespace purrmo {

class SampleCatClipGenerator {
public:
    static QString getOrCreateSampleClip(const QString &cacheDir);
};

} // namespace purrmo
