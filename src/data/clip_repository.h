#pragma once

#include "models/purrmo_types.h"
#include <QObject>
#include <QString>
#include <vector>

struct sqlite3;

namespace purrmo {

class ClipRepository : public QObject {
    Q_OBJECT
public:
    explicit ClipRepository(const QString &dbPath = {}, QObject *parent = nullptr);
    ~ClipRepository() override;

    std::vector<SlowMoClip> getAllClips() const;
    SlowMoClip getClipById(qint64 id) const;
    qint64 insertClip(const SlowMoClip &clip);
    bool renameClip(qint64 id, const QString &newTitle);
    bool markSavedToGallery(qint64 id);
    bool deleteClip(const SlowMoClip &clip);

signals:
    void clipsChanged();

private:
    bool ensureTable();

    sqlite3 *m_db = nullptr;
    QString m_dbPath;
};

} // namespace purrmo
