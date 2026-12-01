#include "clip_repository.h"
#include "engine/media_export_helper.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <sqlite3.h>

namespace purrmo {

namespace {

SlowMoClip readRow(sqlite3_stmt *stmt) {
    SlowMoClip c;
    c.id = sqlite3_column_int64(stmt, 0);
    c.title = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1)));
    c.filePath = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 2)));
    c.thumbnailPath = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 3)));
    c.speedFactor = static_cast<float>(sqlite3_column_double(stmt, 4));
    c.qualityPreset = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 5)));
    c.originalDurationMs = sqlite3_column_int64(stmt, 6);
    c.outputDurationMs = sqlite3_column_int64(stmt, 7);
    c.width = sqlite3_column_int(stmt, 8);
    c.height = sqlite3_column_int(stmt, 9);
    c.fps = sqlite3_column_int(stmt, 10);
    c.savedToGallery = sqlite3_column_int(stmt, 11) != 0;
    c.createdAtMs = sqlite3_column_int64(stmt, 12);
    return c;
}

} // namespace

ClipRepository::ClipRepository(const QString &dbPath, QObject *parent)
    : QObject(parent) {
    if (dbPath.isEmpty()) {
        QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.local/share/PurrMo");
        QDir(base).mkpath(QStringLiteral("."));
        m_dbPath = QDir(base).filePath(QStringLiteral("purrmo_clips.db"));
    } else {
        QDir(QFileInfo(dbPath).absolutePath()).mkpath(QStringLiteral("."));
        m_dbPath = dbPath;
    }

    if (sqlite3_open(m_dbPath.toUtf8().constData(), &m_db) == SQLITE_OK) {
        ensureTable();
    } else {
        if (m_db) {
            sqlite3_close(m_db);
            m_db = nullptr;
        }
    }
}

ClipRepository::~ClipRepository() {
    if (m_db) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

bool ClipRepository::ensureTable() {
    if (!m_db) return false;
    const char *sql = R"SQL(
        CREATE TABLE IF NOT EXISTS slow_mo_clips (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            title TEXT NOT NULL,
            filePath TEXT NOT NULL,
            thumbnailPath TEXT NOT NULL,
            speedFactor REAL NOT NULL,
            qualityPreset TEXT NOT NULL,
            originalDurationMs INTEGER NOT NULL,
            outputDurationMs INTEGER NOT NULL,
            width INTEGER NOT NULL,
            height INTEGER NOT NULL,
            fps INTEGER NOT NULL,
            savedToGallery INTEGER NOT NULL DEFAULT 0,
            createdAt INTEGER NOT NULL
        );
    )SQL";
    char *errMsg = nullptr;
    const int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, &errMsg);
    if (errMsg) sqlite3_free(errMsg);
    return rc == SQLITE_OK;
}

std::vector<SlowMoClip> ClipRepository::getAllClips() const {
    std::vector<SlowMoClip> clips;
    if (!m_db) return clips;
    const char *sql =
        "SELECT id, title, filePath, thumbnailPath, speedFactor, qualityPreset, "
        "originalDurationMs, outputDurationMs, width, height, fps, savedToGallery, createdAt "
        "FROM slow_mo_clips ORDER BY createdAt DESC, id DESC";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            clips.push_back(readRow(stmt));
        }
        sqlite3_finalize(stmt);
    }
    return clips;
}

SlowMoClip ClipRepository::getClipById(qint64 id) const {
    SlowMoClip clip;
    if (!m_db) return clip;
    const char *sql =
        "SELECT id, title, filePath, thumbnailPath, speedFactor, qualityPreset, "
        "originalDurationMs, outputDurationMs, width, height, fps, savedToGallery, createdAt "
        "FROM slow_mo_clips WHERE id = ? LIMIT 1";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, id);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            clip = readRow(stmt);
        }
        sqlite3_finalize(stmt);
    }
    return clip;
}

qint64 ClipRepository::insertClip(const SlowMoClip &clip) {
    if (!m_db) return 0;
    const qint64 created = clip.createdAtMs > 0 ? clip.createdAtMs : QDateTime::currentMSecsSinceEpoch();
    const char *sql =
        "INSERT INTO slow_mo_clips "
        "(title, filePath, thumbnailPath, speedFactor, qualityPreset, originalDurationMs, "
        "outputDurationMs, width, height, fps, savedToGallery, createdAt) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)";
    sqlite3_stmt *stmt = nullptr;
    qint64 insertedId = 0;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        const QByteArray titleB = clip.title.toUtf8();
        const QByteArray fileB = clip.filePath.toUtf8();
        const QByteArray thumbB = clip.thumbnailPath.toUtf8();
        const QByteArray qualB = clip.qualityPreset.toUtf8();

        sqlite3_bind_text(stmt, 1, titleB.constData(), titleB.size(), SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, fileB.constData(), fileB.size(), SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, thumbB.constData(), thumbB.size(), SQLITE_TRANSIENT);
        sqlite3_bind_double(stmt, 4, clip.speedFactor);
        sqlite3_bind_text(stmt, 5, qualB.constData(), qualB.size(), SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 6, clip.originalDurationMs);
        sqlite3_bind_int64(stmt, 7, clip.outputDurationMs);
        sqlite3_bind_int(stmt, 8, clip.width);
        sqlite3_bind_int(stmt, 9, clip.height);
        sqlite3_bind_int(stmt, 10, clip.fps);
        sqlite3_bind_int(stmt, 11, clip.savedToGallery ? 1 : 0);
        sqlite3_bind_int64(stmt, 12, created);

        if (sqlite3_step(stmt) == SQLITE_DONE) {
            insertedId = sqlite3_last_insert_rowid(m_db);
        }
        sqlite3_finalize(stmt);
    }
    if (insertedId > 0) {
        emit clipsChanged();
    }
    return insertedId;
}

bool ClipRepository::renameClip(qint64 id, const QString &newTitle) {
    const QString trimmed = newTitle.trimmed();
    if (!m_db || trimmed.isEmpty()) return false;
    const char *sql = "UPDATE slow_mo_clips SET title = ? WHERE id = ?";
    sqlite3_stmt *stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        const QByteArray titleB = trimmed.toUtf8();
        sqlite3_bind_text(stmt, 1, titleB.constData(), titleB.size(), SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, id);
        ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    }
    if (ok) emit clipsChanged();
    return ok;
}

bool ClipRepository::markSavedToGallery(qint64 id) {
    if (!m_db) return false;
    const char *sql = "UPDATE slow_mo_clips SET savedToGallery = 1 WHERE id = ?";
    sqlite3_stmt *stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, id);
        ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    }
    if (ok) emit clipsChanged();
    return ok;
}

bool ClipRepository::deleteClip(const SlowMoClip &clip) {
    if (!m_db) return false;
    const char *sql = "DELETE FROM slow_mo_clips WHERE id = ?";
    sqlite3_stmt *stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, clip.id);
        ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    }
    if (!clip.filePath.isEmpty()) QFile::remove(clip.filePath);
    if (!clip.thumbnailPath.isEmpty()) QFile::remove(clip.thumbnailPath);
    if (ok) emit clipsChanged();
    return ok;
}

} // namespace purrmo
