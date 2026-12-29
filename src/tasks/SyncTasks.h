#pragma once

#include "core/HakchiManager.h"
#include "core/TaskRunner.h"
#include "games/FolderStructure.h"
#include "games/GameLibrary.h"

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QVector>
#include <cstdint>

namespace hakchi::tasks {

struct SyncOptions {
    int maxGamesPerFolder = 30; // 0 = no folder splitting
    bool separateGameStorage = true;
    bool linkedExport = false;
    games::FolderStructure customFolders; // When customFolders.enabled == true, overrides automatic splitting
};

struct SyncFileInfo {
    QString relativePath; // Canonical "./000/CLV-U-ABCDE/..."
    int64_t fileSize = 0;
    int64_t mtimeUnixSec = 0;
    QString localPath;       // Full local file path (empty for generated/remote entries)
    QByteArray inlineData;   // Non-empty for generated folder .desktop files

    bool matches(const SyncFileInfo& other) const;
};

// Maps custom game code ("CLV-U-...") -> (relInsideGame -> SyncFileInfo)
using RemoteGameFiles = QHash<QString, QHash<QString, SyncFileInfo>>;

class SyncTasks {
public:
    // Exact parser for Hakchi2-CE's `find . -type f -exec sh -c "stat \"{}\" -c \"%n %s %y\"" \;`
    static QVector<SyncFileInfo> parseRemoteStatOutput(const QString& output);

    // Resolve the read-only squashfs directory holding stock CLV-P-* original games (e.g. /var/squashfs/usr/share/games).
    static QString resolveOriginalGamesSquashFsPath(const core::ConsoleInfo& info);

    // Build shell script that cleans stale/broken/misplaced CLV-P-* symlinks & stub dirs under uploadPath
    // and populates real CLV-P-* directories with symlinks into origBase (and copied .desktop files).
    static QString buildOriginalGamesLinkScript(const QString& uploadPath,
                                                const QString& origBase,
                                                const games::GameLibrary& library,
                                                const SyncOptions& opts = {});

    // Build shell script that removes stale CLV-S-* navigation folders under uploadPath not present in localSet.
    static QString buildStaleFolderCleanupScript(const QString& uploadPath,
                                                 const QVector<SyncFileInfo>& localSet);

    // Build canonical "./000/..." (or "./001/...", "./002/..." when split) file list from selected games
    static QVector<SyncFileInfo> buildLocalSyncSet(const games::GameLibrary& library,
                                                   const SyncOptions& opts = {});

    // 100% read-only: list CLV-* game codes currently installed on the console (fast .desktop scan)
    static QSet<QString> listRemoteGameCodes(core::HakchiManager* mgr);

    // 100% read-only: stat files for custom games currently installed on the console
    static RemoteGameFiles listRemoteGameFiles(core::HakchiManager* mgr);

    // Compare a local custom game's files against the connected console's stat snapshot
    static bool isGameModifiedOnRemote(const games::GameEntry& game,
                                       const RemoteGameFiles& remoteFiles);

    // 100% read-only: cache original game box art from console squashfs (1:1 with GameCacheTask.cs)
    static bool cacheOriginalBoxArt(core::HakchiManager* mgr,
                                    games::GameLibrary* library,
                                    core::TaskContext& ctx);

    // 100% read-only: pull existing CLV-* games from the connected console into local library
    static bool importGamesFromConsole(core::HakchiManager* mgr,
                                       games::GameLibrary* library,
                                       core::TaskContext& ctx,
                                       bool onlyMissing = false);
    static bool importGamesFromConsole(core::HakchiManager* mgr,
                                       const QString& libraryDir,
                                       core::TaskContext& ctx,
                                       bool onlyMissing = false);

    // Non-destructive sync: uploads checked custom games & links checked originals (never deletes existing console games)
    static bool syncToConsole(core::HakchiManager* mgr,
                              const games::GameLibrary& library,
                              core::TaskContext& ctx,
                              const SyncOptions& opts = {});

    // Explicitly removes a single game code from the console when requested by the user
    static bool removeGameFromConsole(core::HakchiManager* mgr,
                                      const QString& gameCode,
                                      core::TaskContext& ctx);

    // Differential USB-HOST export to a mounted folder/drive
    static bool exportToDirectory(const games::GameLibrary& library,
                                  const QString& exportRootDir,
                                  core::TaskContext& ctx,
                                  const SyncOptions& opts = {});
};

} // namespace hakchi::tasks
