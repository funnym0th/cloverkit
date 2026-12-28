#pragma once

#include "core/HakchiManager.h"
#include "core/TaskRunner.h"

#include <QImage>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>

namespace hakchi::tasks {

struct SaveEntry {
    QString code;        // e.g. "CLV-P-SAAAE"
    QString name;        // Resolved game title
    int64_t sizeKb = 0;  // Size in KB (from du -d 0)
    QString flags;       // e.g. "S 1 2" (S = SRAM, 1-4 = suspend states)
};

struct SaveSlotThumb {
    int slot = 0;        // 1..4 for suspendpoint1..4
    QImage image;
};

/**
 * 1:1 port of Hakchi2-CE's SaveStateManager.cs console operations:
 *   - List per-game saves in /var/saves (SRAM + suspend points 1..4)
 *   - Export individual game saves as .clvs (gzipped tar from /var/lib/clover/profiles/0)
 *   - Import .clvs archives into /var/lib/clover/profiles/0
 *   - Delete individual game save folders
 */
class SaveTasks {
public:
    static bool isValidGameCode(const QString& code);
    static QString sanitizeFileName(const QString& name);

    static QVector<SaveEntry> parseSaveListOutput(const QString& output,
                                                  const QMap<QString, QString>& gameNames);

    static QVector<SaveEntry> listSaves(core::HakchiManager* mgr,
                                        const QMap<QString, QString>& gameNames,
                                        QString* errorOut = nullptr);

    static bool exportSave(core::HakchiManager* mgr,
                           const QString& code,
                           const QString& destClvsPath,
                           core::TaskContext& ctx);

    static bool importSaves(core::HakchiManager* mgr,
                            const QStringList& clvsPaths,
                            core::TaskContext& ctx);

    static bool deleteSaves(core::HakchiManager* mgr,
                            const QStringList& codes,
                            core::TaskContext& ctx);

    // Export or delete a single save item for a game (slot 0 = cartridge.sram, 1..4 = suspendpoint<N>)
    static bool exportSaveItem(core::HakchiManager* mgr,
                               const QString& code,
                               int slot,
                               const QString& destPath,
                               core::TaskContext& ctx);

    static bool deleteSaveItem(core::HakchiManager* mgr,
                               const QString& code,
                               int slot,
                               core::TaskContext& ctx);

    // Fetch suspend-point PNG thumbnails inside /var/lib/clover/profiles/0/<code>
    static QVector<QImage> fetchSaveThumbnails(core::HakchiManager* mgr, const QString& code);
    static QVector<SaveSlotThumb> fetchSaveSlotThumbnails(core::HakchiManager* mgr, const QString& code);
};

} // namespace hakchi::tasks
